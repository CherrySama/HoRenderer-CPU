/*
    Spectral Caustic Photon Mapper & Volumetric Photon Beams (pbrt-v4 SPPM + Jarosz et al. 2011)
*/
#include "PhotonMapper.hpp"
#include "Embree.hpp"
#include "Light.hpp"
#include "Material.hpp"
#include "Medium.hpp"
#include "MediumTracker.hpp"
#include "Sampler.hpp"

namespace {

inline uint32_t HashGridCell(int x, int y, int z, uint32_t mask)
{
    const uint32_t h = (static_cast<uint32_t>(x) * 73856093u) ^
                       (static_cast<uint32_t>(y) * 19349663u) ^
                       (static_cast<uint32_t>(z) * 83492791u);
    return h & mask;
}

struct BeamSegmentData {
    uint32_t beam_idx;
    float s0;
    float s1;
};

struct BeamQueryContext {
    RTCRayQueryContext base;
    const PhotonBeam* beams = nullptr;
    const BeamSegmentData* segments = nullptr;
    float radius = 1.0f;
    float r2 = 1.0f;
    float inv_pi_r2_2 = 1.0f;
    int medium_id = -1;
    bool is_isotropic = true;
    float hg_g = 0.0f;
    Vector3f ray_origin{0.0f};
    Vector3f ray_dir{0.0f};
    float t_max = 0.0f;
    const SpecularSpectralPrefix* spectral_prefix = nullptr;
    Vector3d sum_xyz{0.0};
};

void PhotonBeamBounds(const RTCBoundsFunctionArguments* args)
{
    struct Layout {
        const PhotonBeam* beams;
        const BeamSegmentData* segments;
        float radius;
    };
    const auto* data = static_cast<const Layout*>(args->geometryUserPtr);
    const BeamSegmentData& seg = data->segments[args->primID];
    const PhotonBeam& b = data->beams[seg.beam_idx];
    const Vector3f p0 = b.p0 + seg.s0 * b.dir;
    const Vector3f p1 = b.p0 + seg.s1 * b.dir;
    const Vector3f lo = glm::min(p0, p1) - Vector3f(data->radius);
    const Vector3f hi = glm::max(p0, p1) + Vector3f(data->radius);
    args->bounds_o->lower_x = lo.x;
    args->bounds_o->lower_y = lo.y;
    args->bounds_o->lower_z = lo.z;
    args->bounds_o->upper_x = hi.x;
    args->bounds_o->upper_y = hi.y;
    args->bounds_o->upper_z = hi.z;
}

// Accumulates all intersecting photon beam segments along the camera ray without terminating traversal.
void PhotonBeamAccumulate(const RTCOccludedFunctionNArguments* args)
{
    if (args->N != 1 || !args->valid[0])
        return;
    auto* ctx = reinterpret_cast<BeamQueryContext*>(args->context);
    const BeamSegmentData& seg = ctx->segments[args->primID];
    const PhotonBeam& beam = ctx->beams[seg.beam_idx];
    if (seg.s1 <= seg.s0)
        return;

    const float r2 = ctx->r2;
    const Vector3f r0 = ctx->ray_origin - beam.p0;
    const float s0 = glm::dot(r0, beam.dir);
    const float vs = glm::dot(ctx->ray_dir, beam.dir);
    const Vector3f q0 = r0 - s0 * beam.dir;
    const Vector3f d_perp = ctx->ray_dir - vs * beam.dir;

    const float A = glm::dot(d_perp, d_perp);
    const float B = glm::dot(q0, d_perp);
    const float C = glm::dot(q0, q0) - r2;

    float t0 = 0.0f;
    float t1 = ctx->t_max;
    if (A < 1e-10f) {
        if (C >= 0.0f)
            return;
    } else {
        const float disc = B * B - A * C;
        if (disc <= 0.0f)
            return;
        const float root = std::sqrt(disc);
        const float inv_A = 1.0f / A;
        t0 = std::max(t0, (-B - root) * inv_A);
        t1 = std::min(t1, (-B + root) * inv_A);
    }
    if (t1 <= t0)
        return;

    // Clip to finite axial sub-segment bounds s(t) = s0 + vs * t in [seg.s0, seg.s1].
    if (std::abs(vs) > 1e-8f) {
        const float inv_vs = 1.0f / vs;
        float ta = (seg.s0 - s0) * inv_vs;
        float tb = (seg.s1 - s0) * inv_vs;
        if (ta > tb)
            std::swap(ta, tb);
        t0 = std::max(t0, ta);
        t1 = std::min(t1, tb);
    } else if (s0 < seg.s0 || s0 >= seg.s1) {
        return;
    }
    if (t1 <= t0)
        return;

    const float dt = t1 - t0;
    const float t_mid = 0.5f * (t0 + t1);
    const Vector3f q_mid = q0 + t_mid * d_perp;
    const float quad_mean = glm::dot(q_mid, q_mid) + (1.0f / 12.0f) * A * dt * dt;
    if (quad_mean >= r2)
        return;

    // Exact analytical line-integral of 2D parabolic kernel 2/(pi*R^2)*(1 - r^2/R^2) over [t0, t1].
    const float kernel_integral = (ctx->inv_pi_r2_2 * dt) * (1.0f - quad_mean / r2);
    const float s_mid = std::clamp(s0 + vs * t_mid, seg.s0, seg.s1);

    float phase = INV_4PI;
    if (!ctx->is_isotropic && std::abs(ctx->hg_g) >= 1e-5f) {
        const float g = ctx->hg_g;
        const float denom = std::max(1e-4f, 1.0f + g * g + 2.0f * g * vs);
        phase = INV_4PI * (1.0f - g * g) / (denom * std::sqrt(denom));
    }

    const float weight = kernel_integral * phase;
    const float dist = s_mid + t_mid;
    const int lanes = static_cast<int>(beam.active_lanes);
    if (ctx->spectral_prefix) {
        const SampledSpectrum p_w = ctx->spectral_prefix->Evaluate(beam.lambda);
        Vector3f xyz(0.0f);
        for (int i = 0; i < lanes; ++i) {
            const float st = beam.sigma_t[i];
            const float tr = st > 0.0f ? std::exp(-st * dist) : 1.0f;
            xyz += beam.lane_xyz[i] * (tr * p_w[i]);
        }
        ctx->sum_xyz += Vector3d(xyz * weight);
    } else {
        Vector3f xyz(0.0f);
        for (int i = 0; i < lanes; ++i) {
            const float st = beam.sigma_t[i];
            const float tr = st > 0.0f ? std::exp(-st * dist) : 1.0f;
            xyz += beam.lane_xyz[i] * tr;
        }
        ctx->sum_xyz += Vector3d(xyz * weight);
    }
}

} // namespace

