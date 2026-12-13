/*
    Created by Yinghao He on 2025-05-24
*/
#pragma once

#include "Util.hpp"
#include "RenderSetup.hpp"

namespace RendererScene {
    RenderSetup CornellBox();
    RenderSetup HeterogeneousBunny();
    RenderSetup SpaichingenHill();
    RenderSetup McLaren();
    RenderSetup McLarenRain();

    // Spectral dispersion & caustic showcase scenes
    RenderSetup SpectralPrism();
    RenderSetup DispersiveMonkey();
    RenderSetup WaterCornellBox();
    RenderSetup SoapBubbles();
    RenderSetup CardioidRing();
    RenderSetup DiamondFire();
    RenderSetup PhysicalRainbow();
    RenderSetup TyndallGodrays();
}
