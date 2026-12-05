/*
    Created by Yinghao He on 2025-05-16
*/
#include "Integrator.hpp"
#include "Material.hpp"
#include "Medium.hpp"


Integrator::~Integrator()
{
    Clean();
}

void Integrator::RenderImage(Camera &cam, Scene &world, Sampler &sampler, int sample_index)
{
    sampler.SetCurrentSample(sample_index);
    omp_set_num_threads(num_threads);

   #pragma omp parallel
    {
        Sampler thread_sampler = sampler;
        thread_sampler.SetCurrentSample(sample_index);
        // #pragma omp for schedule(dynamic, 4)
        #pragma omp for schedule(guided)
        for (int j = 0; j < height; ++j)
        {
            for (int i = 0; i < width; i++) {
                thread_sampler.SetPixel(i, j);
                Vector2f offset = thread_sampler.sample_square();
                Ray r = cam.GenerateRay(i, j, thread_sampler, offset);
                PixelAov aov;
                Vector3f pixel_color = VolumeIntegrator(r, max_bounce, world, thread_sampler, cam.GetMediumId(), &aov);

                write_radiance(i, j, pixel_color);
                write_aov(i, j, aov);
            }
        }
    }
}

void Integrator::write_aov(int u, int v, const PixelAov &aov)
{
    const int offset = (v * width + u) * 3;
    for (int c = 0; c < 3; ++c) {
        const float a = aov.albedo[c], n = aov.normal[c];
        albedo_pixels[offset + c] = std::isfinite(a) ? glm::clamp(a, 0.0f, 1.0f) : 0.0f;
        normal_pixels[offset + c] = std::isfinite(n) ? glm::clamp(n, -1.0f, 1.0f) : 0.0f;
    }
}

void Integrator::write_radiance(int u, int v, const Vector3f &radiance)
{
    int offset = v * width * 4 + u * 4;

    auto sanitize_radiance = [](float value) {
        return std::isfinite(value) ? std::max(value, 0.0f) : 0.0f;
    };
    float_pixels[offset + 0] = sanitize_radiance(radiance.r);
    float_pixels[offset + 1] = sanitize_radiance(radiance.g);
    float_pixels[offset + 2] = sanitize_radiance(radiance.b);
    float_pixels[offset + 3] = 1.0f;
}