bool SpecularSpectralPrefix::AddHomogeneousSegment(const Medium* m, float dist, float segment_pdf)
{
    if (segment_pdf > 0.0f)
        scalar /= segment_pdf;
    if (!m || !(dist > 0.0f))
        return true;
    if (!m->IsHomogeneous()) {
        valid = false;
        return false;
    }
    if (count > 0 && factors[count - 1].kind == FactorKind::HomogeneousAttenuation &&
        factors[count - 1].medium == m) {
        factors[count - 1].distance += dist;
        return true;
    }
    if (count >= kMaxFactors) {
        valid = false;
        return false;
    }
    factors[count++] = {FactorKind::HomogeneousAttenuation, m, dist, {}};
    return true;
}

bool SpecularSpectralPrefix::AddTint(const Vector3f& rgb_tint)
{
    if (rgb_tint.x == 1.0f && rgb_tint.y == 1.0f && rgb_tint.z == 1.0f)
        return true;
    if (rgb_tint.x == rgb_tint.y && rgb_tint.y == rgb_tint.z) {
        scalar *= rgb_tint.x;
        return true;
    }
    if (count >= kMaxFactors) {
        valid = false;
        return false;
    }
    factors[count++] = {FactorKind::AlbedoTint, nullptr, 0.0f, RGBAlbedoSpectrum(rgb_tint)};
    return true;
}

SampledSpectrum SpecularSpectralPrefix::Evaluate(const SampledWavelengths& wl) const
{
    SampledSpectrum w(scalar);
    for (int i = 0; i < count; ++i) {
        const Factor& f = factors[i];
        if (f.kind == FactorKind::HomogeneousAttenuation) {
            SampledSpectrum ss, st;
            if (f.medium->TryGetHomogeneousCoeffs(wl, ss, st)) {
                for (int c = 0; c < NSpectrumSamples; ++c)
                    w[c] *= (st[c] == 0.0f) ? 1.0f : std::exp(-st[c] * f.distance);
            }
        } else {
            w *= f.tint.Sample(wl);
        }
    }
    return w;
}

