/*
    Created by Yinghao He on 2026-12-05

    Headless benchmark and image-regression check.

    Renders each scene through the production Integrator::RenderImage path at
    its native resolution with a fixed sample count, reports timing, and writes
    the mean radiance as PFM. With --baseline, compares against a previous run.
    Sampling is counter-based (deterministic), so an optimization that keeps the
    sample stream unchanged should reproduce the baseline up to float rounding.

    Usage: HoBench [--spp N] [--threads T] [--repeat N] [--out DIR] [--baseline DIR] [scene...]
    Scenes: cornell mclaren hill bunny prism monkey water (default: cornell mclaren hill bunny)
*/
#include "Core/RendererScene.hpp"
#include "Core/ProgressiveImage.hpp"
#include "Common/ImageExport.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct SceneEntry {
    std::function<RenderSetup()> make;
    int default_spp;
};

const std::map<std::string, SceneEntry>& Scenes()
{
    static const std::map<std::string, SceneEntry> scenes = {
        {"cornell", {RendererScene::CornellBox, 32}},
        {"mclaren", {RendererScene::McLaren, 32}},
        {"mclaren-rain", {RendererScene::McLarenRain, 32}},
        {"hill", {RendererScene::SpaichingenHill, 32}},
        {"bunny", {RendererScene::HeterogeneousBunny, 8}},
        {"prism", {RendererScene::SpectralPrism, 32}},
        {"monkey", {RendererScene::DispersiveMonkey, 32}},
        {"water", {RendererScene::WaterCornellBox, 32}},
        {"soap-bubbles", {RendererScene::SoapBubbles, 32}},
        {"cardioid", {RendererScene::CardioidRing, 32}},
        {"diamond", {RendererScene::DiamondFire, 32}},
        {"rainbow", {RendererScene::PhysicalRainbow, 32}},
        {"godrays", {RendererScene::TyndallGodrays, 32}},
    };
    return scenes;
}

struct Image {
    int width = 0, height = 0;
    std::vector<float> rgb; // top row first
};

void WritePfm(const std::string& path, const Image& image)
{
    std::ofstream f(path, std::ios::binary);
    f << "PF\n" << image.width << ' ' << image.height << "\n-1.0\n";
    for (int y = image.height - 1; y >= 0; --y)
        f.write(reinterpret_cast<const char*>(&image.rgb[size_t(y) * image.width * 3]), sizeof(float) * 3 * image.width);
}

bool ReadPfm(const std::string& path, Image& image)
{
    std::ifstream f(path, std::ios::binary);
    std::string magic;
    float scale = 0;
    if (!(f >> magic >> image.width >> image.height >> scale) || magic != "PF" || scale >= 0)
        return false;
    f.get();
    image.rgb.resize(size_t(image.width) * image.height * 3);
    for (int y = image.height - 1; y >= 0; --y)
        f.read(reinterpret_cast<char*>(&image.rgb[size_t(y) * image.width * 3]), sizeof(float) * 3 * image.width);
    return bool(f);
}

// Same display transform as OutputShader.frag, in 8-bit units.
float Display(float c)
{
    c = std::max(c, 0.0f);
    float v = std::clamp((c * (2.51f * c + 0.03f)) / (c * (2.43f * c + 0.59f) + 0.14f), 0.0f, 1.0f);
    v = v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
    return 255.0f * v;
}

struct Comparison {
    float max_abs = 0;       // linear radiance
    float display_rmse = 0;  // 8-bit display values
    float mean_rel[3] = {};  // relative difference of the channel means
};

Comparison Compare(const Image& a, const Image& b)
{
    Comparison c;
    double se = 0, sum_a[3] = {}, sum_b[3] = {};
    for (size_t i = 0; i < a.rgb.size(); ++i) {
        c.max_abs = std::max(c.max_abs, std::abs(a.rgb[i] - b.rgb[i]));
        const double d = Display(a.rgb[i]) - Display(b.rgb[i]);
        se += d * d;
        sum_a[i % 3] += a.rgb[i];
        sum_b[i % 3] += b.rgb[i];
    }
    c.display_rmse = float(std::sqrt(se / a.rgb.size()));
    for (int k = 0; k < 3; ++k)
        c.mean_rel[k] = sum_b[k] > 0 ? float(sum_a[k] / sum_b[k] - 1.0) : 0.0f;
    return c;
}

} // namespace

