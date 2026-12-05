/*
	Created by Yinghao He on 2025-05-15
*/
#include "Core/Util.hpp"
#include "Core/RendererScene.hpp"
#include "Core/Renderer.hpp"


int main() {
    srand(static_cast<unsigned int>(time(nullptr)));

    try {
        // Renderer renderer(RendererScene::HeterogeneousBunny());
        // Renderer renderer(RendererScene::CornellBox());
        // Renderer renderer(RendererScene::SpaichingenHill());
        Renderer renderer(RendererScene::McLaren());
        renderer.Run();
    } catch (const std::exception& error) {
        std::cerr << "Renderer startup failed: " << error.what() << std::endl;
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
