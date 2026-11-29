#pragma once

#include <OpenImageDenoise/oidn.hpp>
#include <vector>

// Accumulates unfiltered linear radiance and periodically resolves a display image.
class ProgressiveImage {
public:
    ProgressiveImage(int width, int height, int threads);
    void AddSample(const float* rgba);
    const float* DisplayPixels() const;
    unsigned int SampleCount() const { return samples; }
    bool DisplayUpdated() const { return display_updated; }

private:
    void CheckDenoiser();
    std::vector<float> radiance;
    std::vector<float> denoised;
    oidn::DeviceRef device;
    oidn::FilterRef filter;
    unsigned int samples = 0;
    bool display_updated = false;
};
