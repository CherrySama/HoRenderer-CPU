/*
    Created by Yinghao He on 2026-10-25
*/
#pragma once
#include "Util.hpp"
#include <array>

namespace ThinFilm {
// RGB adapter over the wavelength kernel. Spectra are integrated against CIE
// 1931/D65 and projected into bounded linear sRGB reflectance. This is an RGB
// approximation (including gamut clipping), not wavelength path transport.
class Fresnel {
public:
    Fresnel(double incident_ior, double substrate_ior, double film_ior, double thickness, double coverage,
            const Vector3f& metal_f0, const Vector3f& metal_edge_tint, bool compact = false);
    // Bounded exact-key cache of compact profiles for textured shading points.
    static std::shared_ptr<const Fresnel> ForPoint(double incident_ior, double substrate_ior, double film_ior,
                                                   double thickness, const Vector3f& metal_f0,
                                                   const Vector3f& metal_edge_tint);
    Vector3f Dielectric(float cosine, bool inside = false) const;
    Vector3f Metal(float cosine) const;
    Vector3f AverageDielectric() const { return average_dielectric; }
    Vector3f AverageMetal() const { return average_metal; }
    uint64_t CacheId() const { return cache_id; }

private:
    uint64_t cache_id;
    std::vector<float> knots;
    std::vector<Vector3f> outside, metal;
    double incident_ior, substrate_ior;
    Vector3f average_dielectric{0}, average_metal{0};
    Vector3f Lookup(const std::vector<Vector3f>&, float) const;
};
}
