/*
    Shared nested-dielectric & participating-medium boundary tracker for camera and photon transport.
*/
#include "MediumTracker.hpp"

void MediumTracker::Reset(const Scene& world, int initial_medium_id, SampledWavelengths& lambda)
{
    interiors.clear();
    current_medium_id = initial_medium_id;
    current_medium = world.GetMedium(current_medium_id);
    if (current_medium && current_medium->IsDispersive())
        lambda.TerminateSecondary();
    current_ior = current_medium ? current_medium->RefractiveIndex(lambda.Hero()) : 1.0f;
    known_ior = bool(current_medium);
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

void MediumTracker::PrepareSurfaceHit(const Scene& world,
                                      Hit_Payload& hit,
                                      SampledWavelengths& lambda,
                                      std::shared_ptr<Material>& out_material_variant) const
{
    if (!hit.mat)
        return;

    if (hit.mat->IsDispersive(hit.uv))
        lambda.TerminateSecondary();

    if (hit.mat->OwnsInteriorMedium() && hit.front_face && hit.interior_medium_id >= 0) {
        if (const auto explicit_interior = world.GetMedium(hit.interior_medium_id)) {
            if (explicit_interior->IsDispersive())
                lambda.TerminateSecondary();
            hit.interior_ior = explicit_interior->RefractiveIndex(lambda.Hero());
        }
    }

    if (known_ior) {
        float exterior_ior = current_ior;
        if (!hit.front_face && hit.mat->OwnsInteriorMedium()) {
            hit.interior_ior = current_ior;
            const auto exterior = world.GetMedium(hit.exterior_medium_id);
            exterior_ior = exterior ? exterior->RefractiveIndex(lambda.Hero()) : hit.mat->ExteriorIOR();
            for (auto i = interiors.rbegin(); i != interiors.rend(); ++i) {
                if (i->owner == hit.hit_object) {
                    exterior_ior = i->exterior_ior;
                    break;
                }
            }
        }
        if ((out_material_variant = hit.mat->InMedium(exterior_ior)))
            hit.mat = out_material_variant.get();
    }
}

std::shared_ptr<Medium> MediumTracker::TransmittedMedium(const Scene& world,
                                                         const Ray& ray,
                                                         const Hit_Payload& hit) const
{
    if (!hit.mat || !hit.mat->OwnsInteriorMedium())
        return world.GetMedium(world.UpdateMediumId(ray, hit, current_medium_id));
    if (hit.front_face)
        return hit.interior_medium_id >= 0 ? world.GetMedium(hit.interior_medium_id) : hit.mat->InteriorMedium(hit.uv);
    for (auto i = interiors.rbegin(); i != interiors.rend(); ++i) {
        if (i->owner == hit.hit_object)
            return i->exterior;
    }
    return world.GetMedium(hit.exterior_medium_id);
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

    auto next = TransmittedMedium(world, ray, hit);
    if (dielectric) {
        if (hit.front_face) {
            if (!known_ior)
                current_ior = hit.mat->ExteriorIOR();
            known_ior = true;
            interiors.push_back({hit.hit_object, current_medium_id, current_medium, current_ior});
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
    current_medium = std::move(next);

    return dielectric ? (static_cast<double>(current_ior) / incident_ior) : 1.0;
}
