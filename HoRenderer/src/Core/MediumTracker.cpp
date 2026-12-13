/*
    Shared nested-dielectric & participating-medium boundary tracker for camera and photon transport.
*/
#include "MediumTracker.hpp"

void MediumTracker::Reset(const Scene& world, int initial_medium_id, SampledWavelengths& lambda)
{
    interiors.clear();
    current_medium_id = initial_medium_id;
    current_medium = world.GetMedium(current_medium_id).get();
    current_owned_medium.reset();
    cached_coeffs_medium = nullptr;
    if (current_medium && current_medium->IsDispersive())
        lambda.TerminateSecondary();
    current_ior = current_medium ? current_medium->RefractiveIndex(lambda.Hero()) : 1.0f;
    known_ior = (current_medium != nullptr);
}

int MediumTracker::InferInitialMediumId(const Scene& world, const Ray& ray, int default_medium_id)
{
    if (default_medium_id >= 0)
        return default_medium_id;
    Hit_Payload probe_hit;
    if (world.isHit(ray, Vector2f(Epsilon, Infinity), probe_hit)) {
        if (!probe_hit.front_face && probe_hit.interior_medium_id != probe_hit.exterior_medium_id && !probe_hit.mat)
            return probe_hit.interior_medium_id;
        if (probe_hit.front_face && probe_hit.exterior_medium_id >= 0)
            return probe_hit.exterior_medium_id;
    }
    return default_medium_id;
}

TransportContext MediumTracker::ResolveContext(const Scene& world,
                                               Hit_Payload& hit,
                                               SampledWavelengths& lambda) const
{
    TransportContext ctx;
    ctx.lambda = &lambda;
    ctx.incident_medium = current_medium;
    ctx.scene_transport = hit.scene_transport;

    if (!hit.mat)
        return ctx;

    if (hit.mat->IsDispersive(hit.uv))
        lambda.TerminateSecondary();

    if (hit.mat->OwnsInteriorMedium() && hit.front_face && hit.interior_medium_id >= 0) {
        if (const Medium* explicit_interior = world.GetMedium(hit.interior_medium_id).get()) {
            if (explicit_interior->IsDispersive())
                lambda.TerminateSecondary();
            hit.interior_ior = explicit_interior->RefractiveIndex(lambda.Hero());
        }
    }
    ctx.interior_ior = hit.interior_ior;

    if (known_ior) {
        float exterior_ior = current_ior;
        if (!hit.front_face && hit.mat->OwnsInteriorMedium()) {
            hit.interior_ior = current_ior;
            ctx.interior_ior = current_ior;
            const Medium* exterior = world.GetMedium(hit.exterior_medium_id).get();
            exterior_ior = exterior ? exterior->RefractiveIndex(lambda.Hero()) : hit.mat->ExteriorIOR();
            for (auto i = interiors.rbegin(); i != interiors.rend(); ++i) {
                if (i->owner == hit.hit_object) {
                    exterior_ior = i->exterior_ior;
                    break;
                }
            }
        }
        hit.exterior_ior = exterior_ior;
        ctx.exterior_ior = exterior_ior;
    } else {
        hit.exterior_ior = hit.mat->ExteriorIOR();
        ctx.exterior_ior = hit.exterior_ior;
    }
    return ctx;
}

const Medium* MediumTracker::TransmittedMedium(const Scene& world,
                                               const Ray& ray,
                                               const Hit_Payload& hit,
                                               std::shared_ptr<Medium>* owned_out) const
{
    if (owned_out)
        owned_out->reset();
    if (!hit.mat || !hit.mat->OwnsInteriorMedium())
        return world.GetMedium(world.UpdateMediumId(ray, hit, current_medium_id)).get();
    if (hit.front_face) {
        if (hit.interior_medium_id >= 0)
            return world.GetMedium(hit.interior_medium_id).get();
        if (const Medium* cm = hit.mat->ConstInteriorMedium())
            return cm;
        auto m = hit.mat->InteriorMedium(hit.uv);
        const Medium* ptr = m.get();
        if (owned_out)
            *owned_out = std::move(m);
        return ptr;
    }
    for (auto i = interiors.rbegin(); i != interiors.rend(); ++i) {
        if (i->owner == hit.hit_object) {
            if (owned_out && i->owned_exterior)
                *owned_out = i->owned_exterior;
            return i->exterior;
        }
    }
    return world.GetMedium(hit.exterior_medium_id).get();
}

double MediumTracker::CrossBoundary(const Scene& world,
                                    const Ray& ray,
                                    const Hit_Payload& hit,
                                    SampledWavelengths& lambda)
{
    const bool dielectric = hit.mat && hit.mat->OwnsInteriorMedium();
    const double incident_ior = known_ior || !dielectric
        ? static_cast<double>(current_ior)
        : static_cast<double>(hit.front_face
                                  ? hit.mat->ExteriorIOR()
                                  : hit.mat->InteriorIOR(hit.uv, lambda.Hero()));

    std::shared_ptr<Medium> next_owned;
    const Medium* next = TransmittedMedium(world, ray, hit, &next_owned);
    if (dielectric) {
        if (hit.front_face) {
            if (!known_ior)
                current_ior = hit.mat->ExteriorIOR();
            known_ior = true;
            interiors.push_back({hit.hit_object, current_medium_id, current_medium, std::move(current_owned_medium), current_ior});
            current_medium_id = hit.interior_medium_id;
            current_ior = (hit.interior_medium_id >= 0 && next)
                ? next->RefractiveIndex(lambda.Hero())
                : hit.mat->InteriorIOR(hit.uv, lambda.Hero());
        } else {
            current_medium_id = hit.exterior_medium_id;
            current_ior = hit.mat->ExteriorIOR();
            for (size_t i = interiors.size(); i > 0; --i) {
                if (interiors[i - 1].owner == hit.hit_object) {
                    current_medium_id = interiors[i - 1].exterior_id;
                    current_ior = interiors[i - 1].exterior_ior;
                    if (!next_owned && interiors[i - 1].owned_exterior)
                        next_owned = std::move(interiors[i - 1].owned_exterior);
                    interiors.erase(interiors.begin() + (i - 1), interiors.end());
                    break;
                }
            }
        }
    } else {
        current_medium_id = world.UpdateMediumId(ray, hit, current_medium_id);
        if (next && next->IsDispersive())
            lambda.TerminateSecondary();
        current_ior = next ? next->RefractiveIndex(lambda.Hero()) : 1.0f;
        known_ior = true;
    }
    current_medium = next;
    current_owned_medium = std::move(next_owned);
    if (cached_coeffs_medium != current_medium)
        cached_coeffs_medium = nullptr;

    return dielectric ? (static_cast<double>(current_ior) / incident_ior) : 1.0;
}

bool MediumTracker::GetHomogeneousCoeffs(const SampledWavelengths& lambda,
                                         SampledSpectrum& out_sigma_s,
                                         SampledSpectrum& out_sigma_t) const
{
    if (!current_medium)
        return false;
    if (cached_coeffs_medium == current_medium) {
        out_sigma_s = cached_sigma_s;
        out_sigma_t = cached_sigma_t;
        return true;
    }
    if (!current_medium->TryGetHomogeneousCoeffs(lambda, cached_sigma_s, cached_sigma_t))
        return false;
    cached_coeffs_medium = current_medium;
    out_sigma_s = cached_sigma_s;
    out_sigma_t = cached_sigma_t;
    return true;
}
