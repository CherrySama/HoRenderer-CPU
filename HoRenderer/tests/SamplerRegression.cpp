// Standalone: compile with src/Core/Sampler.cpp and src/Core/Filter.cpp,
// using the include paths and compiler flags from .vscode/compile_commands.json.
#include "../src/Core/Sampler.hpp"
#include <array>
#include <cstdlib>
#include <iostream>
#include <vector>

namespace {
void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}
void CheckRange(Vector2f p) {
    Check(p.x >= 0 && p.x < 1 && p.y >= 0 && p.y < 1, "sample range");
}
}

int main() {
    // Every dimension retains one sample per 1/N interval for aligned 2^m
    // blocks, including dimensions after table wrap and nonzero sample blocks.
    for (int pixel : {0, 1, 37}) {
        for (int count : {2, 4, 16, 256}) {
            for (int start : {0, 256}) {
                constexpr int pairs = 514;
                std::vector<int> bins(pairs * 2 * count, 0);
                Sampler sampler(FilterType::UNIFORM);
                sampler.SetPixel(pixel, pixel * 17);
                for (int i = 0; i < count; ++i) {
                    sampler.SetCurrentSample(start + i);
                    for (int pair = 0; pair < pairs; ++pair) {
                        const auto p = sampler.get_2d_sample();
                        CheckRange(p);
                        ++bins[(2 * pair) * count + int(p.x * count)];
                        ++bins[(2 * pair + 1) * count + int(p.y * count)];
                    }
                }
                for (int n : bins) Check(n == 1, "aligned 1D stratification");
            }
        }
        // First pair is a (0,m,2) net: all dyadic rectangles of area 1/N
        // contain exactly one sample, even at low sample counts.
        for (int m = 1; m <= 8; ++m) {
            const int count = 1 << m;
            for (int xbits = 0; xbits <= m; ++xbits) {
                std::vector<int> bins(count, 0);
                Sampler sampler(FilterType::UNIFORM);
                sampler.SetPixel(pixel, pixel * 17);
                for (int i = 0; i < count; ++i) {
                    sampler.SetCurrentSample(i);
                    const auto p = sampler.get_2d_sample();
                    const int nx = 1 << xbits, ny = 1 << (m - xbits);
                    ++bins[int(p.x * nx) * ny + int(p.y * ny)];
                }
                for (int n : bins) Check(n == 1, "first-pair 2D stratification");
            }
        }
    }

    double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0;
    constexpr int pixels = 4096;
    for (int pixel = 0; pixel < pixels; ++pixel) {
        Sampler a(FilterType::UNIFORM), b(FilterType::UNIFORM);
        a.SetPixel(pixel, 9);
        b.SetPixel(pixel, 9);
        const auto first = a.get_2d_sample();
        const auto same = b.get_2d_sample();
        Check(first.x == same.x && first.y == same.y, "deterministic replay");
        sx += first.x; sy += first.y;
        sxx += first.x * first.x; syy += first.y * first.y;
        sxy += first.x * first.y;
        for (int pair = 1; pair < 512; ++pair) a.get_2d_sample();
        const auto wrapped = a.get_2d_sample();
        Check(first.x != wrapped.x || first.y != wrapped.y, "wrap repeats pair");
        b.SetPixel(pixel + 1, 9);
        const auto neighbor = b.get_2d_sample();
        Check(first.x != neighbor.x || first.y != neighbor.y, "neighbor repeats pair");
    }
    const double correlation = (pixels * sxy - sx * sy) /
        std::sqrt((pixels * sxx - sx * sx) * (pixels * syy - sy * sy));
    Check(std::abs(correlation) < 0.05, "first-sample dimension correlation");
    Check(std::abs(sx / pixels - 0.5) < 0.02 &&
          std::abs(sy / pixels - 0.5) < 0.02, "first-sample pixel distribution");

    for (auto sequence : {SamplingSequence::Sobol, SamplingSequence::Independent}) {
        Sampler scalar(FilterType::UNIFORM, sequence), pair(FilterType::UNIFORM, sequence);
        for (int sample = 0; sample < 16; ++sample) {
            scalar.SetCurrentSample(sample); pair.SetCurrentSample(sample);
            for (int draw = 0; draw < 16; ++draw) {
                const auto p = pair.get_2d_sample();
                CheckRange(p);
                Check(scalar.random_float() == p.x, "scalar first component");
                Check(scalar.random_float() == p.y, "scalar cached component");
            }
        }
    }
    std::cout << "Sampler regression passed; first-sample correlation="
              << correlation << '\n';
}
