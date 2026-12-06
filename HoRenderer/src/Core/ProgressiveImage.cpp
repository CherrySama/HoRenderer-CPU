/*
    Created by Yinghao He on 2026-11-29
*/
#include "ProgressiveImage.hpp"
#include <stdexcept>
#include <string>

ProgressiveImage::ProgressiveImage(int width, int height, int threads)
    : img_width(width), img_height(height),
      radiance(size_t(width) * height * 3), oidn_color(radiance.size()), albedo(radiance.size()), normal(radiance.size()),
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
    filter.setImage("color", oidn_color.data(), oidn::Format::Float3, width, height);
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

void ProgressiveImage::RunDenoiser()
{
    if (samples == 0 || denoised_samples == samples)
        return;
    albedo_filter.execute();
    CheckDenoiser();
    normal_filter.execute();
    CheckDenoiser();
    filter.execute();
    CheckDenoiser();
    denoised_samples = samples;
}

void ProgressiveImage::AddSample(const float* rgb, const float* sample_albedo, const float* sample_normal)
{
    const float weight = 1.f / ++samples;
    for (size_t k = 0; k < radiance.size(); ++k) {
        radiance[k] += (rgb[k] - radiance[k]) * weight;
        albedo[k] += (sample_albedo[k] - albedo[k]) * weight;
        normal[k] += (sample_normal[k] - normal[k]) * weight;
        // Keep running spectral mean unclamped so negative CIE->sRGB observer lobes
        // cancel unbiasedly across samples; clamp only the display/denoiser HDR buffer.
        oidn_color[k] = radiance[k] > 0.0f ? radiance[k] : 0.0f;
    }

    if (!denoise_enabled || samples < 16) {
        // Show live unfiltered spectral convergence on every early sample so volumetric
        // dispersion colors appear immediately at frame 1 without low-spp denoiser smearing.
        display_updated = true;
    } else if (samples == 16 || samples % 16 == 0) {
        RunDenoiser();
        display_updated = true;
    } else {
        display_updated = false;
    }
}

const float* ProgressiveImage::ResolveDenoised()
{
    if (samples == 0)
        return oidn_color.data();
    RunDenoiser();
    return denoised.data();
}

void ProgressiveImage::SetDenoiseEnabled(bool enabled)
{
    if (denoise_enabled == enabled)
        return;
    denoise_enabled = enabled;
    if (denoise_enabled && samples >= 4)
        RunDenoiser();
    display_updated = true;
}

const float* ProgressiveImage::DisplayPixels() const
{
    if (denoise_enabled && denoised_samples > 0 && samples >= 16)
        return denoised.data();
    if (denoise_enabled && denoised_samples == samples && denoised_samples > 0)
        return denoised.data();
    return oidn_color.data();
}
