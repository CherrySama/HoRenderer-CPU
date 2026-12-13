/*
    Created by Yinghao He on 2025-05-16
*/
#include "Integrator.hpp"
#include "Material.hpp"
#include "Medium.hpp"
#include "MediumTracker.hpp"

void Integrator::RenderImage(Camera& cam, Scene& world, Sampler& sampler, int sample_index)
{
    Spectra::Init();
    sampler.SetCurrentSample(sample_index);
    omp_set_num_threads(num_threads);

    if (caustic_config.enabled) {
        CausticConfig iter_cfg = caustic_config;
        if (iter_cfg.default_medium_id < 0)
            iter_cfg.default_medium_id = cam.GetMediumId();
        photon_mapper.BuildIteration(world, iter_cfg, sample_index, num_threads);
    }

    #pragma omp parallel
    {
        Sampler thread_sampler = sampler;
        thread_sampler.SetCurrentSample(sample_index);
        #pragma omp for schedule(guided)
        for (int j = 0; j < height; ++j) {
            for (int i = 0; i < width; ++i) {
                thread_sampler.SetPixel(i, j);
                const Vector2f offset = thread_sampler.sample_square();
                const Ray r = cam.GenerateRay(i, j, thread_sampler, offset);
                SampledWavelengths lambda = SampledWavelengths::SampleVisible(thread_sampler.random_float());
                PixelAov aov;
                Vector3f caustic_rgb(0.0f);
                const SampledSpectrum L = VolumeIntegrator(
                    r, lambda, max_bounce, world, thread_sampler, cam.GetMediumId(),
                    &aov, caustic_config.enabled ? &caustic_rgb : nullptr);

                write_radiance(i, j, L.ToLinearSRGB(lambda) + caustic_rgb);
                write_aov(i, j, aov);
            }
        }
    }
}

void Integrator::write_aov(int u, int v, const PixelAov& aov)
{
    const int offset = (v * width + u) * 3;
    for (int c = 0; c < 3; ++c) {
        const float a = aov.albedo[c], n = aov.normal[c];
        albedo_pixels[offset + c] = std::isfinite(a) ? glm::clamp(a, 0.0f, 1.0f) : 0.0f;
        normal_pixels[offset + c] = std::isfinite(n) ? glm::clamp(n, -1.0f, 1.0f) : 0.0f;
    }
}

void Integrator::write_radiance(int u, int v, const Vector3f& radiance)
{
    const int offset = (v * width + u) * 3;
    auto sanitize_radiance = [](float value) {
        return std::isfinite(value) ? value : 0.0f;
    };
    float_pixels[offset + 0] = sanitize_radiance(radiance.r);
    float_pixels[offset + 1] = sanitize_radiance(radiance.g);
    float_pixels[offset + 2] = sanitize_radiance(radiance.b);
}

namespace {

enum class BounceAction { Continue, FreeBounce, Terminate };

struct PathState {
    // Primary spectral radiance & transport state.
    SampledSpectrum total_radiance{0.0f};
    SampledSpectrum path_throughput{1.0f};
    double roulette_eta_scale = 1.0;
    Ray current_ray;

    // MIS state from previous non-null scattering vertex.
    bool never_scattered = true;
    bool last_event_was_delta = false;
    float last_pdf = 0.0f;
    Vector3f last_scatter_position{0.0f};

    // Denoiser AOV state.
    PixelAov* aov = nullptr;
    bool aov_pending = false;
    Vector3f aov_tint{1.0f};
    bool has_volume_aov_fallback = false;
    Vector3f volume_aov_fallback{0.0f};

    // Caustic prefix state (E -> S* -> D / V): deferred exact spectral product.
    bool use_caustics = false;
    bool on_specular_prefix = true;
    SpecularSpectralPrefix specular_prefix{};
    bool had_non_delta_scatter = false;
    bool bounced_specular_since_non_delta = false;
    Vector3f* caustic_rgb_out = nullptr;

