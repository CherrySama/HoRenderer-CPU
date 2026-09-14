/*
    Created by Yinghao He on 2025-05-24
*/
#pragma once

#include "Util.hpp"
#include "Renderer.hpp"

namespace RendererScene {
    std::shared_ptr<Renderer> CornellBox();

    std::shared_ptr<Renderer> HeterogeneousBunny();

    std::shared_ptr<Renderer> SpaichingenHill();
    std::shared_ptr<Renderer> McLaren();
}