PhotonMapper::~PhotonMapper()
{
    Clear();
    if (embree_device) {
        rtcReleaseDevice(embree_device);
        embree_device = nullptr;
    }
}

void PhotonMapper::Clear()
{
    ReleaseBeamScene();
    sorted_photon_geom.clear();
    sorted_photon_data.clear();
    cell_offsets.clear();
    beams.clear();
    hash_mask = 0;
}

void PhotonMapper::ReleaseBeamScene()
{
    for (auto& entry : medium_beam_scenes) {
        if (entry.scene) {
            rtcReleaseScene(entry.scene);
            entry.scene = nullptr;
        }
    }
    medium_beam_scenes.clear();
}

void PhotonMapper::BuildIteration(const Scene& world,
                                  const CausticConfig& config,
                                  int sample_index,
                                  int num_threads)
{
    Clear();
    if (!config.enabled || config.photons_per_iteration <= 0)
        return;

    const float shrink = std::pow(float(sample_index + 1), -0.5f * (1.0f - glm::clamp(config.radius_alpha, 0.1f, 0.95f)));
    active_surface_radius = std::max(1e-4f, config.surface_radius * shrink);
    active_beam_radius = std::max(1e-4f, config.beam_radius * shrink);

    const int total_photons = config.photons_per_iteration;
    const float inv_photons = 1.0f / static_cast<float>(total_photons);
    const float beam_keep_prob = (config.enable_volume_beams && config.max_beams_per_iteration > 0)
        ? std::clamp(static_cast<float>(config.max_beams_per_iteration) / static_cast<float>(total_photons), 1e-4f, 1.0f)
        : 1.0f;
    const float inv_beam_keep_prob = 1.0f / beam_keep_prob;
    const int threads = num_threads > 0 ? num_threads : std::max(1, omp_get_num_procs());
    omp_set_num_threads(threads);

    if (static_cast<int>(thread_photons.size()) != threads) {
        thread_photons.resize(threads);
        thread_beams.resize(threads);
    }
    for (int t = 0; t < threads; ++t) {
        thread_photons[t].clear();
        thread_beams[t].clear();
    }

    const AABB scene_bounds = world.getBoundingBox();
    const float max_beam_dist = std::max(100.0f, 2.0f * glm::length(scene_bounds.max() - scene_bounds.min()));

    #pragma omp parallel
    {
        const int tid = omp_get_thread_num();
        auto& local_photons = thread_photons[tid];
        auto& local_beams = thread_beams[tid];
        local_photons.reserve(size_t(total_photons / threads) + 256);
        if (config.enable_volume_beams)
            local_beams.reserve(size_t(total_photons / threads) + 256);

        Sampler sampler(FilterType::UNIFORM, SamplingSequence::Sobol);
        sampler.SetPixel(sample_index, 0x5f3759df);
        MediumTracker medium_tracker;

        #pragma omp for schedule(guided)
        for (int p_idx = 0; p_idx < total_photons; ++p_idx) {
            sampler.SetCurrentSample(p_idx);
            const uint32_t beam_hash =
                static_cast<uint32_t>(p_idx) * 2654435761u ^ (static_cast<uint32_t>(sample_index + 1) * 2246822519u);
            const bool emit_beam_for_photon =
                config.enable_volume_beams &&
                (beam_keep_prob >= 1.0f || (static_cast<float>(beam_hash) * 2.3283064365386963e-10f) < beam_keep_prob);
            SampledWavelengths lambda = SampledWavelengths::SampleVisible(sampler.random_float());

            float light_sel_pdf = 0.0f;
            const Light* light = world.SampleCausticLight(sampler, light_sel_pdf);
            if (!light || !(light_sel_pdf > 0.0f))
                continue;

            const LightLeSample le = light->SampleLe(lambda, sampler);
            if (!(le.pdf_pos > 0.0f) || !(le.pdf_dir > 0.0f) || le.Le.IsZero())
                continue;

            const float cos_emit = le.delta_direction
                ? 1.0f
                : std::abs(glm::dot(le.normal, glm::normalize(le.ray.direction())));
            if (!(cos_emit > 0.0f))
                continue;

            SampledSpectrum flux = le.Le * (cos_emit * inv_photons / (light_sel_pdf * le.pdf_pos * le.pdf_dir));
            const float initial_flux_max = std::max(1e-8f, flux.ActiveMax(lambda));

            Ray ray = le.ray;
            const int start_medium_id = MediumTracker::InferInitialMediumId(world, ray, config.default_medium_id);
            medium_tracker.Reset(world, start_medium_id, lambda);

            bool had_specular = false;
            bool had_non_specular = false;

            for (int bounce = 0; bounce < config.max_photon_bounces; ++bounce) {
                Hit_Payload surface_hit;
                const bool hit_surface = world.isHit(ray, Vector2f(Epsilon, Infinity), surface_hit);
                surface_hit.scene_transport = true;
                TransportContext transport_ctx;
                if (hit_surface)
                    transport_ctx = medium_tracker.ResolveContext(world, surface_hit, lambda);
                surface_hit.lambda = lambda;
                const float t_surface = hit_surface ? surface_hit.t : Infinity;

                const int current_medium_id = medium_tracker.CurrentMediumId();
                const Medium* current_medium = medium_tracker.CurrentMedium();

                SampledSpectrum cached_sigma_s{0.0f}, cached_sigma_t{0.0f};
                const bool has_homog_coeffs =
                    current_medium && medium_tracker.GetHomogeneousCoeffs(lambda, cached_sigma_s, cached_sigma_t);

                // Record subsampled Long Photon Beam for caustic volume rays (L -> S+ -> V)
                // inside scene-registered scattering media (Jarosz et al. 2011).
                if (emit_beam_for_photon && had_specular && !had_non_specular &&
                    has_homog_coeffs && current_medium_id >= 0) {
                    const float seg_len = std::min(t_surface, max_beam_dist);
                    if (seg_len > Epsilon) {
                        if (!cached_sigma_s.IsZero()) {
                            const SampledSpectrum scaled_power = flux * cached_sigma_s * inv_beam_keep_prob;
                            PhotonBeam beam;
                            beam.p0 = ray.origin();
                            beam.length = seg_len;
                            beam.dir = glm::normalize(ray.direction());
                            beam.medium_id = current_medium_id;
                            beam.lambda = lambda;
                            beam.sigma_t = ClampZero(cached_sigma_t);
                            constexpr float kXYZScale = 1.0f / (float(NSpectrumSamples) * CIE_Y_integral);
                            const SampledSpectrum pdf = lambda.PDF();
                            const int lanes = lambda.SecondaryTerminated() ? 1 : NSpectrumSamples;
                            beam.active_lanes = static_cast<uint8_t>(lanes);
                            for (int i = 0; i < lanes; ++i) {
                                const float p = pdf[i];
                                if (p > 0.0f) {
                                    const float w = scaled_power[i] * kXYZScale / p;
                                    const float wl = lambda[i];
                                    beam.lane_xyz[i] = Vector3f(Spectra::EvalCIEX(wl) * w,
                                                                Spectra::EvalCIEY(wl) * w,
                                                                Spectra::EvalCIEZ(wl) * w);
                                }
                            }
                            local_beams.push_back(beam);
                        }
                    }
                }

                MediumSample medium_sample;
                if (current_medium) {
                    medium_sample = has_homog_coeffs
                        ? current_medium->SampleCached(ray, t_surface, lambda, sampler, cached_sigma_s, cached_sigma_t)
                        : current_medium->Sample(ray, t_surface, lambda, sampler);
                }

                if (medium_sample.scattered) {
                    flux *= medium_sample.weight;
                    if (!(flux.ActiveMax(lambda) > 0.0f) || !flux.IsFinite())
                        break;
                    had_non_specular = true;
                    Vector3f new_dir;
                    float phase_pdf = 0.0f;
                    const PhaseFunction* phase = current_medium->GetPhaseFunction();
                    phase->Sample(-ray.direction(), sampler.get_2d_sample(), new_dir, phase_pdf);
                    if (!(phase_pdf > Epsilon))
                        break;
                    flux *= phase->Evaluate(-ray.direction(), new_dir) / phase_pdf;
                    ray = Ray(medium_sample.position, glm::normalize(new_dir));
                } else if (hit_surface) {
                    flux *= medium_sample.weight;
                    if (!(flux.ActiveMax(lambda) > 0.0f) || !flux.IsFinite())
                        break;

                    if (surface_hit.interior_medium_id != surface_hit.exterior_medium_id && !surface_hit.mat) {
                        medium_tracker.CrossBoundary(world, ray, surface_hit, lambda);
                        ray = Ray::SpawnRay(surface_hit.p, ray.direction(), surface_hit.geometric_normal);
                        --bounce;
                        continue;
                    }
                    if (!surface_hit.mat)
                        break;

                    const bool pure_specular_surface = surface_hit.mat->IsPureSpecular(surface_hit.uv);
                    if (config.enable_surface_caustics && had_specular && !had_non_specular && !pure_specular_surface) {
                        const float op = surface_hit.mat->Opacity(surface_hit.uv);
                        if (op > 0.0f) {
                            SurfacePhoton ph;
                            ph.position = surface_hit.p;
                            ph.wi = -glm::normalize(ray.direction());
                            ph.normal = surface_hit.geometric_normal;
                            ph.lambda = lambda;
                            ph.flux = flux; // Note: OpenPBR::Evaluate already multiplies by Opacity(uv)!
                            local_photons.push_back(ph);
                        }
                    }

                    const VertexBSDF bsdf = surface_hit.mat->GetBSDF(ray, surface_hit, transport_ctx);
                    surface_hit.lambda = lambda;
                    const BSDFSample bsdf_sample = bsdf.Sample(sampler);
                    if (bsdf_sample.wavelength_dependent)
                        lambda.TerminateSecondary();

                    if (bsdf_sample.event == BSDFEvent::Null) {
                        if (bsdf_sample.pdf <= 0.0f)
                            break;
                        flux *= bsdf_sample.value / bsdf_sample.pdf;
                        ray = Ray::SpawnRay(surface_hit.p, bsdf_sample.direction, surface_hit.geometric_normal);
                        --bounce;
                        continue;
                    }

                    const bool is_specular_bounce =
                        bsdf_sample.delta ||
                        (bsdf_sample.event == BSDFEvent::Nonlocal && surface_hit.mat->SupportsTransmission());

                    if (!is_specular_bounce) {
                        // Terminate photon after reaching its first non-specular bounce;
                        // indirect diffuse GI from caustics (L -> S+ -> D -> D) is gathered by secondary PT rays.
                        break;
                    }

                    if (bsdf_sample.event == BSDFEvent::Nonlocal) {
                        if (!(bsdf_sample.pdf > 0.0f))
                            break;
                        flux *= bsdf_sample.value / bsdf_sample.pdf;
                        if (bsdf_sample.medium_transition) {
                            // Cancel BSDF radiance scaling (1/eta^2) so photon transport conserves radiant power!
                            const double eta =
                                medium_tracker.CrossBoundary(world, ray, surface_hit, lambda);
                            flux *= static_cast<float>(eta * eta);
                        }
                        ray = Ray::SpawnRay(bsdf_sample.position, bsdf_sample.direction, bsdf_sample.geometric_normal);
                        if (is_specular_bounce)
                            had_specular = true;
                        else
                            had_non_specular = true;
                    } else {
                        if (!(bsdf_sample.pdf > Epsilon))
                            break;
                        const Vector3f view_dir = -glm::normalize(ray.direction());
                        if (!surface_hit.mat->IsScatteringDirectionValid(surface_hit, view_dir, bsdf_sample.direction))
                            break;
                        const bool is_transmission =
                            (glm::dot(bsdf_sample.direction, surface_hit.geometric_normal) *
                             glm::dot(view_dir, surface_hit.geometric_normal)) < 0.0f;

                        if (is_transmission) {
                            const float cos_theta =
                                std::abs(glm::dot(surface_hit.mat->GetSurfaceNormal(surface_hit), bsdf_sample.direction));
                            flux *= bsdf_sample.value * (cos_theta / bsdf_sample.pdf);
                            if (!surface_hit.mat->IsThinWalled()) {
                                // Photon power (Watts) is conserved across refractive boundaries:
                                // cancel the BSDF's adjoint 1/eta^2 radiance factor.
                                const double eta =
                                    medium_tracker.CrossBoundary(world, ray, surface_hit, lambda);
                                flux *= static_cast<float>(eta * eta);
                            }
                        } else {
                            const float cos_theta =
                                std::max(0.0f, glm::dot(surface_hit.mat->GetSurfaceNormal(surface_hit), bsdf_sample.direction));
                            flux *= bsdf_sample.value * (cos_theta / bsdf_sample.pdf);
                        }
                        ray = Ray::SpawnRay(surface_hit.p, bsdf_sample.direction, surface_hit.geometric_normal);
                        if (is_specular_bounce)
                            had_specular = true;
                        else {
                            // Unrefracted diffuse bounce before any specular hit is already covered by PT.
                            break;
                        }
                    }
                } else {
                    break;
                }

                if (bounce >= 3) {
                    const float q = std::clamp(flux.ActiveMax(lambda) / initial_flux_max, 0.05f, 0.95f);
                    if (sampler.random_float() > q)
                        break;
                    flux /= q;
                }
            }
        }
    }

    size_t total_surface = 0, total_beam = 0;
    for (int t = 0; t < threads; ++t) {
        total_surface += thread_photons[t].size();
        total_beam += thread_beams[t].size();
    }
    beams.reserve(total_beam);
    for (int t = 0; t < threads; ++t) {
        beams.insert(beams.end(), thread_beams[t].begin(), thread_beams[t].end());
    }

    if (total_surface > 0)
        BuildSurfaceGrid();
    if (!beams.empty())
        BuildBeamBVH();
}

