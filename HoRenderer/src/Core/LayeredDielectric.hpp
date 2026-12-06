/*
    Created by Yinghao He on 2026-10-25
*/
#pragma once

#include "Material.hpp"
#include "SurfaceLobes.hpp"

struct OpenPBRParameters;
class Medium;

// Sampling-only transport through exterior/coat/base boundaries (including thin-film
// interference and continuous hero-wavelength dispersion).
class LayeredDielectric {
public:
    LayeredDielectric(const OpenPBRParameters&, std::shared_ptr<Medium>);
    BSDFSample Sample(const OpenPBRParameters&,
                      const Material&,
                      const SurfaceLobes::GGXRoughnessTable& coat,
                      const Ray&,
                      const Hit_Payload&,
                      Sampler&) const;

private:
    SurfaceLobes::GGXRoughnessTable bare;
    SurfaceLobes::GGXRoughnessTable covered;
    std::shared_ptr<Medium> medium;
};
