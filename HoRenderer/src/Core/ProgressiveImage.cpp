#include "ProgressiveImage.hpp"
#include <stdexcept>
#include <string>

ProgressiveImage::ProgressiveImage(int width, int height, int threads)
    : radiance(size_t(width) * height * 3), denoised(radiance.size()),
      device(oidn::newDevice(oidn::DeviceType::CPU))
{
    if (!device) throw std::runtime_error("Could not create the OIDN CPU device");
    device.set("numThreads", threads);
    device.commit();
    CheckDenoiser();
    filter = device.newFilter("RT");
    CheckDenoiser();
    filter.setImage("color", radiance.data(), oidn::Format::Float3, width, height);
    filter.setImage("output", denoised.data(), oidn::Format::Float3, width, height);
    filter.set("hdr", true);
    filter.commit();
    CheckDenoiser();
}

void ProgressiveImage::CheckDenoiser()
{
    const char* message = nullptr;
    if (device.getError(message) != oidn::Error::None)
        throw std::runtime_error(std::string("OIDN: ") + (message ? message : "unknown error"));
}

void ProgressiveImage::AddSample(const float* rgba)
{
    const float weight = 1.f / ++samples;
    for (size_t i = 0; i < radiance.size() / 3; ++i) {
        for (int c = 0; c < 3; ++c) {
            float& mean = radiance[i * 3 + c];
            mean += (rgba[i * 4 + c] - mean) * weight;
        }
    }
    // Early feedback at powers of two, then update every 16 samples.
    display_updated = (samples <= 16 && (samples & (samples - 1)) == 0) || samples % 16 == 0;
    if (display_updated) {
        filter.execute();
        CheckDenoiser();
    }
}

const float* ProgressiveImage::DisplayPixels() const
{
    return denoised.data();
}