void PhotonMapper::BuildSurfaceGrid()
{
    size_t total_surface = 0;
    for (const auto& local : thread_photons)
        total_surface += local.size();
    if (total_surface == 0)
        return;

    uint32_t table_size = 1024;
    while (table_size < static_cast<uint32_t>(total_surface * 2) && table_size < (1u << 22))
        table_size <<= 1;
    hash_mask = table_size - 1;
    // Cell edge = 2 * active_surface_radius: primary gather (R) touches <= 2x2x2 = 8 cells,
    // indirect gather (2R) touches <= 3x3x3 = 27 cells.
    inv_cell_size = 0.5f / active_surface_radius;

    cell_offsets.assign(table_size + 1, 0);
    for (const auto& local : thread_photons) {
        for (const auto& ph : local) {
            const int cx = static_cast<int>(std::floor(ph.position.x * inv_cell_size));
            const int cy = static_cast<int>(std::floor(ph.position.y * inv_cell_size));
            const int cz = static_cast<int>(std::floor(ph.position.z * inv_cell_size));
            ++cell_offsets[HashGridCell(cx, cy, cz, hash_mask) + 1];
        }
    }
    for (size_t i = 1; i < cell_offsets.size(); ++i)
        cell_offsets[i] += cell_offsets[i - 1];

    sorted_photon_geom.resize(total_surface);
    sorted_photon_data.resize(total_surface);
    build_cursor.assign(cell_offsets.begin(), cell_offsets.end() - 1);
    for (const auto& local : thread_photons) {
        for (const auto& ph : local) {
            const int cx = static_cast<int>(std::floor(ph.position.x * inv_cell_size));
            const int cy = static_cast<int>(std::floor(ph.position.y * inv_cell_size));
            const int cz = static_cast<int>(std::floor(ph.position.z * inv_cell_size));
            const uint32_t h = HashGridCell(cx, cy, cz, hash_mask);
            const int dst = build_cursor[h]++;
            sorted_photon_geom[dst] = {ph.position, ph.normal};
            sorted_photon_data[dst] = {ph.wi, ph.lambda, ph.flux};
        }
    }
}

