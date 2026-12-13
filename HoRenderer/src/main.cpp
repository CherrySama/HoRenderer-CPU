/*
	Created by Yinghao He on 2025-05-15
*/
#include <string>
#include <string_view>

#include "Core/Util.hpp"
#include "Core/RendererScene.hpp"
#include "Core/Renderer.hpp"

namespace {

RenderSetup BuildNamedScene(std::string_view name)
{
    if (name == "prism")   return RendererScene::SpectralPrism();
    if (name == "monkey")  return RendererScene::DispersiveMonkey();
    if (name == "water")   return RendererScene::WaterCornellBox();
    if (name == "cornell") return RendererScene::CornellBox();
    if (name == "bunny")   return RendererScene::HeterogeneousBunny();
    if (name == "hill")    return RendererScene::SpaichingenHill();
    if (name == "mclaren")      return RendererScene::McLaren();
    if (name == "mclaren-rain") return RendererScene::McLarenRain();
    if (name == "soap-bubbles") return RendererScene::SoapBubbles();
    if (name == "cardioid")     return RendererScene::CardioidRing();
    if (name == "diamond")      return RendererScene::DiamondFire();
    if (name == "rainbow")      return RendererScene::PhysicalRainbow();
    if (name == "godrays")      return RendererScene::TyndallGodrays();
    throw std::invalid_argument("Unknown scene '" + std::string(name) +
                                "' (expected: prism, monkey, water, cornell, bunny, hill, mclaren, mclaren-rain, soap-bubbles, cardioid, diamond, rainbow, godrays)");
}

} // namespace

int main(int argc, char** argv) {
    srand(static_cast<unsigned int>(time(nullptr)));

    try {
        RendererOptions options;
        options.scene_name = "water"; // Default interactive scene

        for (int i = 1; i < argc; ++i) {
            const std::string_view arg = argv[i];
            if (arg == "--retina") {
                options.max_auto_hidpi_pixels = 0; // Use full native Retina framebuffer resolution
            } else if (arg == "--no-save") {
                options.save_on_exit = false;
            } else if (arg == "--width" && i + 1 < argc) {
                options.override_width = std::max(64, std::stoi(argv[++i]));
            } else {
                options.scene_name = std::string(arg);
            }
        }

        Renderer renderer(BuildNamedScene(options.scene_name), options);
        renderer.Run();
    } catch (const std::exception& error) {
        std::cerr << "Renderer startup failed: " << error.what() << std::endl;
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
