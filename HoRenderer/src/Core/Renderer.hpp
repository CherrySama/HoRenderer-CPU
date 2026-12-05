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

class Renderer {
public:
    explicit Renderer(RenderSetup setup);
    ~Renderer();

    bool WindowInit();
    bool PipelineConfiguration();
    void Run();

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
    int width;
    int height;
};