void PhotonMapper::BuildBeamBVH()
{
    ReleaseBeamScene();
    if (beams.empty())
        return;

    // Group beam indices by medium_id so queries only traverse beams in the active medium.
    int max_medium_id = -1;
    double total_beam_len = 0.0;
    for (const auto& b : beams) {
        if (b.medium_id >= 0 && b.length > 0.0f) {
            max_medium_id = std::max(max_medium_id, b.medium_id);
            total_beam_len += static_cast<double>(b.length);
        }
    }
    if (max_medium_id < 0 || total_beam_len <= 0.0)
        return;

    // Choose adaptive segment length within a global budget so long oblique beams get tight AABBs.
    constexpr size_t kMaxTotalSegments = 200000;
    constexpr int kMaxSegsPerBeam = 64;
    const float base_target = std::max(1e-3f, 8.0f * active_beam_radius);
    const float budget_target = static_cast<float>(total_beam_len / static_cast<double>(kMaxTotalSegments));
    const float target_seg_len = std::max(base_target, budget_target);

    std::vector<int> medium_to_slot(static_cast<size_t>(max_medium_id + 1), -1);
    for (const auto& b : beams) {
        if (b.medium_id >= 0 && b.length > 0.0f && medium_to_slot[b.medium_id] < 0) {
            medium_to_slot[b.medium_id] = static_cast<int>(medium_beam_scenes.size());
            medium_beam_scenes.push_back(MediumBeamScene{b.medium_id, {}, {}, nullptr});
        }
    }

    for (uint32_t i = 0; i < static_cast<uint32_t>(beams.size()); ++i) {
        const PhotonBeam& b = beams[i];
        if (b.medium_id < 0 || !(b.length > 0.0f))
            continue;
        auto& segs = medium_beam_scenes[medium_to_slot[b.medium_id]].segments;
        const int n_segs = std::clamp(static_cast<int>(std::ceil(b.length / target_seg_len)), 1, kMaxSegsPerBeam);
        const float step = b.length / static_cast<float>(n_segs);
        for (int s = 0; s < n_segs; ++s) {
            const float s0 = static_cast<float>(s) * step;
            const float s1 = (s + 1 == n_segs) ? b.length : static_cast<float>(s + 1) * step;
            segs.push_back({i, s0, s1});
        }
    }

    if (!embree_device)
        embree_device = AcquireEmbreeDevice();

    // medium_beam_scenes will not reallocate below, so &entry.bvh_data pointers stay valid.
    for (auto& entry : medium_beam_scenes) {
        if (entry.segments.empty())
            continue;
        entry.scene = rtcNewScene(embree_device);
        if (!entry.scene)
            throw std::runtime_error("PhotonMapper: failed to create Embree beam scene");
        entry.bvh_data = {beams.data(), entry.segments.data(), active_beam_radius};
        RTCGeometry geom = rtcNewGeometry(embree_device, RTC_GEOMETRY_TYPE_USER);
        rtcSetGeometryUserPrimitiveCount(geom, static_cast<unsigned int>(entry.segments.size()));
        rtcSetGeometryUserData(geom, &entry.bvh_data);
        rtcSetGeometryBoundsFunction(geom, PhotonBeamBounds, nullptr);
        rtcSetGeometryOccludedFunction(geom, PhotonBeamAccumulate);
        rtcCommitGeometry(geom);
        rtcAttachGeometry(entry.scene, geom);
        rtcReleaseGeometry(geom);
        rtcCommitScene(entry.scene);
    }
}