int main(int argc, char** argv)
{
    int spp_override = 0, threads = 0, repeat = 1;
    bool save_oidn = false, save_png = false;
    std::string out_dir = "build/bench", baseline_dir;
    std::vector<std::string> names;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) throw std::invalid_argument("missing value for " + arg);
            return argv[++i];
        };
        if (arg == "--spp") spp_override = std::stoi(next());
        else if (arg == "--threads") threads = std::stoi(next());
        else if (arg == "--repeat") repeat = std::max(1, std::stoi(next()));
        else if (arg == "--out") out_dir = next();
        else if (arg == "--baseline") baseline_dir = next();
        else if (arg == "--oidn") save_oidn = true;
        else if (arg == "--png") save_png = true;
        else if (Scenes().count(arg)) names.push_back(arg);
        else {
            std::cerr << "unknown argument: " << arg << '\n';
            return 2;
        }
    }
    if (names.empty())
        names = {"bunny", "cornell", "hill", "mclaren"};
    std::filesystem::create_directories(out_dir);

    bool regression = false;
    std::vector<std::string> report;
    for (const auto& name : names) {
        const auto& entry = Scenes().at(name);
        const auto setup_start = std::chrono::steady_clock::now();
        RenderSetup setup = entry.make();
        const double setup_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - setup_start).count();
        if (threads > 0) setup.integrator->SetNumThreads(threads);
        const int spp = spp_override > 0 ? spp_override : entry.default_spp;
        const int w = setup.camera->image_width, h = setup.camera->image_height;

        // Warm-up (caches, lazily built tables); deterministic, so re-rendered below.
        setup.integrator->RenderImage(*setup.camera, *setup.scene, *setup.sampler, 0);

        std::vector<double> sum(size_t(w) * h * 3, 0.0);
        std::unique_ptr<ProgressiveImage> denoiser =
            save_oidn ? std::make_unique<ProgressiveImage>(w, h, setup.integrator->GetNumThreads()) : nullptr;
        std::vector<double> run_seconds;
        run_seconds.reserve(repeat);
        for (int r = 0; r < repeat; ++r) {
            const bool record_image = (r == 0);
            const auto start = std::chrono::steady_clock::now();
            for (int s = 0; s < spp; ++s) {
                setup.integrator->RenderImage(*setup.camera, *setup.scene, *setup.sampler, s);
                if (record_image) {
                    const float* rgb = setup.integrator->GetFloatPixels();
                    for (size_t k = 0; k < sum.size(); ++k) sum[k] += rgb[k];
                    if (denoiser)
                        denoiser->AddSample(rgb, setup.integrator->GetAlbedoPixels(), setup.integrator->GetNormalPixels());
                }
            }
            run_seconds.push_back(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
        }
        std::sort(run_seconds.begin(), run_seconds.end());
        const double seconds = run_seconds[run_seconds.size() / 2];

        Image image{w, h, std::vector<float>(sum.size())};
        for (size_t i = 0; i < sum.size(); ++i) image.rgb[i] = float(sum[i] / spp);
        WritePfm(out_dir + "/" + name + ".pfm", image);
        if (save_png)
            WritePNG16BitTonemapped(out_dir + "/" + name + ".png", w, h, image.rgb.data());
        if (denoiser) {
            const float* den = denoiser->ResolveDenoised();
            Image oidn_img{w, h, std::vector<float>(den, den + sum.size())};
            WritePfm(out_dir + "/" + name + "-oidn.pfm", oidn_img);
            if (save_png)
                WritePNG16BitTonemapped(out_dir + "/" + name + "-oidn.png", w, h, oidn_img.rgb.data());
        }

        std::ostringstream line;
        line << std::left << std::setw(8) << name << std::right << std::setw(5) << w << 'x' << std::left << std::setw(5) << h
             << std::right << std::setw(5) << spp << " spp" << std::fixed << std::setprecision(2) << std::setw(9) << seconds
             << " s" << std::setw(9) << 1000.0 * seconds / spp << " ms/spp" << std::setw(8)
             << double(w) * h * spp / seconds * 1e-6 << " Mpath/s" << "  setup " << std::setprecision(1) << setup_seconds << " s";
        if (!baseline_dir.empty()) {
            Image base;
            if (!ReadPfm(baseline_dir + "/" + name + ".pfm", base) || base.width != w || base.height != h) {
                line << "  baseline: missing/mismatched";
                regression = true;
            } else {
                const Comparison c = Compare(image, base);
                line << std::setprecision(4) << "  vs baseline: display RMSE " << c.display_rmse << ", max |d| "
                     << std::scientific << std::setprecision(2) << c.max_abs << std::fixed << std::setprecision(3)
                     << ", mean " << 100 * c.mean_rel[0] << '/' << 100 * c.mean_rel[1] << '/' << 100 * c.mean_rel[2] << " %";
            }
        }
        std::cout << line.str() << std::endl;
        report.push_back(line.str());
    }
    std::cout << "\n=== summary (out: " << out_dir << ") ===\n";
    for (const auto& line : report) std::cout << line << '\n';
    return regression ? 1 : 0;
}