Vector3f Integrator::VolumeIntegrator(const Ray &r, int max_depth, const Scene &world, Sampler &sampler, int initial_medium_id,
                                      PixelAov *aov)
{
    if (max_depth <= 0)
        return Vector3f(0.0f);

    // Guide-feature state. It only reads path events; it never draws samples.
    bool aov_pending = aov != nullptr;
    Vector3f aov_tint(1.0f);

    Vector3f total_radiance(0.0f);
    Vector3f path_throughput(1.0f);
    double roulette_eta_scale = 1.0;
    Ray current_ray = r;
    bool never_scattered = true;
    bool last_event_was_delta = false;
    float last_pdf = 0.0f;
    Vector3f last_scatter_position = r.origin();
    int current_medium_id = initial_medium_id;
    auto current_medium = world.GetMedium(current_medium_id);
    int transport_channel = -1;
    Vector3f current_ior = current_medium ? current_medium->RefractiveIndex() : Vector3f(1.0f);
    bool known_ior = bool(current_medium);
    if (current_ior.x != current_ior.y || current_ior.y != current_ior.z) {
        transport_channel = std::min(int(sampler.random_float() * 3), 2);
        path_throughput = Vector3f(0);
        path_throughput[transport_channel] = 3;
    }
    struct InteriorState {
        const Hittable* owner;
        int exterior_id;
        std::shared_ptr<Medium> exterior;
        Vector3f exterior_ior;
    };
    // Reused per thread: avoids a heap allocation for every path entering glass.
    static thread_local std::vector<InteriorState> interiors;
    interiors.clear();
    // Owns a medium-specific material variant while surface_hit points at it.
    std::shared_ptr<Material> material_variant;
    auto TransmittedMedium = [&](const Hit_Payload& hit) {
        if (!hit.mat || !hit.mat->OwnsInteriorMedium())
            return world.GetMedium(world.UpdateMediumId(current_ray, hit, current_medium_id));
        if (hit.front_face)
            return hit.interior_medium_id >= 0 ? world.GetMedium(hit.interior_medium_id) : hit.mat->InteriorMedium(hit.uv);
        for (auto i = interiors.rbegin(); i != interiors.rend(); ++i)
            if (i->owner == hit.hit_object) return i->exterior;
        return world.GetMedium(hit.exterior_medium_id);
    };
    auto CrossBoundary = [&](const Hit_Payload& hit) {
        auto next = TransmittedMedium(hit);
        if (hit.mat && hit.mat->OwnsInteriorMedium()) {
            if (hit.front_face) {
                if (!known_ior) current_ior = Vector3f(hit.mat->ExteriorIOR());
                known_ior = true;
                interiors.push_back({hit.hit_object, current_medium_id, current_medium, current_ior});
                current_medium_id = hit.interior_medium_id;
                current_ior = hit.interior_medium_id >= 0 && next
                    ? next->RefractiveIndex() : hit.mat->InteriorIOR(hit.uv);
            } else {
                current_medium_id = hit.exterior_medium_id;
                current_ior = Vector3f(hit.mat->ExteriorIOR());
                for (size_t i = interiors.size(); i > 0; --i) if (interiors[i-1].owner == hit.hit_object) {
                    current_medium_id = interiors[i-1].exterior_id;
                    current_ior = interiors[i-1].exterior_ior;
                    interiors.erase(interiors.begin() + i-1, interiors.end());
                    break;
                }
            }
        } else {
            current_medium_id = world.UpdateMediumId(current_ray, hit, current_medium_id);
            current_ior = next ? next->RefractiveIndex() : Vector3f(1.0f);
            known_ior = true;
        }
        current_medium = std::move(next);
    };

    auto HitLight = [](const Hit_Payload& hit) -> bool {
        return hit.mat && hit.mat->IsEmit();
    };

    auto HitMediumBoundary = [](const Hit_Payload &hit) -> bool {
        return hit.interior_medium_id != hit.exterior_medium_id;
    };

    for (int bounce = 0; bounce < max_depth; bounce++) {
        Hit_Payload surface_hit;
        bool hit_surface = world.isHit(current_ray, Vector2f(Epsilon, Infinity), surface_hit);
        surface_hit.scene_transport = true;
        surface_hit.transport_channel = transport_channel;
        if (hit_surface && surface_hit.mat) {
            if (surface_hit.mat->OwnsInteriorMedium() && surface_hit.front_face && surface_hit.interior_medium_id >= 0) {
                if (const auto explicit_interior=world.GetMedium(surface_hit.interior_medium_id))
                    surface_hit.interior_ior=explicit_interior->RefractiveIndex();
            }
            if (known_ior) {
                Vector3f exterior_ior = current_ior;
                if (!surface_hit.front_face && surface_hit.mat->OwnsInteriorMedium()) {
                    surface_hit.interior_ior = current_ior;
                    const auto exterior = world.GetMedium(surface_hit.exterior_medium_id);
                    exterior_ior = exterior ? exterior->RefractiveIndex() : Vector3f(surface_hit.mat->ExteriorIOR());
                    for (auto i = interiors.rbegin(); i != interiors.rend(); ++i)
                        if (i->owner == surface_hit.hit_object) { exterior_ior = i->exterior_ior; break; }
                }
                const int channel = transport_channel >= 0 ? transport_channel : 1;
                if ((material_variant = surface_hit.mat->InMedium(exterior_ior[channel])))
                    surface_hit.mat = material_variant.get();
            }
        }
        float t_surface = hit_surface ? surface_hit.t : Infinity;

        auto medium = current_medium;

        MediumSample medium_sample;
        if (medium) {
            medium_sample = medium->Sample(current_ray, t_surface, sampler);
        }

        if (medium_sample.scattered) {
            const Vector3f scatter_pos = medium_sample.position;
            path_throughput *= medium_sample.weight;
            const float max_throughput = std::max({path_throughput.x,
                                                   path_throughput.y,
                                                   path_throughput.z});
            if (max_throughput <= Epsilon || !std::isfinite(max_throughput)) {
                break;
            }
            never_scattered = false;

            if (aov_pending) {
                const Vector3f sigma_t = medium->GetSigmaT(scatter_pos);
                const Vector3f sigma_s = medium->GetSigmaS(scatter_pos);
                aov->albedo = aov_tint * glm::clamp(sigma_s / glm::max(sigma_t, Vector3f(1e-8f)), Vector3f(0.0f), Vector3f(1.0f));
                aov->normal = -glm::normalize(current_ray.direction());
                aov_pending = false;
            }
            
            // NEE
            Hit_Payload temp_hit;
            temp_hit.p = scatter_pos;
            temp_hit.normal = Vector3f(0, 1, 0);
            temp_hit.geometric_normal = temp_hit.normal;
            temp_hit.front_face = true;
            temp_hit.mat = nullptr;
            
            Vector3f light_direction;
            float light_pdf;
            const Hittable* sampled_light_shape = nullptr;
            Vector3f light_radiance = world.SampleLights(current_ray, temp_hit, light_direction, light_pdf, sampler, sampled_light_shape);
            
            if (light_pdf > Epsilon) {
                // A volume interaction has no surface normal to offset along.
                Ray shadow_ray(scatter_pos, glm::normalize(light_direction));
                Vector3f shadow_transmittance = CalculateShadowTransmittance(shadow_ray, world, sampler, current_medium_id, sampled_light_shape, current_medium.get());
                
                auto phase_func = medium->GetPhaseFunction();
                float phase_value = phase_func->Evaluate(-current_ray.direction(), light_direction);
                float phase_pdf = phase_func->Pdf(-current_ray.direction(), light_direction);
                if (phase_pdf > Epsilon && glm::length(shadow_transmittance) > Epsilon) {
                    float mis_weight = PowerHeuristic(light_pdf, phase_pdf, 2);
                    total_radiance += path_throughput * mis_weight * phase_value * 
                                    light_radiance * shadow_transmittance / light_pdf;
                }
            }
            
            // phase func sampling
            Vector3f new_direction;
            float phase_pdf;
            Vector2f phase_sample = sampler.get_2d_sample();
            auto phase_func = medium->GetPhaseFunction();
            phase_func->Sample(-current_ray.direction(), phase_sample, new_direction, phase_pdf);
            
            if (phase_pdf > Epsilon) {
                float phase_value = phase_func->Evaluate(-current_ray.direction(), new_direction);
                path_throughput *= phase_value / phase_pdf;
                current_ray = Ray(scatter_pos, glm::normalize(new_direction));
                last_scatter_position = scatter_pos;
                last_pdf = phase_pdf;
                last_event_was_delta = false;
            } else {
                break;
            }
        } else if (hit_surface) {
            path_throughput *= medium_sample.weight;
            // Behind a smooth dielectric, the guide carries the interior absorption
            // (e.g. the colored glass body) so the denoiser can see the object.
            if (aov_pending && medium && !never_scattered)
                aov_tint *= glm::clamp(medium_sample.weight, Vector3f(0.0f), Vector3f(1.0f));
            if (HitLight(surface_hit)) {
                float mis_weight = 1.0f;
                Vector3f emission = surface_hit.mat->Emit(current_ray, surface_hit, surface_hit.uv.x, surface_hit.uv.y);
                if (!never_scattered && !last_event_was_delta) {
                    float light_pdf;
                    // Null boundaries move the ray origin, but do not move
                    // the scattering vertex used by the competing light PDF.
                    world.EvaluateLights(Ray(last_scatter_position, current_ray.direction()),
                                         surface_hit, light_pdf);

                    if (light_pdf > Epsilon)
                        mis_weight = PowerHeuristic(last_pdf, light_pdf, 2);
                }
                total_radiance += path_throughput * mis_weight * emission;
                // Emission and scattering coexist. A purely emissive surface
                // naturally ends the path by returning an empty BSDF sample.
            }
            if (HitMediumBoundary(surface_hit) && !surface_hit.mat) {
                CrossBoundary(surface_hit);
                current_ray = Ray::SpawnRay(surface_hit.p,
                                            current_ray.direction(),
                                            surface_hit.geometric_normal);
                bounce--; 
                continue;
            } else {
                MaterialAov surface_aov;
                if (aov_pending) {
                    // Store this hit as a fallback; a specular surface may be replaced
                    // by the next non-specular hit seen through it.
                    surface_aov = surface_hit.mat->Aov(surface_hit);
                    aov->albedo = aov_tint * surface_aov.albedo;
                    aov->normal = surface_hit.mat->GetSurfaceNormal(surface_hit);
                }

                // NEE
                Vector3f direct_lighting = EstimateDirectLighting(current_ray, surface_hit, world, sampler, current_medium_id,
                                                                 current_medium.get(), TransmittedMedium(surface_hit).get());
                total_radiance += path_throughput * direct_lighting;

                // BSDF
                const BSDFSample bsdf_sample = surface_hit.mat->Sample(current_ray, surface_hit, sampler);
                if (aov_pending && bsdf_sample.event != BSDFEvent::Null) {
                    if (surface_aov.specular) aov_tint *= surface_aov.tint;
                    else aov_pending = false;
                }
                if (bsdf_sample.event == BSDFEvent::Null) {
                    if (bsdf_sample.pdf <= 0.0f) break;
                    path_throughput *= bsdf_sample.value / bsdf_sample.pdf;
                    current_ray = Ray::SpawnRay(surface_hit.p, bsdf_sample.direction, surface_hit.geometric_normal);
                    // Preserve the preceding scattering vertex/PDF for MIS,
                    // as with a material-free boundary, but do not change media.
                    --bounce;
                    continue;
                }
                if (bsdf_sample.event == BSDFEvent::Nonlocal) {
                    if (!(bsdf_sample.pdf > 0.0f)) break;
                    path_throughput *= bsdf_sample.value / bsdf_sample.pdf;
                    current_ray = Ray::SpawnRay(bsdf_sample.position, bsdf_sample.direction,
                                                bsdf_sample.geometric_normal);
                    if (bsdf_sample.medium_transition) CrossBoundary(surface_hit);
                    if (bsdf_sample.transport_channel >= 0) transport_channel = bsdf_sample.transport_channel;
                    last_scatter_position = bsdf_sample.position;
                    last_pdf = 0.0f;
                    // Entry-point NEE cannot generate this nonlocal path. There
                    // is no competing technique at the sampled BSSRDF exit.
                    last_event_was_delta = true;
                    never_scattered = false;
                } else {
                    const Vector3f scatter_direction = bsdf_sample.direction;
                    const float bsdf_pdf = bsdf_sample.pdf;
                    const Vector3f brdf = bsdf_sample.value;

                    if (bsdf_pdf > Epsilon) {
                        const Vector3f view_direction = -glm::normalize(current_ray.direction());
                        if (!surface_hit.mat->IsScatteringDirectionValid(surface_hit,
                                                                         view_direction,
                                                                         scatter_direction)) {
                            break;
                        }
                        bool is_transmission = (glm::dot(scatter_direction, surface_hit.geometric_normal) *
                                              glm::dot(-current_ray.direction(), surface_hit.geometric_normal)) < 0;

                        if (is_transmission) {
                            float cos_theta = std::abs(glm::dot(surface_hit.mat->GetSurfaceNormal(surface_hit), scatter_direction));
                            path_throughput *= brdf * cos_theta / bsdf_pdf;
                            if (!surface_hit.mat->IsThinWalled()) {
                                const int channel = transport_channel >= 0 ? transport_channel : 1;
                                const bool dielectric = surface_hit.mat->OwnsInteriorMedium();
                                const double incident_ior = known_ior || !dielectric ? current_ior[channel] :
                                    (surface_hit.front_face ? surface_hit.mat->ExteriorIOR() :
                                     surface_hit.mat->InteriorIOR(surface_hit.uv)[channel]);
                                CrossBoundary(surface_hit);
                                if (dielectric) {
                                    // Ignore reversible radiance scaling when deciding whether to stop.
                                    // Keep absorption in the survival estimate and in path throughput.
                                    const double eta = current_ior[channel] / incident_ior;
                                    roulette_eta_scale *= eta * eta;
                                }
                            }
                        } else {
                            float cos_theta = std::max(0.0f, glm::dot(surface_hit.mat->GetSurfaceNormal(surface_hit), scatter_direction));
                            path_throughput *= brdf * cos_theta / bsdf_pdf;
                        }

                        current_ray = Ray::SpawnRay(surface_hit.p,
                                                    scatter_direction,
                                                    surface_hit.geometric_normal);
                        last_pdf = bsdf_pdf;
                        last_scatter_position = surface_hit.p;
                        last_event_was_delta = bsdf_sample.delta;
                        never_scattered = false;
                    } else {
                        break;
                    }
                }
            }
        } else {
            path_throughput *= medium_sample.weight;
            float mis_weight = 1.0f;
            if (!never_scattered && !last_event_was_delta) {
                float env_pdf = 0.0f;
                world.EvaluateEnvLight(current_ray, env_pdf);

                if (medium && env_pdf > Epsilon) {
                    mis_weight = PowerHeuristic(last_pdf, env_pdf);
                } else if (env_pdf > Epsilon) {
                    mis_weight = PowerHeuristic(last_pdf, env_pdf);
                }
            }
            
            Vector3f background = world.SampleEnvLight(current_ray);
            total_radiance += path_throughput * mis_weight * background;
            if (aov_pending) {
                // Keep a specular fallback normal; a primary miss has none.
                aov->albedo = aov_tint * glm::clamp(background, Vector3f(0.0f), Vector3f(1.0f));
                if (never_scattered) aov->normal = Vector3f(0.0f);
                aov_pending = false;
            }
            break;
        }

        if (bounce >= 3) {
            float max_component = std::max({path_throughput.x, path_throughput.y, path_throughput.z});
            // In nearly conservative smoke, a fixed 0.95 cap repeatedly
            // amplifies rare long paths. Let volume paths survive with their
            // actual throughput; max_depth still bounds every path.
            float survival_prob = std::min(medium_sample.scattered ? 1.0 : 0.95,
                                           max_component * roulette_eta_scale);

            if (survival_prob <= Epsilon || !std::isfinite(survival_prob)) {
                break;
            }
            if (sampler.random_float() > survival_prob) {
                break;
            }
            path_throughput /= survival_prob;
        }
    }

    return total_radiance;
}