    void RecordNonDeltaScatter()
    {
        never_scattered = false;
        on_specular_prefix = false;
        had_non_delta_scatter = true;
        bounced_specular_since_non_delta = false;
    }

    void RecordSpecularBounce()
    {
        never_scattered = false;
        if (had_non_delta_scatter)
            bounced_specular_since_non_delta = true;
    }
};

} // namespace

SampledSpectrum Integrator::VolumeIntegrator(const Ray& r,
                                             SampledWavelengths& lambda,
                                             int max_depth,
                                             const Scene& world,
                                             Sampler& sampler,
                                             int initial_medium_id,
                                             PixelAov* aov,
                                             Vector3f* caustic_rgb_out)
{
    if (max_depth <= 0)
        return SampledSpectrum(0.0f);

    PathState state;
    state.current_ray = r;
    state.last_scatter_position = r.origin();
    state.aov = aov;
    state.aov_pending = (aov != nullptr);
    state.caustic_rgb_out = caustic_rgb_out;
    state.use_caustics = caustic_rgb_out != nullptr &&
                         (photon_mapper.HasSurfacePhotons() || photon_mapper.HasBeams());

    static thread_local MediumTracker medium_tracker;
    medium_tracker.Reset(world, initial_medium_id, lambda);

    auto connect_volume_beams = [&](float t_surface, int current_medium_id, const Medium* medium) {
        if (!state.use_caustics || !photon_mapper.HasBeams() || !medium || current_medium_id < 0 || !state.on_specular_prefix)
            return;
        const bool exact_direct = state.specular_prefix.valid && !lambda.SecondaryTerminated();
        const Vector3f beam_rgb = photon_mapper.EstimateBeamRadianceRGB(
            state.current_ray, t_surface, current_medium_id, medium,
            exact_direct ? &state.specular_prefix : nullptr);
        if (glm::compMax(glm::abs(beam_rgb)) > 0.0f) {
            if (exact_direct)
                *state.caustic_rgb_out += beam_rgb;
            else
                state.total_radiance +=
                    state.path_throughput * RGBIlluminantSpectrum(glm::max(beam_rgb, Vector3f(0.0f))).Sample(lambda);
        }
    };

    auto connect_surface_caustics = [&](const Hit_Payload& surface_hit, const VertexBSDF& bsdf) {
        if (!state.use_caustics || !photon_mapper.HasSurfacePhotons() ||
            surface_hit.mat->IsPureSpecular(surface_hit.uv))
            return;
        const float r_scale = state.on_specular_prefix ? 1.0f : 2.0f;
        const bool exact_direct = state.on_specular_prefix && state.specular_prefix.valid && !lambda.SecondaryTerminated();
        const Vector3f surf_caustic = photon_mapper.EstimateSurfaceCausticRGB(
            state.current_ray, surface_hit, r_scale, &bsdf,
            exact_direct ? &state.specular_prefix : nullptr);
        if (glm::compMax(glm::abs(surf_caustic)) > 0.0f) {
            if (exact_direct)
                *state.caustic_rgb_out += surf_caustic;
            else
                state.total_radiance +=
                    state.path_throughput * RGBIlluminantSpectrum(glm::max(surf_caustic, Vector3f(0.0f))).Sample(lambda);
        }
    };

    auto handle_medium_scatter = [&](const MediumSample& medium_sample,
                                     int current_medium_id,
                                     const Medium* medium,
                                     bool did_segment_volume_nee) -> BounceAction {
        const Vector3f scatter_pos = medium_sample.position;
        state.path_throughput *= medium_sample.weight;
        const float max_throughput = state.path_throughput.ActiveMax(lambda);
        if (max_throughput <= Epsilon || !state.path_throughput.IsFinite())
            return BounceAction::Terminate;
        state.RecordNonDeltaScatter();

        if (state.aov_pending) {
            state.aov->albedo = state.aov_tint * medium->GetAlbedoRGB(scatter_pos);
            state.aov->normal = -glm::normalize(state.current_ray.direction());
            state.aov_pending = false;
        }

        if (!did_segment_volume_nee) {
            state.total_radiance += state.path_throughput * EstimateVolumeDirectLighting(
                state.current_ray, scatter_pos, lambda, world, sampler, current_medium_id, *medium);
        }

        Vector3f new_direction;
        float phase_pdf = 0.0f;
        const Vector2f phase_sample = sampler.get_2d_sample();
        const PhaseFunction* phase_func = medium->GetPhaseFunction();
        phase_func->Sample(-state.current_ray.direction(), phase_sample, new_direction, phase_pdf);
        if (!(phase_pdf > Epsilon))
            return BounceAction::Terminate;

        const float phase_value = phase_func->Evaluate(-state.current_ray.direction(), new_direction);
        state.path_throughput *= phase_value / phase_pdf;
        state.current_ray = Ray(scatter_pos, glm::normalize(new_direction));
        state.last_scatter_position = scatter_pos;
        state.last_pdf = phase_pdf;
        state.last_event_was_delta = false;
        return BounceAction::Continue;
    };

    auto handle_surface_hit = [&](Hit_Payload& surface_hit,
                                  TransportContext& transport_ctx,
                                  const MediumSample& medium_sample,
                                  float t_surface,
                                  int current_medium_id,
                                  const Medium* medium) -> BounceAction {
        state.path_throughput *= medium_sample.weight;
        if (medium && state.on_specular_prefix && state.specular_prefix.valid)
            state.specular_prefix.AddHomogeneousSegment(medium, t_surface, medium_sample.pdf);
        if (state.aov_pending && medium && !state.never_scattered)
            state.aov_tint *= medium->DeterministicTintRGB(t_surface);

        if (surface_hit.mat && surface_hit.mat->IsEmit()) {
            const bool handled_by_caustics =
                state.use_caustics && state.had_non_delta_scatter && state.bounced_specular_since_non_delta;
            if (!handled_by_caustics) {
                float mis_weight = 1.0f;
                const SampledSpectrum emission =
                    surface_hit.mat->Emit(state.current_ray, surface_hit, surface_hit.uv.x, surface_hit.uv.y);
                if (!state.never_scattered && !state.last_event_was_delta) {
                    float light_pdf = 0.0f;
                    world.EvaluateLights(Ray(state.last_scatter_position, state.current_ray.direction()),
                                         surface_hit, lambda, light_pdf);
                    if (light_pdf > Epsilon)
                        mis_weight = PowerHeuristic(state.last_pdf, light_pdf, 2);
                }
                state.total_radiance += state.path_throughput * mis_weight * emission;
            }
        }

        if (surface_hit.interior_medium_id != surface_hit.exterior_medium_id && !surface_hit.mat) {
            medium_tracker.CrossBoundary(world, state.current_ray, surface_hit, lambda);
            state.current_ray = Ray::SpawnRay(surface_hit.p, state.current_ray.direction(), surface_hit.geometric_normal);
            return BounceAction::FreeBounce;
        }

        MaterialAov surface_aov;
        if (state.aov_pending || (state.use_caustics && state.on_specular_prefix))
            surface_aov = surface_hit.mat->Aov(surface_hit);
        if (state.aov_pending) {
            state.aov->albedo = state.aov_tint * surface_aov.albedo;
            state.aov->normal = surface_hit.mat->GetSurfaceNormal(surface_hit);
        }

        const VertexBSDF bsdf = surface_hit.mat->GetBSDF(state.current_ray, surface_hit, transport_ctx);
        surface_hit.lambda = lambda;

        connect_surface_caustics(surface_hit, bsdf);

        std::shared_ptr<Medium> transmitted_medium_owned;
        const Medium* transmitted_medium =
            medium_tracker.TransmittedMedium(world, state.current_ray, surface_hit, &transmitted_medium_owned);
        const SampledSpectrum direct_lighting =
            EstimateDirectLighting(state.current_ray, surface_hit, lambda, world, sampler, current_medium_id,
                                   medium, transmitted_medium, &bsdf);
        state.total_radiance += state.path_throughput * direct_lighting;

        const BSDFSample bsdf_sample = bsdf.Sample(sampler);
        if (bsdf_sample.wavelength_dependent)
            lambda.TerminateSecondary();
        if (state.aov_pending && bsdf_sample.event != BSDFEvent::Null) {
            if (surface_aov.specular)
                state.aov_tint *= surface_aov.tint;
            else
                state.aov_pending = false;
        }
        if (bsdf_sample.event == BSDFEvent::Null) {
            if (bsdf_sample.pdf <= 0.0f)
                return BounceAction::Terminate;
            state.path_throughput *= bsdf_sample.value / bsdf_sample.pdf;
            state.current_ray = Ray::SpawnRay(surface_hit.p, bsdf_sample.direction, surface_hit.geometric_normal);
            return BounceAction::FreeBounce;
        }

        const bool is_specular_bounce =
            bsdf_sample.delta ||
            (bsdf_sample.event == BSDFEvent::Nonlocal && surface_hit.mat->SupportsTransmission());

        if (bsdf_sample.event == BSDFEvent::Nonlocal) {
            if (!(bsdf_sample.pdf > 0.0f))
                return BounceAction::Terminate;
            state.path_throughput *= bsdf_sample.value / bsdf_sample.pdf;
            if (bsdf_sample.medium_transition) {
                const double eta = medium_tracker.CrossBoundary(world, state.current_ray, surface_hit, lambda);
                if (state.on_specular_prefix && state.specular_prefix.valid)
                    state.specular_prefix.MultiplyScalar(static_cast<float>(1.0 / (eta * eta)));
            }
            if (state.on_specular_prefix && state.specular_prefix.valid)
                state.specular_prefix.AddTint(surface_aov.tint);
            state.current_ray = Ray::SpawnRay(bsdf_sample.position, bsdf_sample.direction,
                                              bsdf_sample.geometric_normal);
            state.last_scatter_position = bsdf_sample.position;
            state.last_pdf = 0.0f;
            state.last_event_was_delta = true;
            if (is_specular_bounce)
                state.RecordSpecularBounce();
            else
                state.RecordNonDeltaScatter();
            return BounceAction::Continue;
        }

        const Vector3f scatter_direction = bsdf_sample.direction;
        const float bsdf_pdf = bsdf_sample.pdf;
        const SampledSpectrum brdf = bsdf_sample.value;
        if (!(bsdf_pdf > Epsilon))
            return BounceAction::Terminate;

        const Vector3f view_direction = -glm::normalize(state.current_ray.direction());
        if (!surface_hit.mat->IsScatteringDirectionValid(surface_hit, view_direction, scatter_direction))
            return BounceAction::Terminate;
        const bool is_transmission =
            (glm::dot(scatter_direction, surface_hit.geometric_normal) *
             glm::dot(-state.current_ray.direction(), surface_hit.geometric_normal)) < 0.0f;

        if (is_transmission) {
            const float cos_theta =
                std::abs(glm::dot(surface_hit.mat->GetSurfaceNormal(surface_hit), scatter_direction));
            const SampledSpectrum step_w = brdf * (cos_theta / bsdf_pdf);
            state.path_throughput *= step_w;
            if (state.on_specular_prefix && is_specular_bounce && state.specular_prefix.valid) {
                if (step_w.MinComponentValue() == step_w.MaxComponentValue())
                    state.specular_prefix.MultiplyScalar(step_w[0]);
                else {
                    state.specular_prefix.MultiplyScalar(step_w.Average());
                    state.specular_prefix.AddTint(surface_aov.tint);
                }
            }
            if (!surface_hit.mat->IsThinWalled()) {
                const double eta = medium_tracker.CrossBoundary(world, state.current_ray, surface_hit, lambda);
                state.roulette_eta_scale *= eta * eta;
            }
        } else {
            const float cos_theta =
                std::max(0.0f, glm::dot(surface_hit.mat->GetSurfaceNormal(surface_hit), scatter_direction));
            const SampledSpectrum step_w = brdf * (cos_theta / bsdf_pdf);
            state.path_throughput *= step_w;
            if (state.on_specular_prefix && is_specular_bounce && state.specular_prefix.valid) {
                if (step_w.MinComponentValue() == step_w.MaxComponentValue())
                    state.specular_prefix.MultiplyScalar(step_w[0]);
                else
                    state.specular_prefix.AddTint(surface_aov.tint);
            }
        }

        state.current_ray = Ray::SpawnRay(surface_hit.p, scatter_direction, surface_hit.geometric_normal);
        state.last_pdf = bsdf_pdf;
        state.last_scatter_position = surface_hit.p;
        state.last_event_was_delta = bsdf_sample.delta;
        if (is_specular_bounce)
            state.RecordSpecularBounce();
        else
            state.RecordNonDeltaScatter();
        return BounceAction::Continue;
    };

    auto handle_environment_escape = [&](const MediumSample& medium_sample) {
        state.path_throughput *= medium_sample.weight;
        const bool need_env_mis = !state.never_scattered && !state.last_event_was_delta;
        const EnvLightEval env = world.EvaluateEnvLightFull(state.current_ray, lambda, need_env_mis, state.aov_pending);
        float mis_weight = 1.0f;
        if (need_env_mis && env.pdf > Epsilon)
            mis_weight = PowerHeuristic(state.last_pdf, env.pdf);

        state.total_radiance += state.path_throughput * mis_weight * env.radiance;
        if (state.aov_pending) {
            const Vector3f env_rgb = glm::clamp(env.rgb, Vector3f(0.0f), Vector3f(1.0f));
            if (state.has_volume_aov_fallback && glm::compMax(env_rgb) <= 0.0f) {
                state.aov->albedo = state.volume_aov_fallback;
                state.aov->normal = -glm::normalize(r.direction());
            } else {
                state.aov->albedo = state.aov_tint * env_rgb;
                if (state.never_scattered)
                    state.aov->normal = Vector3f(0.0f);
            }
            state.aov_pending = false;
        }
    };

    for (int bounce = 0; bounce < max_depth; ++bounce) {
        Hit_Payload surface_hit;
        const bool hit_surface = world.isHit(state.current_ray, Vector2f(Epsilon, Infinity), surface_hit);
        surface_hit.scene_transport = true;
        TransportContext transport_ctx;
        if (hit_surface)
            transport_ctx = medium_tracker.ResolveContext(world, surface_hit, lambda);
        surface_hit.lambda = lambda;
        const float t_surface = hit_surface ? surface_hit.t : Infinity;

        const int current_medium_id = medium_tracker.CurrentMediumId();
        const Medium* medium = medium_tracker.CurrentMedium();

        connect_volume_beams(t_surface, current_medium_id, medium);

        // Unbiased truncated-exponential single-scattering NEE across finite homogeneous volume segments.
        bool did_segment_volume_nee = false;
        SampledSpectrum cached_sigma_s{0.0f}, cached_sigma_t{0.0f};
        const bool has_homog_coeffs =
            medium && medium_tracker.GetHomogeneousCoeffs(lambda, cached_sigma_s, cached_sigma_t);
        if (has_homog_coeffs && std::isfinite(t_surface) && t_surface > Epsilon) {
            const float sigma_ref = cached_sigma_t.ActiveAverage(lambda);
            if (!cached_sigma_s.IsZero() && sigma_ref > Epsilon) {
                if (state.aov_pending && !state.has_volume_aov_fallback) {
                    state.volume_aov_fallback = state.aov_tint * medium->GetAlbedoRGB(state.current_ray.origin());
                    state.has_volume_aov_fallback = true;
                }
                const float p_scat = -std::expm1(-sigma_ref * t_surface);
                if (p_scat > 1e-6f) {
                    did_segment_volume_nee = true;
                    const float u_t = std::min(sampler.random_float(), 1.0f - 1e-6f);
                    const float t_nee = std::min(t_surface - Epsilon, -std::log1p(-u_t * p_scat) / sigma_ref);
                    if (t_nee > 0.0f) {
                        const float pdf_t = (sigma_ref * std::exp(-sigma_ref * t_nee)) / p_scat;
                        const SampledSpectrum seg_weight = (Exp(-cached_sigma_t * t_nee) * cached_sigma_s) / pdf_t;
                        const SampledSpectrum vol_nee = EstimateVolumeDirectLighting(
                            state.current_ray, state.current_ray.at(t_nee), lambda, world, sampler,
                            current_medium_id, *medium);
                        state.total_radiance += state.path_throughput * seg_weight * vol_nee;
                    }
                }
            }
        }

        MediumSample medium_sample;
        if (medium) {
            medium_sample = has_homog_coeffs
                ? medium->SampleCached(state.current_ray, t_surface, lambda, sampler, cached_sigma_s, cached_sigma_t)
                : medium->Sample(state.current_ray, t_surface, lambda, sampler);
        }

        BounceAction action = BounceAction::Terminate;
        if (medium_sample.scattered) {
            action = handle_medium_scatter(medium_sample, current_medium_id, medium, did_segment_volume_nee);
        } else if (hit_surface) {
            action = handle_surface_hit(surface_hit, transport_ctx, medium_sample, t_surface, current_medium_id, medium);
        } else {
            handle_environment_escape(medium_sample);
            break;
        }

        if (action == BounceAction::Terminate)
            break;
        if (action == BounceAction::FreeBounce) {
            --bounce;
            continue;
        }

        if (bounce >= 3) {
            const float max_component = state.path_throughput.ActiveMax(lambda);
            const float survival_prob = static_cast<float>(
                std::min(medium_sample.scattered ? 1.0 : 0.95, double(max_component) * state.roulette_eta_scale));
            if (survival_prob <= Epsilon || !std::isfinite(survival_prob))
                break;
            if (sampler.random_float() > survival_prob)
                break;
            state.path_throughput /= survival_prob;
            if (state.on_specular_prefix && state.specular_prefix.valid)
                state.specular_prefix.MultiplyScalar(1.0f / survival_prob);
        }
    }

    return state.total_radiance;
}

