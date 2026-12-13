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

    // Binds dispersive wavelength termination, explicit interior IOR, and exact exterior IOR on `hit` & returned context.
    TransportContext ResolveContext(const Scene& world,
                                    Hit_Payload& hit,
                                    SampledWavelengths& lambda) const;

    // Medium on the far side of `hit` if the ray transmits across it.
    // If `owned_out` is provided and the medium is created on-the-fly, ownership is placed in `*owned_out`.
    const Medium* TransmittedMedium(const Scene& world,
                                    const Ray& ray,
                                    const Hit_Payload& hit,
                                    std::shared_ptr<Medium>* owned_out = nullptr) const;

    // Updates medium, dielectric stack, and IOR across `hit`.
    // Returns eta = new_ior / incident_ior for dielectric surfaces (or 1.0 otherwise).
    double CrossBoundary(const Scene& world,
                         const Ray& ray,
                         const Hit_Payload& hit,
                         SampledWavelengths& lambda);

    int CurrentMediumId() const { return current_medium_id; }
    const Medium* CurrentMedium() const { return current_medium; }
    float CurrentIOR() const { return current_ior; }
    bool KnownIOR() const { return known_ior; }

    // Lazily caches (sigma_s, sigma_t) for the active homogeneous medium along the current path's wavelengths.
    bool GetHomogeneousCoeffs(const SampledWavelengths& lambda,
                              SampledSpectrum& out_sigma_s,
                              SampledSpectrum& out_sigma_t) const;

private:
    struct InteriorState {
        const Hittable* owner = nullptr;
        int exterior_id = -1;
        const Medium* exterior = nullptr;
        std::shared_ptr<Medium> owned_exterior;
        float exterior_ior = 1.0f;
    };

    int current_medium_id = -1;
    const Medium* current_medium = nullptr;
    std::shared_ptr<Medium> current_owned_medium;
    float current_ior = 1.0f;
    bool known_ior = false;
    std::vector<InteriorState> interiors;

    mutable const Medium* cached_coeffs_medium = nullptr;
    mutable SampledSpectrum cached_sigma_s{0.0f};
    mutable SampledSpectrum cached_sigma_t{0.0f};
};
