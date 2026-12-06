/*
	Created by Yinghao He on 2025-05-15
*/
#pragma once

#include "Util.hpp"
#include "RenderPass.hpp"
#include "RenderSetup.hpp"
#ifndef GLFW_INCLUDE_NONE
#define GLFW_INCLUDE_NONE
#endif
#include <GLFW/glfw3.h>

GLuint CreateTextureRGB32F(int w, int h);

class ProgressiveImage;

struct RendererOptions {
    std::string scene_name = "render";
    bool save_on_exit = true;
    int max_auto_hidpi_pixels = 960 * 960; // ~0.92 MP pixel budget across aspect ratios; <= 0 uses full Retina
    int override_width = 0;                // > 0 forces exact render width
};

class Renderer {
public:
    explicit Renderer(RenderSetup setup, RendererOptions options = {});
    ~Renderer();

    bool WindowInit();
    bool PipelineConfiguration();
    void Run();
    std::string SaveHighQualityImage(ProgressiveImage& image) const;

public:
    RenderPass displayPass;
    GLuint nowFrame = 0;
    float dt = 0.0f;
    float fps = 0.0f;
    unsigned int frameCounter = 0;
    std::unique_ptr<Camera> camera;
    std::unique_ptr<Integrator> integrator;
    std::unique_ptr<Sampler> sampler;
    std::unique_ptr<Scene> scene;

private:
    void CleanupOpenGLResources();

    GLFWwindow* window = nullptr;
    RendererOptions options;
    bool request_save_snapshot = false;
    bool request_toggle_denoise = false;
    int width;
    int height;
};
