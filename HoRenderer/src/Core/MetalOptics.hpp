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
    // Neutral tint describes the bare metal. A nonwhite tint imports legacy
    // albedo at F0 and (where representable) F82; the F82 tint is clamped
    // to OpenPBR's [0,1] range. Its tinted grazing endpoint cannot be preserved
    // by OpenPBR, whose metal Fresnel tends to white at grazing incidence.
    OpenPBRParameters ToOpenPBR(SurfaceScalar roughness_u, SurfaceScalar roughness_v,
                               SurfaceColor tint = {}) const;
};

// Convert squared U/V GGX widths into OpenPBR's RMS width and aspect ratio.
// Data maps are evaluated in linear space; a local U/V swap rotates the supplied
// tangent map by 90 degrees. U/V are defined relative to the geometry tangent,
// unlike the old material's normal-derived, UV-independent sampling frame.
void SetAnisotropicRoughness(OpenPBRParameters& parameters,
                            SurfaceScalar roughness_u, SurfaceScalar roughness_v);
