/*
    Created by Yinghao He on 2026-12-05
*/
#pragma once

#include "Camera.hpp"
#include "Integrator.hpp"
#include "Sampler.hpp"
#include "Scene.hpp"

// Everything needed to render a scene, independent of any window. The
// interactive Renderer and offline tools (e.g. the benchmark) both consume it.
struct RenderSetup {
    std::unique_ptr<Camera> camera;
    std::unique_ptr<Integrator> integrator;
    std::unique_ptr<Sampler> sampler;
    std::unique_ptr<Scene> scene;
};
