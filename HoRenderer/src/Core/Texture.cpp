/*
    Created by Yinghao He on 2025-05-30
*/
#include "Texture.hpp"
#include <array>
#define STB_IMAGE_IMPLEMENTATION
#include "../Common/stb_image.h"

namespace {

const std::array<float, 256>& GetSRGBToLinearLUT()
{
    static const std::array<float, 256> lut = [] {
        std::array<float, 256> t{};
        for (int i = 0; i < 256; ++i) {
            const float c = static_cast<float>(i) / 255.0f;
            t[i] = SRGBToLinear(Vector3f(c)).x;
        }
        return t;
    }();
    return lut;
}

} // namespace

Vector3f SolidTexture::GetColor(float u, float v) const
{
    return color;
}

ImageTexture::ImageTexture(const std::string &filepath, Encoding encoding)
    : Texture(TextureType::IMAGE), width(0), height(0), channels(0), load_success(false), encoding(encoding)
{
    load_success = LoadImage(filepath);
    if (!load_success) {
        std::cerr << "Failed to load image: " << filepath << std::endl;
    }
}

bool ImageTexture::LoadImage(const std::string &filepath)
{
    unsigned char* data = stbi_load(filepath.c_str(), &width, &height, &channels, 0);
    
    if (!data) {
        std::cerr << "STB failed to load image: " << filepath << std::endl;
        std::cerr << "STB error: " << stbi_failure_reason() << std::endl;
        return false;
    }
    
    int total_size = width * height * channels;
    image_data = std::make_unique<unsigned char[]>(total_size);
    std::memcpy(image_data.get(), data, total_size);

    stbi_image_free(data);
    
    std::cout << "Successfully loaded image: " << filepath 
              << " (" << width << "x" << height << ", " << channels << " channels)" << std::endl;
    
    return true;
}

Vector3f ImageTexture::GetColor(float u, float v) const
{
    if (!load_success || !image_data) {
        return Vector3f(1.0f, 0.0f, 1.0f); 
    }

    u = u - std::floor(u);
    v = 1.0f - (v - std::floor(v)); 
    
    int i = static_cast<int>(u * width);
    int j = static_cast<int>(v * height);
    
    i = std::clamp(i, 0, width - 1);
    j = std::clamp(j, 0, height - 1);

    const int pixel_index = j * width * channels + i * channels;
    const unsigned char r8 = image_data[pixel_index];
    const unsigned char g8 = channels < 3 ? r8 : image_data[pixel_index + 1];
    const unsigned char b8 = channels < 3 ? r8 : image_data[pixel_index + 2];

    if (encoding == Encoding::SRGB) {
        const auto& lut = GetSRGBToLinearLUT();
        return Vector3f(lut[r8], lut[g8], lut[b8]);
    }
    constexpr float kInv255 = 1.0f / 255.0f;
    return Vector3f(r8 * kInv255, g8 * kInv255, b8 * kInv255);
}

HDRTexture::HDRTexture(const std::string &filepath) : Texture(TextureType::HDR), width(0), height(0), channels(0), load_success(false)
{
    load_success = LoadHDR(filepath);
    if (!load_success) {
        std::cerr << "Failed to load HDR image: " << filepath << std::endl;
    }
}

bool HDRTexture::LoadHDR(const std::string &filepath)
{
    float* data = stbi_loadf(filepath.c_str(), &width, &height, &channels, 0);
    
    if (!data) {
        std::cerr << "STB failed to load HDR image: " << filepath << std::endl;
        std::cerr << "STB error: " << stbi_failure_reason() << std::endl;
        return false;
    }

    if (channels < 3) {
        std::cerr << "HDR image must have at least 3 channels (RGB), found: " << channels << std::endl;
        stbi_image_free(data);
        return false;
    }

    int total_size = width * height * channels;
    hdr_data = std::make_unique<float[]>(total_size);
    std::memcpy(hdr_data.get(), data, total_size * sizeof(float));

    stbi_image_free(data);
    
    std::cout << "Successfully loaded HDR image: " << filepath 
              << " (" << width << "x" << height << ", " << channels << " channels)" << std::endl;
    
    return true;
}

Vector3f HDRTexture::GetColor(float u, float v) const
{
    if (!load_success || !hdr_data) {
        return Vector3f(2.0f, 0.0f, 2.0f); 
    }

    u = u - std::floor(u);
    v = v - std::floor(v); 

    int i = static_cast<int>(u * width);
    int j = static_cast<int>(v * height);

    i = std::clamp(i, 0, width - 1);
    j = std::clamp(j, 0, height - 1);

    int pixel_index = j * width * channels + i * channels;

    float r = hdr_data[pixel_index];
    float g = hdr_data[pixel_index + 1];
    float b = hdr_data[pixel_index + 2];
    
    return Vector3f(r, g, b);
}