Vector3f Integrator::EstimateDirectLighting(const Ray &r_in, const Hit_Payload &rec, const Scene &world, Sampler &sampler, int current_medium_id,
                                          const Medium* current_medium, const Medium* transmitted_medium)
{
    Vector3f direct_lighting(0.0f); 
    Vector3f V = -glm::normalize(r_in.direction());

    // light sampling
    Vector3f light_direction;
    float light_pdf;
    const Hittable* sampled_light_shape = nullptr;
    Vector3f light_radiance = world.SampleLights(r_in, rec, light_direction, light_pdf, sampler, sampled_light_shape);

    if (light_pdf > Epsilon) {
        if (!rec.mat->IsScatteringDirectionValid(rec, V, light_direction)) {
            return direct_lighting;
        }
        bool is_light_transmission = glm::dot(light_direction, rec.geometric_normal) *
                                     glm::dot(V, rec.geometric_normal) < 0;
        Ray shadow_ray = Ray::SpawnRay(rec.p, light_direction, rec.geometric_normal);

        int shadow_medium_id = is_light_transmission && !rec.mat->IsThinWalled()
            ? world.UpdateMediumId(r_in, rec, current_medium_id)
            : current_medium_id;
        Vector3f shadow_transmittance = CalculateShadowTransmittance(shadow_ray, world, sampler, shadow_medium_id, sampled_light_shape,
            is_light_transmission && !rec.mat->IsThinWalled() ? transmitted_medium : current_medium);
        
        if (glm::length(shadow_transmittance) > Epsilon) {
            float brdf_pdf;
            Vector3f brdf = rec.mat->Evaluate(r_in, rec, light_direction, brdf_pdf);
            if (brdf_pdf > Epsilon) {
                float mis_weight = PowerHeuristic(light_pdf, brdf_pdf);
                Vector3f light_contrib;
                if (is_light_transmission) {
                    float cos_theta = std::abs(glm::dot(rec.mat->GetSurfaceNormal(rec), light_direction));
                    light_contrib = mis_weight * brdf * cos_theta * light_radiance * shadow_transmittance / light_pdf;
                } else {
                    float cos_theta = std::max(0.0f, glm::dot(rec.mat->GetSurfaceNormal(rec), light_direction));
                    light_contrib = mis_weight * brdf * cos_theta * light_radiance * shadow_transmittance / light_pdf;
                }

                direct_lighting += light_contrib;
            }
        }        
    }

    return direct_lighting;
}

