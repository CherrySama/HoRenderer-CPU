/*
    Lossless 16-bit-per-channel (48-bit RGB) PNG export with ACES + sRGB tone mapping.
*/
#include "ImageExport.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <vector>

#if __has_include(<zlib.h>)
#include <zlib.h>
#define HORENDERER_HAS_ZLIB 1
#else
#define HORENDERER_HAS_ZLIB 0
#endif

namespace {

uint32_t ComputeCRC32(const uint8_t* data, size_t len, uint32_t crc = 0xFFFFFFFFu)
{
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b)
            crc = (crc >> 1) ^ (0xEDB88320u & (-(crc & 1u)));
    }
    return crc;
}

void AppendBE32(std::vector<uint8_t>& out, uint32_t v)
{
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
}

void WritePNGChunk(std::ofstream& out, const char type[4], const uint8_t* payload, uint32_t len)
{
    const uint8_t len_be[4] = {
        static_cast<uint8_t>((len >> 24) & 0xFFu),
        static_cast<uint8_t>((len >> 16) & 0xFFu),
        static_cast<uint8_t>((len >> 8) & 0xFFu),
        static_cast<uint8_t>(len & 0xFFu)
    };
    out.write(reinterpret_cast<const char*>(len_be), 4);
    out.write(type, 4);
    if (len > 0 && payload)
        out.write(reinterpret_cast<const char*>(payload), len);

    uint32_t crc = ComputeCRC32(reinterpret_cast<const uint8_t*>(type), 4, 0xFFFFFFFFu);
    if (len > 0 && payload)
        crc = ComputeCRC32(payload, len, crc);
    crc ^= 0xFFFFFFFFu;
    const uint8_t crc_be[4] = {
        static_cast<uint8_t>((crc >> 24) & 0xFFu),
        static_cast<uint8_t>((crc >> 16) & 0xFFu),
        static_cast<uint8_t>((crc >> 8) & 0xFFu),
        static_cast<uint8_t>(crc & 0xFFu)
    };
    out.write(reinterpret_cast<const char*>(crc_be), 4);
}

inline uint16_t TonemapACESToSRGB16(float radiance)
{
    const double c = radiance > 0.0f ? static_cast<double>(radiance) : 0.0;
    const double mapped = std::clamp((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14), 0.0, 1.0);
    const double srgb = mapped <= 0.0031308 ? (12.92 * mapped) : (1.055 * std::pow(mapped, 1.0 / 2.4) - 0.055);
    return static_cast<uint16_t>(std::clamp(srgb * 65535.0 + 0.5, 0.0, 65535.0));
}

} // namespace