SampledSpectrum Integrator::EstimateDirectLighting(const Ray& r_in,
                                                   const Hit_Payload& rec,
                                                   const SampledWavelengths& lambda,
                                                   const Scene& world,
                                                   Sampler& sampler,
                                                   int current_medium_id,
                                                   const Medium* current_medium,
                                                   const Medium* transmitted_medium,
                                                   const VertexBSDF* vertex_bsdf)
{
    SampledSpectrum direct_lighting(0.0f);
    const Vector3f V = -glm::normalize(r_in.direction());

    Vector3f light_direction;
    float light_distance = Infinity;
    float light_pdf = 0.0f;
    bool is_delta_light = false;
    const Hittable* sampled_light_shape = nullptr;
    const SampledSpectrum light_radiance =
        world.SampleLights(r_in, rec, lambda, light_direction, light_distance, light_pdf,
                           is_delta_light, sampler, sampled_light_shape);

    if (light_pdf > Epsilon && !light_radiance.IsZero()) {
        if (!rec.mat->IsScatteringDirectionValid(rec, V, light_direction))
            return direct_lighting;

        const bool is_light_transmission =
            glm::dot(light_direction, rec.geometric_normal) * glm::dot(V, rec.geometric_normal) < 0.0f;
        const Ray shadow_ray = Ray::SpawnRay(rec.p, light_direction, rec.geometric_normal);

        const int shadow_medium_id = is_light_transmission && !rec.mat->IsThinWalled()
            ? world.UpdateMediumId(r_in, rec, current_medium_id)
            : current_medium_id;
        const SampledSpectrum shadow_transmittance =
            CalculateShadowTransmittance(shadow_ray, light_distance, lambda, world, sampler, shadow_medium_id,
                                         sampled_light_shape,
                                         is_light_transmission && !rec.mat->IsThinWalled() ? transmitted_medium : current_medium);

        if (shadow_transmittance.ActiveMax(lambda) > Epsilon) {
            float brdf_pdf = 0.0f;
            const SampledSpectrum brdf = (vertex_bsdf && vertex_bsdf->Valid())
                ? vertex_bsdf->Evaluate(light_direction, brdf_pdf)
                : rec.mat->Evaluate(r_in, rec, light_direction, brdf_pdf);
            if (brdf_pdf > Epsilon && !brdf.IsZero()) {
                const float mis_weight = is_delta_light ? 1.0f : PowerHeuristic(light_pdf, brdf_pdf);
                const float cos_theta = is_light_transmission
                    ? std::abs(glm::dot(rec.mat->GetSurfaceNormal(rec), light_direction))
                    : std::max(0.0f, glm::dot(rec.mat->GetSurfaceNormal(rec), light_direction));
                direct_lighting += (mis_weight * cos_theta / light_pdf) * brdf * light_radiance * shadow_transmittance;
            }
        }
    }

    return direct_lighting;
}

