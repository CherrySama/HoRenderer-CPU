/*
    Created by Yinghao He on 2026-11-29
*/
#pragma once

#include <OpenImageDenoise/oidn.hpp>
#include <vector>

// Accumulates unfiltered linear radiance and periodically resolves a display image.
// Albedo and normal guides are accumulated alongside radiance, prefiltered by OIDN
// (they are noisy through glass, volumes and depth of field), then used with
// cleanAux so the main filter can preserve edges and textures.
class ProgressiveImage {
public:
    ProgressiveImage(int width, int height, int threads);
    // rgba: 4 floats per pixel; albedo and normal: 3 floats per pixel.
    void AddSample(const float* rgba, const float* albedo, const float* normal);
    const float* DisplayPixels() const;
    unsigned int SampleCount() const { return samples; }
    bool DisplayUpdated() const { return display_updated; }

private:
    void CheckDenoiser();
    std::vector<float> radiance, albedo, normal;
    std::vector<float> clean_albedo, clean_normal;
    std::vector<float> denoised;
    oidn::DeviceRef device;
    oidn::FilterRef filter, albedo_filter, normal_filter;
    unsigned int samples = 0;
    bool display_updated = false;
};