Vector3f PhotonMapper::EstimateSurfaceCausticRGB(const Ray& r_in,
                                                 const Hit_Payload& rec,
                                                 float radius_scale,
                                                 const VertexBSDF* vertex_bsdf,
                                                 const SpecularSpectralPrefix* prefix) const
{
    if (sorted_photon_geom.empty() || !rec.mat)
        return Vector3f(0.0f);
    if (prefix && prefix->scalar == 0.0f)
        return Vector3f(0.0f);

    const float R = active_surface_radius * radius_scale;
    const float r2 = R * R;
    const float inv_r2 = 1.0f / r2;
    const float inv_norm = 2.0f / (PI * r2);
    const float max_plane_dist = 0.25f * R;
    const bool spectral_prefix = prefix && !prefix->IsScalarOnly();

    const int min_x = static_cast<int>(std::floor((rec.p.x - R) * inv_cell_size));
    const int max_x = static_cast<int>(std::floor((rec.p.x + R) * inv_cell_size));
    const int min_y = static_cast<int>(std::floor((rec.p.y - R) * inv_cell_size));
    const int max_y = static_cast<int>(std::floor((rec.p.y + R) * inv_cell_size));
    const int min_z = static_cast<int>(std::floor((rec.p.z - R) * inv_cell_size));
    const int max_z = static_cast<int>(std::floor((rec.p.z + R) * inv_cell_size));

    Vector3d sum_xyz(0.0);
    Hit_Payload eval_hit = rec;

    // Deduplicate hash collisions across visited non-empty cells (<= 8 for R, <= 27 for 2R).
    uint32_t visited_hashes[128];
    int visited_count = 0;

    const SurfacePhotonGeom* __restrict geom_ptr = sorted_photon_geom.data();
    const SurfacePhotonData* __restrict data_ptr = sorted_photon_data.data();

    for (int cz = min_z; cz <= max_z; ++cz) {
        for (int cy = min_y; cy <= max_y; ++cy) {
            for (int cx = min_x; cx <= max_x; ++cx) {
                const uint32_t h = HashGridCell(cx, cy, cz, hash_mask);
                const int begin = cell_offsets[h];
                const int end = cell_offsets[h + 1];
                if (begin == end)
                    continue;

                bool seen = false;
                for (int k = 0; k < visited_count; ++k) {
                    if (visited_hashes[k] == h) {
                        seen = true;
                        break;
                    }
                }
                if (seen)
                    continue;
                if (visited_count < 128)
                    visited_hashes[visited_count++] = h;

                for (int it = begin; it < end; ++it) {
                    const SurfacePhotonGeom& g = geom_ptr[it];
                    const Vector3f diff = g.position - rec.p;
                    const float d2 = glm::dot(diff, diff);
                    if (d2 >= r2)
                        continue;
                    if (glm::dot(g.normal, rec.geometric_normal) < 0.25f)
                        continue;
                    if (std::abs(glm::dot(diff, rec.geometric_normal)) > max_plane_dist)
                        continue;

                    const SurfacePhotonData& d = data_ptr[it];
                    float dummy_pdf = 0.0f;
                    SampledSpectrum f;
                    if (vertex_bsdf && vertex_bsdf->Valid()) {
                        f = vertex_bsdf->EvaluateAtWavelengths(d.wi, d.lambda, dummy_pdf);
                    } else {
                        eval_hit.lambda = d.lambda;
                        f = rec.mat->Evaluate(r_in, eval_hit, d.wi, dummy_pdf);
                    }
                    if (f.IsZero())
                        continue;

                    const float k = inv_norm * (1.0f - d2 * inv_r2);
                    const SampledSpectrum contrib = spectral_prefix
                        ? (k * prefix->Evaluate(d.lambda) * f * d.flux)
                        : (k * f * d.flux);
                    sum_xyz += Vector3d(contrib.ToXYZ(d.lambda));
                }
            }
        }
    }

    if (prefix && !spectral_prefix)
        sum_xyz *= static_cast<double>(prefix->scalar);
    return Spectra::XYZToLinearSRGB(Vector3f(sum_xyz));
}

