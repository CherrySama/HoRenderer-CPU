/*
    Created by Yinghao He on 2026-11-29
*/
#include "ProgressiveImage.hpp"
#include <stdexcept>
#include <string>

ProgressiveImage::ProgressiveImage(int width, int height, int threads)
    : radiance(size_t(width) * height * 3), albedo(radiance.size()), normal(radiance.size()),
      clean_albedo(radiance.size()), clean_normal(radiance.size()), denoised(radiance.size()),
      device(oidn::newDevice(oidn::DeviceType::CPU))
{
    if (!device) throw std::runtime_error("Could not create the OIDN CPU device");
    device.set("numThreads", threads);
    device.commit();
    CheckDenoiser();

    // Guide prefilters: denoise the auxiliary buffers in place of a noisy guide.
    albedo_filter = device.newFilter("RT");
    albedo_filter.setImage("albedo", albedo.data(), oidn::Format::Float3, width, height);
    albedo_filter.setImage("output", clean_albedo.data(), oidn::Format::Float3, width, height);
    albedo_filter.commit();
    CheckDenoiser();

    normal_filter = device.newFilter("RT");
    normal_filter.setImage("normal", normal.data(), oidn::Format::Float3, width, height);
    normal_filter.setImage("output", clean_normal.data(), oidn::Format::Float3, width, height);
    normal_filter.commit();
    CheckDenoiser();

    filter = device.newFilter("RT");
    filter.setImage("color", radiance.data(), oidn::Format::Float3, width, height);
    filter.setImage("albedo", clean_albedo.data(), oidn::Format::Float3, width, height);
    filter.setImage("normal", clean_normal.data(), oidn::Format::Float3, width, height);
    filter.setImage("output", denoised.data(), oidn::Format::Float3, width, height);
    filter.set("hdr", true);
    filter.set("cleanAux", true);
    filter.commit();
    CheckDenoiser();
}

void ProgressiveImage::CheckDenoiser()
{
    const char* message = nullptr;
    if (device.getError(message) != oidn::Error::None)
        throw std::runtime_error(std::string("OIDN: ") + (message ? message : "unknown error"));
}

void ProgressiveImage::AddSample(const float* rgba, const float* sample_albedo, const float* sample_normal)
{
    const float weight = 1.f / ++samples;
    for (size_t i = 0; i < radiance.size() / 3; ++i) {
        for (int c = 0; c < 3; ++c) {
            const size_t k = i * 3 + c;
            radiance[k] += (rgba[i * 4 + c] - radiance[k]) * weight;
            albedo[k] += (sample_albedo[k] - albedo[k]) * weight;
            normal[k] += (sample_normal[k] - normal[k]) * weight;
        }
    }
    // Early feedback at powers of two, then update every 16 samples.
    display_updated = (samples <= 16 && (samples & (samples - 1)) == 0) || samples % 16 == 0;
    if (display_updated) {
        albedo_filter.execute();
        CheckDenoiser();
        normal_filter.execute();
        CheckDenoiser();
        filter.execute();
        CheckDenoiser();
    }
}

const float* ProgressiveImage::DisplayPixels() const
{
    return denoised.data();
}
