/*
    Shared nested-dielectric & participating-medium boundary tracker for camera and photon transport.
*/
#pragma once

#include "Hittable.hpp"
#include "Material.hpp"
#include "Medium.hpp"
#include "Scene.hpp"

#include <memory>
#include <vector>

class MediumTracker {
public:
    MediumTracker() = default;

    // Resets tracker for a new ray starting in `initial_medium_id` (reusing internal stack capacity).
    void Reset(const Scene& world, int initial_medium_id, SampledWavelengths& lambda);

    // Infers starting medium when `default_medium_id < 0` by probing the nearest medium boundary along `ray`.
    static int InferInitialMediumId(const Scene& world, const Ray& ray, int default_medium_id);

    // Binds dispersive wavelength termination, explicit interior IOR, and exterior-medium material variant on `hit`.
    void PrepareSurfaceHit(const Scene& world,
                           Hit_Payload& hit,
                           SampledWavelengths& lambda,
                           std::shared_ptr<Material>& out_material_variant) const;

    // Medium on the far side of `hit` if the ray transmits across it.
    std::shared_ptr<Medium> TransmittedMedium(const Scene& world, const Ray& ray, const Hit_Payload& hit) const;

    // Updates medium, dielectric stack, and IOR across `hit`.
    // Returns eta = new_ior / incident_ior for dielectric surfaces (or 1.0 otherwise).
    double CrossBoundary(const Scene& world,
                         const Ray& ray,
                         const Hit_Payload& hit,
                         SampledWavelengths& lambda);

    int CurrentMediumId() const { return current_medium_id; }
    const std::shared_ptr<Medium>& CurrentMedium() const { return current_medium; }
    float CurrentIOR() const { return current_ior; }
    bool KnownIOR() const { return known_ior; }

private:
    struct InteriorState {
        const Hittable* owner = nullptr;
        int exterior_id = -1;
        std::shared_ptr<Medium> exterior;
        float exterior_ior = 1.0f;
    };

    int current_medium_id = -1;
    std::shared_ptr<Medium> current_medium;
    float current_ior = 1.0f;
    bool known_ior = false;
    std::vector<InteriorState> interiors;
};