SampledSpectrum Integrator::EstimateVolumeDirectLighting(const Ray& current_ray,
                                                         const Vector3f& scatter_pos,
                                                         const SampledWavelengths& lambda,
                                                         const Scene& world,
                                                         Sampler& sampler,
                                                         int current_medium_id,
                                                         const Medium& medium)
{
    Hit_Payload temp_hit{};
    temp_hit.p = scatter_pos;
    temp_hit.normal = Vector3f(0.0f, 1.0f, 0.0f);
    temp_hit.geometric_normal = temp_hit.normal;
    temp_hit.front_face = true;
    temp_hit.mat = nullptr;
    temp_hit.lambda = lambda;

    Vector3f light_direction;
    float light_distance = Infinity;
    float light_pdf = 0.0f;
    bool is_delta_light = false;
    const Hittable* sampled_light_shape = nullptr;
    const SampledSpectrum light_radiance =
        world.SampleLights(current_ray, temp_hit, lambda, light_direction, light_distance, light_pdf,
                           is_delta_light, sampler, sampled_light_shape);

    if (!(light_pdf > Epsilon) || light_radiance.IsZero())
        return SampledSpectrum(0.0f);

    const Ray shadow_ray(scatter_pos, glm::normalize(light_direction));
    const SampledSpectrum shadow_transmittance =
        CalculateShadowTransmittance(shadow_ray, light_distance, lambda, world, sampler,
                                     current_medium_id, sampled_light_shape, &medium);
    if (!(shadow_transmittance.ActiveMax(lambda) > Epsilon))
        return SampledSpectrum(0.0f);

    const PhaseFunction* phase_func = medium.GetPhaseFunction();
    const float phase_value = phase_func->Evaluate(-current_ray.direction(), light_direction);
    const float phase_pdf = phase_func->Pdf(-current_ray.direction(), light_direction);
    if (!(phase_pdf > Epsilon))
        return SampledSpectrum(0.0f);

    const float mis_weight = is_delta_light ? 1.0f : PowerHeuristic(light_pdf, phase_pdf, 2);
    return (mis_weight * phase_value / light_pdf) * light_radiance * shadow_transmittance;
}

