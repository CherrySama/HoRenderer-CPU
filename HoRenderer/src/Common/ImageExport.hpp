/*
    Lossless 16-bit-per-channel (48-bit RGB) PNG export with ACES + sRGB tone mapping.
*/
#pragma once

#include <string>

bool WritePNG16BitTonemapped(const std::string& path, int width, int height, const float* linear_rgb);
