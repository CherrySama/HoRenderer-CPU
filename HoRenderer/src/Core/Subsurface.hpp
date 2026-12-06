/*
    Created by Yinghao He on 2026-10-25
*/
#pragma once

#include "Material.hpp"

namespace Subsurface {
// Invert the van de Hulst multiple-scattering albedo fit quoted by OpenPBR.
// This fit assumes an index-matched boundary; it is not a dielectric-boundary fit.
SampledSpectrum SingleScatteringAlbedo(const SampledSpectrum& color, float anisotropy);

// Homogeneous, object-local BSSRDF with diffuse entry/exit boundaries. Coefficients
// are frozen at the entry UV; only the owning closed shape bounds the random walk.
BSDFSample Sample(const Hit_Payload& entry,
                  const SampledSpectrum& color,
                  const SampledSpectrum& mean_free_path,
                  float anisotropy,
                  Sampler& sampler);
} // namespace Subsurface
