/*
    Created by Yinghao He on 2026-10-25
*/
#pragma once

#include "Material.hpp"
#include "SurfaceLobes.hpp"

struct OpenPBRParameters;
class Medium;

// Sampling-only transport through exterior/coat/base boundaries. A virtual coating
// preserves its refractive interfaces and optical depth, but neglects its lateral
// displacement. Rough interfaces use the compensated GGX approximation.
// Standalone thick transport is bounded by one owning shape; the scene integrator
// instead receives a boundary continuation and traces the real interior itself.
// Thin mode mirrors the
// coating on the back of the sheet. There is no local directional PDF for the
// integrated internal paths, so the caller must not apply competing local NEE.
// Dispersive paths select one RGB channel for the entire internal walk, retaining
// its Cauchy IOR at each boundary. Exterior IOR is supplied explicitly by the scene.
class LayeredDielectric {
public:
    LayeredDielectric(const OpenPBRParameters&, std::shared_ptr<Medium>);
    BSDFSample Sample(const OpenPBRParameters&, const Material&, const SurfaceLobes::GGXRoughnessTable& coat,
                      const Ray&, const Hit_Payload&, Sampler&) const;

private:
    std::vector<SurfaceLobes::GGXRoughnessTable> bare;
    std::vector<SurfaceLobes::GGXRoughnessTable> covered;
    std::shared_ptr<Medium> medium;
};
