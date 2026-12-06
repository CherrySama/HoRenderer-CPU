/*
    Created by Yinghao He on 2026-10-25
*/
#pragma once

#include "OpenPBR.hpp"

// Air-relative authoring data in the renderer's RGB working space. Keep these source
// constants when importing a measured metal; F0/F82 is a lossy RGB fit and
// cannot serve as the source of a future wavelength-dependent spectrum.
struct MetalOptics {
    Vector3f eta;
    Vector3f k;

    Vector3f Fresnel(float cosine) const;
    OpenPBRParameters ToOpenPBR(SurfaceScalar roughness_u, SurfaceScalar roughness_v,
                               SurfaceColor tint = {}) const;

    // Import measured spectral complex IOR (eta(lambda), k(lambda) in nm) into OpenPBR F82-tint parameters.
    static OpenPBRParameters FromSpectra(const PiecewiseLinearSpectrum& eta_spec,
                                         const PiecewiseLinearSpectrum& k_spec,
                                         SurfaceScalar roughness_u,
                                         SurfaceScalar roughness_v,
                                         SurfaceColor tint = {});
};

// Convert squared U/V GGX widths into OpenPBR's RMS width and aspect ratio.
// Data maps are evaluated in linear space; a local U/V swap rotates the supplied
// tangent map by 90 degrees. U/V are defined relative to the geometry tangent,
// unlike the old material's normal-derived, UV-independent sampling frame.
void SetAnisotropicRoughness(OpenPBRParameters& parameters,
                            SurfaceScalar roughness_u, SurfaceScalar roughness_v);