Vector3f PhotonMapper::EstimateBeamRadianceRGB(const Ray& cam_ray,
                                               float t_max,
                                               int medium_id,
                                               const Medium* medium,
                                               const SpecularSpectralPrefix* prefix) const
{
    if (medium_beam_scenes.empty() || beams.empty() || !medium || medium_id < 0 || !(t_max > Epsilon))
        return Vector3f(0.0f);

    const MediumBeamScene* target = nullptr;
    for (const auto& entry : medium_beam_scenes) {
        if (entry.medium_id == medium_id) {
            target = &entry;
            break;
        }
    }
    if (!target || !target->scene)
        return Vector3f(0.0f);

    if (prefix && prefix->scalar == 0.0f)
        return Vector3f(0.0f);

    BeamQueryContext ctx;
    rtcInitRayQueryContext(&ctx.base);
    ctx.beams = beams.data();
    ctx.segments = reinterpret_cast<const BeamSegmentData*>(target->segments.data());
    ctx.radius = active_beam_radius;
    ctx.r2 = active_beam_radius * active_beam_radius;
    ctx.inv_pi_r2_2 = 2.0f / (PI * ctx.r2);
    ctx.medium_id = medium_id;
    const PhaseFunction* phase_fn = medium->GetPhaseFunction();
    ctx.is_isotropic = !phase_fn || phase_fn->IsIsotropic();
    ctx.hg_g = phase_fn ? phase_fn->AnisotropyG() : 0.0f;
    ctx.ray_origin = cam_ray.origin();
    ctx.ray_dir = glm::normalize(cam_ray.direction());
    ctx.t_max = t_max;
    const bool spectral_prefix = prefix && !prefix->IsScalarOnly();
    ctx.spectral_prefix = spectral_prefix ? prefix : nullptr;

    RTCOccludedArguments args;
    rtcInitOccludedArguments(&args);
    args.context = &ctx.base;

    RTCRay eray{};
    eray.org_x = ctx.ray_origin.x;
    eray.org_y = ctx.ray_origin.y;
    eray.org_z = ctx.ray_origin.z;
    eray.dir_x = ctx.ray_dir.x;
    eray.dir_y = ctx.ray_dir.y;
    eray.dir_z = ctx.ray_dir.z;
    eray.tnear = 0.0f;
    eray.tfar = t_max;
    eray.mask = 0xFFFFFFFF;

    rtcOccluded1(target->scene, &eray, &args);
    if (prefix && !spectral_prefix)
        ctx.sum_xyz *= static_cast<double>(prefix->scalar);
    return Spectra::XYZToLinearSRGB(Vector3f(ctx.sum_xyz));
}
