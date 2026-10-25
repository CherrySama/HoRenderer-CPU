/*
    Created by Yinghao He on 2025-06-22
*/
#pragma once

#include "Material.hpp"

namespace Subsurface {
// Invert the van de Hulst multiple-scattering albedo fit quoted by OpenPBR.
// This fit assumes an index-matched boundary; it is not a dielectric-boundary fit.
Vector3f SingleScatteringAlbedo(const Vector3f& color, float anisotropy);

// Homogeneous, object-local BSSRDF with diffuse entry/exit boundaries. Coefficients
// are frozen at the entry UV; only the owning closed shape bounds the random walk.
// Other objects/lights inside that shape are not part of this surface BSSRDF.
// Radius zero is handled by the caller as a local diffuse limit.
BSDFSample Sample(const Hit_Payload& entry, const Vector3f& color,
                  const Vector3f& mean_free_path, float anisotropy, Sampler& sampler);
}