bool WritePNG16BitTonemapped(const std::string& path, int width, int height, const float* linear_rgb)
{
    if (width <= 0 || height <= 0 || !linear_rgb)
        return false;

    constexpr size_t kBpp = 6; // 16-bit RGB = 6 bytes per pixel
    const size_t row_data_bytes = static_cast<size_t>(width) * kBpp;
    const size_t row_stride = 1 + row_data_bytes;
    std::vector<uint8_t> scanlines(static_cast<size_t>(height) * row_stride);
    std::vector<uint8_t> raw_row(row_data_bytes);

    for (int y = 0; y < height; ++y) {
        const float* src = linear_rgb + static_cast<size_t>(y) * static_cast<size_t>(width) * 3;
        for (int x = 0; x < width; ++x) {
            const uint16_t r16 = TonemapACESToSRGB16(src[x * 3 + 0]);
            const uint16_t g16 = TonemapACESToSRGB16(src[x * 3 + 1]);
            const uint16_t b16 = TonemapACESToSRGB16(src[x * 3 + 2]);
            raw_row[x * 6 + 0] = static_cast<uint8_t>(r16 >> 8);
            raw_row[x * 6 + 1] = static_cast<uint8_t>(r16 & 0xFFu);
            raw_row[x * 6 + 2] = static_cast<uint8_t>(g16 >> 8);
            raw_row[x * 6 + 3] = static_cast<uint8_t>(g16 & 0xFFu);
            raw_row[x * 6 + 4] = static_cast<uint8_t>(b16 >> 8);
            raw_row[x * 6 + 5] = static_cast<uint8_t>(b16 & 0xFFu);
        }

        uint8_t* dst = scanlines.data() + static_cast<size_t>(y) * row_stride;
#if HORENDERER_HAS_ZLIB
        dst[0] = 1; // PNG Filter 1 (Sub): predicts from left neighbor at stride kBpp = 6
        for (size_t i = 0; i < row_data_bytes; ++i) {
            const uint8_t prev = (i >= kBpp) ? raw_row[i - kBpp] : 0;
            dst[1 + i] = static_cast<uint8_t>(raw_row[i] - prev);
        }
#else
        dst[0] = 0; // PNG Filter 0 (None)
        std::copy(raw_row.begin(), raw_row.end(), dst + 1);
#endif
    }

    std::vector<uint8_t> zlib_stream;
#if HORENDERER_HAS_ZLIB
    uLongf bound = compressBound(static_cast<uLong>(scanlines.size()));
    zlib_stream.resize(bound);
    if (compress2(zlib_stream.data(), &bound, scanlines.data(),
                  static_cast<uLong>(scanlines.size()), Z_DEFAULT_COMPRESSION) != Z_OK) {
        return false;
    }
    zlib_stream.resize(bound);
#else
    zlib_stream.reserve(scanlines.size() + (scanlines.size() / 65535 + 2) * 5 + 6);
    zlib_stream.push_back(0x78);
    zlib_stream.push_back(0x01);

    uint32_t s1 = 1, s2 = 0;
    size_t offset = 0;
    while (offset < scanlines.size()) {
        const size_t chunk = std::min<size_t>(65535, scanlines.size() - offset);
        const bool is_final = (offset + chunk == scanlines.size());
        zlib_stream.push_back(is_final ? 0x01 : 0x00);
        const uint16_t len16 = static_cast<uint16_t>(chunk);
        const uint16_t nlen16 = static_cast<uint16_t>(~len16);
        zlib_stream.push_back(static_cast<uint8_t>(len16 & 0xFFu));
        zlib_stream.push_back(static_cast<uint8_t>(len16 >> 8));
        zlib_stream.push_back(static_cast<uint8_t>(nlen16 & 0xFFu));
        zlib_stream.push_back(static_cast<uint8_t>(nlen16 >> 8));
        zlib_stream.insert(zlib_stream.end(), scanlines.begin() + offset, scanlines.begin() + offset + chunk);

        size_t rem = chunk;
        const uint8_t* p = scanlines.data() + offset;
        while (rem > 0) {
            const size_t block = std::min<size_t>(5552, rem);
            for (size_t i = 0; i < block; ++i) {
                s1 += p[i];
                s2 += s1;
            }
            s1 %= 65521u;
            s2 %= 65521u;
            p += block;
            rem -= block;
        }
        offset += chunk;
    }
    AppendBE32(zlib_stream, (s2 << 16) | s1);
#endif

    std::ofstream out(path, std::ios::binary);
    if (!out)
        return false;

    static constexpr uint8_t kPNGSig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    out.write(reinterpret_cast<const char*>(kPNGSig), 8);

    std::vector<uint8_t> ihdr;
    ihdr.reserve(13);
    AppendBE32(ihdr, static_cast<uint32_t>(width));
    AppendBE32(ihdr, static_cast<uint32_t>(height));
    ihdr.push_back(16); // 16-bit per channel
    ihdr.push_back(2);  // Truecolor RGB
    ihdr.push_back(0);
    ihdr.push_back(0);
    ihdr.push_back(0);
    WritePNGChunk(out, "IHDR", ihdr.data(), static_cast<uint32_t>(ihdr.size()));
    WritePNGChunk(out, "IDAT", zlib_stream.data(), static_cast<uint32_t>(zlib_stream.size()));
    WritePNGChunk(out, "IEND", nullptr, 0);
    return bool(out);
}