float Integrator::PowerHeuristic(float pdf1, float pdf2, int beta)
{
    if (!std::isfinite(pdf1) || pdf1 < 0.0f) {
        pdf1 = 0.0f;
    }
    if (!std::isfinite(pdf2) || pdf2 < 0.0f) {
        pdf2 = 0.0f;
    }

    pdf1 = std::max(pdf1, 1e-10f);
    pdf2 = std::max(pdf2, 1e-10f);
    
    float p1 = std::pow(pdf1, beta);
    float p2 = std::pow(pdf2, beta);
    if (std::isinf(p1)) return 1.0f;
    if (std::isinf(p2)) return 0.0f;
    
    return p1 / (p1 + p2);
}

// Shadow transmittance calculation
Vector3f Integrator::CalculateShadowTransmittance(const Ray &shadow_ray,
                                                  const Scene &world,
                                                  Sampler& sampler,
                                                  int initial_medium_id,
                                                  const Hittable* target_light_shape,
                                                  const Medium* initial_medium)
{
    Vector3f transmittance(1.0f);
    Ray current_ray = shadow_ray;
    int medium_id = initial_medium_id;
    const Medium* medium = initial_medium ? initial_medium : world.GetMedium(medium_id).get();

    // Outside media, with every surface opaque, the loop below can only return
    // 0 or 1 and never changes medium: reduce it to a single occlusion query.
    if (!medium && world.HasOnlyOpaqueSurfaces()) {
        float t_light = Infinity;
        if (target_light_shape) {
            Hit_Payload light_hit;
            if (!target_light_shape->isHit(shadow_ray, Vector2f(Epsilon, Infinity), light_hit))
                return Vector3f(0.0f);
            t_light = light_hit.t;
        }
        return world.Occluded(shadow_ray, Vector2f(Epsilon, t_light), target_light_shape) ? Vector3f(0.0f)
                                                                                           : Vector3f(1.0f);
    }

    for (int bounce = 0; bounce < 32; bounce++) {
        Hit_Payload hit;
        bool hit_surface = world.isHit(current_ray, Vector2f(Epsilon, Infinity), hit);

        if (!hit_surface && target_light_shape)
            return Vector3f(0.0f);

        // Calculate the current segment's transmittance.

        if (medium) {
            transmittance *= medium->Transmittance(current_ray, hit_surface ? hit.t : Infinity, sampler);

            if (glm::length(transmittance) < 1e-6f) 
                return Vector3f(0.0f); // Early withdrawal
        }

        if (!hit_surface)
            return transmittance;

        // Check what was hit
        if (!hit.mat) {
            // There is no material. It might be an index-matching surface. Continue propagation.
            medium_id = world.UpdateMediumId(current_ray, hit, medium_id);
            medium = world.GetMedium(medium_id).get();
            current_ray = Ray::SpawnRay(hit.p, current_ray.direction(), hit.geometric_normal);
            continue;
        }
        if (hit.hit_object == target_light_shape && hit.mat->IsEmit()) return transmittance;
        // Opacity describes a stochastic hole, not refractive transparency.
        // Its expectation can be evaluated deterministically on a shadow ray.
        transmittance *= 1.0f - hit.mat->Opacity(hit.uv);
        if (glm::compMax(transmittance) <= 0.0f) return Vector3f(0.0f);
        current_ray = Ray::SpawnRay(hit.p, current_ray.direction(), hit.geometric_normal);
    }

    return Vector3f(0.0f);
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
    // Value-initialized (zeroed) buffers.
    float_pixels = std::make_unique<float[]>(pixels * 4);
    albedo_pixels = std::make_unique<float[]>(pixels * 3);
    normal_pixels = std::make_unique<float[]>(pixels * 3);
}

const float *Integrator::GetFloatPixels() const 
{
    return float_pixels.get();    
}

void Integrator::Clean()
{
    // delete[] pixels;
    float_pixels.reset();
}