float Integrator::PowerHeuristic(float pdf1, float pdf2, int beta)
{
    if (!std::isfinite(pdf1) || pdf1 < 0.0f)
        pdf1 = 0.0f;
    if (!std::isfinite(pdf2) || pdf2 < 0.0f)
        pdf2 = 0.0f;

    pdf1 = std::max(pdf1, 1e-10f);
    pdf2 = std::max(pdf2, 1e-10f);

    const float p1 = std::pow(pdf1, beta);
    const float p2 = std::pow(pdf2, beta);
    if (std::isinf(p1))
        return 1.0f;
    if (std::isinf(p2))
        return 0.0f;

    return p1 / (p1 + p2);
}

SampledSpectrum Integrator::CalculateShadowTransmittance(const Ray& shadow_ray,
                                                         float max_shadow_distance,
                                                         const SampledWavelengths& lambda,
                                                         const Scene& world,
                                                         Sampler& sampler,
                                                         int initial_medium_id,
                                                         const Hittable* target_light_shape,
                                                         const Medium* initial_medium)
{
    SampledSpectrum transmittance(1.0f);
    Ray current_ray = shadow_ray;
    int medium_id = initial_medium_id;
    const Medium* medium = initial_medium ? initial_medium : world.GetMedium(medium_id).get();
    float remaining_dist = max_shadow_distance;

    if (!medium && world.HasOnlyOpaqueSurfaces()) {
        float t_light = remaining_dist;
        if (target_light_shape) {
            Hit_Payload light_hit;
            if (!target_light_shape->isHit(shadow_ray, Vector2f(Epsilon, Infinity), light_hit))
                return SampledSpectrum(0.0f);
            t_light = light_hit.t;
        } else if (std::isfinite(t_light)) {
            t_light = std::max(Epsilon, t_light - Epsilon);
        }
        return world.Occluded(shadow_ray, Vector2f(Epsilon, t_light), target_light_shape) ? SampledSpectrum(0.0f)
                                                                                           : SampledSpectrum(1.0f);
    }

    for (int bounce = 0; bounce < 32; ++bounce) {
        Hit_Payload hit;
        const float query_max = (!target_light_shape && std::isfinite(remaining_dist))
            ? std::max(Epsilon, remaining_dist - Epsilon)
            : Infinity;
        const bool hit_surface = world.isHit(current_ray, Vector2f(Epsilon, query_max), hit);

        if (!hit_surface && target_light_shape)
            return SampledSpectrum(0.0f);

        const float seg_len = hit_surface ? hit.t : remaining_dist;
        if (medium) {
            transmittance *= medium->Transmittance(current_ray, seg_len, lambda, sampler);
            if (transmittance.ActiveMax(lambda) < 1e-6f)
                return SampledSpectrum(0.0f);
        }

        if (!hit_surface)
            return transmittance;

        if (std::isfinite(remaining_dist))
            remaining_dist = std::max(0.0f, remaining_dist - hit.t);

        if (!hit.mat) {
            medium_id = world.UpdateMediumId(current_ray, hit, medium_id);
            medium = world.GetMedium(medium_id).get();
            current_ray = Ray::SpawnRay(hit.p, current_ray.direction(), hit.geometric_normal);
            continue;
        }
        if (hit.hit_object == target_light_shape && hit.mat->IsEmit())
            return transmittance;

        transmittance *= 1.0f - hit.mat->Opacity(hit.uv);
        if (transmittance.ActiveMax(lambda) <= 0.0f)
            return SampledSpectrum(0.0f);
        current_ray = Ray::SpawnRay(hit.p, current_ray.direction(), hit.geometric_normal);
    }

    return SampledSpectrum(0.0f);
}

void Integrator::SetNumThreads(int threads)
{
    num_threads = threads > 0 ? threads : std::max(1, omp_get_num_procs());
}

int Integrator::GetNumThreads() const
{
    return num_threads;
}

void Integrator::Resize(int new_width, int new_height)
{
    width = new_width;
    height = new_height;
    const size_t pixels = size_t(width) * height;
    float_pixels = std::make_unique<float[]>(pixels * 3);
    albedo_pixels = std::make_unique<float[]>(pixels * 3);
    normal_pixels = std::make_unique<float[]>(pixels * 3);
}

const float* Integrator::GetFloatPixels() const
{
    return float_pixels.get();
}
