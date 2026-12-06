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
    // rgb, albedo and normal: tightly packed 3 floats per pixel.
    void AddSample(const float* rgb, const float* albedo, const float* normal);
    // Returns current display buffer (live radiance at early spp or when denoiser is toggled off; OIDN otherwise).
    const float* DisplayPixels() const;
    // Runs OIDN on the latest accumulated sample buffer if not already up-to-date and returns denoised HDR RGB.
    const float* ResolveDenoised();
    // Raw unclamped->nonnegative linear sRGB accumulation buffer.
    const float* RawLinearPixels() const { return oidn_color.data(); }

    void SetDenoiseEnabled(bool enabled);
    bool DenoiseEnabled() const { return denoise_enabled; }

    int Width() const { return img_width; }
    int Height() const { return img_height; }
    unsigned int SampleCount() const { return samples; }
    bool DisplayUpdated() const { return display_updated; }

private:
    void CheckDenoiser();
    void RunDenoiser();
    int img_width = 0;
    int img_height = 0;
    std::vector<float> radiance, oidn_color, albedo, normal;
    std::vector<float> clean_albedo, clean_normal;
    std::vector<float> denoised;
    oidn::DeviceRef device;
    oidn::FilterRef filter, albedo_filter, normal_filter;
    unsigned int samples = 0;
    unsigned int denoised_samples = 0;
    bool denoise_enabled = true;
    bool display_updated = false;
};
