/*
    Created by Yinghao He on 2025-05-20
*/
#include "Sampler.hpp"
#include "SobolMatrices1024x52.hpp"

namespace {
uint64_t MixBits64(uint64_t value)
{
    value = (value ^ (value >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    value = (value ^ (value >> 27)) * UINT64_C(0x94d049bb133111eb);
    return value ^ (value >> 31);
}

uint32_t ReverseBits32(uint32_t value)
{
    value = (value >> 16) | (value << 16);
    value = ((value & 0xff00ff00u) >> 8) | ((value & 0x00ff00ffu) << 8);
    value = ((value & 0xf0f0f0f0u) >> 4) | ((value & 0x0f0f0f0fu) << 4);
    value = ((value & 0xccccccccu) >> 2) | ((value & 0x33333333u) << 2);
    return ((value & 0xaaaaaaaau) >> 1) | ((value & 0x55555555u) << 1);
}

// Laine-Karras fast Owen scrambling, as used by PBRT. Reversing the bits
// makes this a prefix-preserving permutation, retaining Sobol stratification.
uint32_t OwenScramble(uint32_t value, uint32_t seed)
{
    value = ReverseBits32(value);
    value ^= value * 0x3d20adeau;
    value += seed;
    value *= (seed >> 16) | 1u;
    value ^= value * 0x05526c56u;
    value ^= value * 0x53a22864u;
    return ReverseBits32(value);
}
}

float Sampler::random_float() const
{
    if (use_second_sample) {
        use_second_sample = false;
        return cached_sample;
    } else {
        Vector2f sample_2d = get_2d_sample();
        cached_sample = sample_2d.y;
        use_second_sample = true;
        return sample_2d.x;
    }    
}

Vector2f Sampler::get_2d_sample() const
{
    if (last_sample != current_sample || last_pixel_x != pixel_x || last_pixel_y != pixel_y) {
        dimension_pair_index = 0;
        use_second_sample = false;
        cached_sample = 0.0f;
        last_sample = current_sample;
        last_pixel_x = pixel_x;
        last_pixel_y = pixel_y;
    }

    uint64_t sample_index = static_cast<uint64_t>(current_sample);
    if (sequence == SamplingSequence::Independent) {
        // Counter-based per-path draws: no shared RNG state and no dimension
        // wraparound during variable-length null-collision tracking.
        const uint64_t pixel = (uint64_t(uint32_t(pixel_x)) << 32) | uint32_t(pixel_y);
        const uint64_t seed = MixBits64(pixel + UINT64_C(0x9e3779b97f4a7c15)) ^
                              MixBits64(sample_index + UINT64_C(0xd1b54a32d192ed03));
        const uint64_t draw = 2 * uint64_t(dimension_pair_index++);
        auto uniform = [&](uint64_t index) {
            return float(MixBits64(seed + index * UINT64_C(0x9e3779b97f4a7c15)) >> 40) * 0x1p-24f;
        };
        return Vector2f(uniform(draw), uniform(draw + 1));
    }
    const uint64_t pixel = (uint64_t(uint32_t(pixel_x)) << 32) | uint32_t(pixel_y);
    const uint64_t pixel_seed = MixBits64(pixel + UINT64_C(0x9e3779b97f4a7c15));
    const uint64_t draw = 2 * uint64_t(dimension_pair_index++);
    auto scrambled_sobol = [&](uint64_t dimension) {
        // Use the best Sobol dimensions first and keep sample indices aligned.
        // The full dimension (including the table-wrap block) seeds the scramble,
        // so long paths do not repeat the same draws after 1024 dimensions.
        const uint32_t seed = uint32_t(MixBits64(
            pixel_seed + dimension * UINT64_C(0xd1b54a32d192ed03)));
        const uint32_t value = OwenScramble(
            SobolSample(sample_index, int(dimension % SobolMatricesDim)), seed);
        // Truncate to exactly representable floats; rounding can cross strata.
        return float(value >> 8) * 0x1p-24f;
    };
    return Vector2f(scrambled_sobol(draw), scrambled_sobol(draw + 1));
}

Vector3f Sampler::random_unit_vector() const
{
    Vector2f sample = get_2d_sample();  
    float z = sample.x * 2.0f - 1.0f;          
    float phi = sample.y * 2.0f * PI;           
    float r = std::sqrt(std::max(0.0f, 1.0f - z * z));
    return Vector3f(r * std::cos(phi), r * std::sin(phi), z);
}

Vector3f Sampler::random_unit_2Dvector() const
{
    Vector2f sample = get_2d_sample();  
    float theta = sample.x * 2.0f * PI;
    float r = std::sqrt(sample.y);
    return Vector3f(r * std::cos(theta), r * std::sin(theta), 0.0f);
}

Vector3f Sampler::sample_square() const
{
    Vector2f sample = get_2d_sample();
    sample = filter->SampleOffset(sample);
    return Vector3f(sample.x, sample.y, 0.0f);
}

Vector3f Sampler::SampleCosineHemisphere(const Vector3f& normal) const
{
    Vector2f sample = get_2d_sample();
    float cos_theta = std::sqrt(std::max(0.0f, 1.0f - sample.x));
    float sin_theta = std::sqrt(sample.x);
    float phi = 2.0f * PI * sample.y;                

    Vector3f local_direction(sin_theta * std::cos(phi),
                             sin_theta * std::sin(phi),
                             cos_theta);

    return ToWorld(local_direction, normal);
}

Vector3f Sampler::SampleUniformHemisphere(const Vector3f& normal) const
{
    Vector2f sample = get_2d_sample();
    
    // Uniform hemisphere sampling
    float cos_theta = 1.0f - sample.x;  
    float sin_theta = std::sqrt(std::max(0.0f, 1.0f - cos_theta * cos_theta));
    float phi = 2.0f * PI * sample.y;

    Vector3f local_direction(sin_theta * std::cos(phi),
                             sin_theta * std::sin(phi),
                             cos_theta);

    return ToWorld(local_direction, normal);
}

void Sampler::SetCurrentSample(int sample_index)
{
    if (current_sample == sample_index) {
        return;
    }
    current_sample = sample_index;
    dimension_pair_index = 0;
    use_second_sample = false;
    cached_sample = 0.0f;
    last_sample = current_sample;
    last_pixel_x = pixel_x;
    last_pixel_y = pixel_y;
}

void Sampler::SetPixel(int x, int y)
{
    if (pixel_x == x && pixel_y == y) {
        return;
    }
    pixel_x = x;
    pixel_y = y;
    dimension_pair_index = 0;
    use_second_sample = false;
    cached_sample = 0.0f;
    last_sample = current_sample;
    last_pixel_x = pixel_x;
    last_pixel_y = pixel_y;
}
