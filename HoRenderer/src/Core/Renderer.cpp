/*
    Created by Yinghao He on 2025-05-15
*/
#include "Renderer.hpp"
#include "ProgressiveImage.hpp"
#include "../Common/FileManager.hpp"
#include "../Common/ImageExport.hpp"

#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>

namespace {

std::string MakeTimestampString()
{
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm_buf{};
#if defined(_WIN32)
    localtime_s(&tm_buf, &tt);
#else
    localtime_r(&tt, &tm_buf);
#endif
    std::ostringstream oss;
    oss << std::put_time(&tm_buf, "%Y%m%d_%H%M%S");
    return oss.str();
}

} // namespace

Renderer::Renderer(RenderSetup setup, RendererOptions opts)
    : camera(std::move(setup.camera)), integrator(std::move(setup.integrator)),
      sampler(std::move(setup.sampler)), scene(std::move(setup.scene)),
      options(std::move(opts))
{
    if (!camera || !integrator || !sampler || !scene) {
        throw std::invalid_argument("Renderer dependencies must not be null");
    }

    width = camera->image_width;
    height = camera->image_height;
    if (!WindowInit()) {
        throw std::runtime_error("Failed to initialize the renderer window");
    }

    int framebuffer_width = 0;
    glfwGetFramebufferSize(window, &framebuffer_width, nullptr);
    int target_width = width;
    if (options.override_width > 0) {
        target_width = options.override_width;
    } else if (framebuffer_width > width) {
        if (options.max_auto_hidpi_pixels > 0) {
            const double aspect = static_cast<double>(width) / static_cast<double>(std::max(1, height));
            const int budget_width = static_cast<int>(std::round(std::sqrt(options.max_auto_hidpi_pixels * aspect)));
            target_width = std::clamp(framebuffer_width, width, std::max(width, budget_width));
        } else {
            target_width = framebuffer_width;
        }
    }
    if (target_width != width) {
        camera->SetResolution(target_width);
        width = camera->image_width;
        height = camera->image_height;
        integrator->Resize(width, height);
        std::cout << "Render resolution: " << width << "x" << height
                  << " (controls: [S] Save 16-bit PNG  [D] Toggle Denoise  [ESC] Quit & Save)" << std::endl;
    }

    if (!PipelineConfiguration()) {
        CleanupOpenGLResources();
        glfwDestroyWindow(window);
        window = nullptr;
        glfwTerminate();
        throw std::runtime_error("Failed to configure the rendering pipeline");
    }
}

Renderer::~Renderer()
{
    if (window != nullptr) {
        glfwMakeContextCurrent(window);
        CleanupOpenGLResources();
        glfwDestroyWindow(window);
        window = nullptr;
    }
    glfwTerminate();
}

bool Renderer::WindowInit()
{
    if (!glfwInit()) {
        std::cout << "Failed to initialize GLFW..." << std::endl;
        return false;
    }

#if defined(__APPLE__)
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 1);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#else
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
#endif
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_REFRESH_RATE, 60);
    glfwWindowHint(GLFW_RESIZABLE, GL_FALSE);

    window = glfwCreateWindow(width, height, "HoRenderer", nullptr, nullptr);
    if (window == nullptr) {
        std::cout << "Failed to create GLFW window" << std::endl;
        glfwTerminate();
        return false;
    }
    glfwMakeContextCurrent(window);

    if (!gladLoadGLLoader((GLADloadproc)glfwGetProcAddress)) {
        std::cout << "Failed to initialize GLAD" << std::endl;
        glfwDestroyWindow(window);
        window = nullptr;
        glfwTerminate();
        return false;
    }

    glfwSetWindowUserPointer(window, this);
    glfwSetKeyCallback(window, [](GLFWwindow* target, int key, int, int action, int) {
        if (action != GLFW_PRESS)
            return;
        auto* self = static_cast<Renderer*>(glfwGetWindowUserPointer(target));
        if (key == GLFW_KEY_ESCAPE) {
            glfwSetWindowShouldClose(target, GLFW_TRUE);
        } else if (self && key == GLFW_KEY_S) {
            self->request_save_snapshot = true;
        } else if (self && key == GLFW_KEY_D) {
            self->request_toggle_denoise = true;
        }
    });

    return true;
}

bool Renderer::PipelineConfiguration()
{
    const auto& fm = FileManager::Instance();
    glfwGetFramebufferSize(window, &displayPass.width, &displayPass.height);
    if (!displayPass.ShaderConfig(fm.getShaderPath("VertexShader.vert").c_str(),
                                  fm.getShaderPath("OutputShader.frag").c_str()) ||
        !displayPass.BindData()) {
        return false;
    }

    nowFrame = CreateTextureRGB32F(width, height);
    return nowFrame != 0;
}

std::string Renderer::SaveHighQualityImage(ProgressiveImage& image) const
{
    if (image.SampleCount() == 0)
        return {};

    // Always resolve an exact up-to-date OIDN pass on the accumulated floating-point radiance buffer.
    const float* denoised_hdr = image.ResolveDenoised();
    std::ostringstream name;
    name << (options.scene_name.empty() ? "render" : options.scene_name)
         << "_" << MakeTimestampString()
         << "_" << image.SampleCount() << "spp.png";
    const std::string out_path = FileManager::Instance().getOutputPath(name.str());
    if (!WritePNG16BitTonemapped(out_path, width, height, denoised_hdr)) {
        std::cerr << "\nFailed to write output image: " << out_path << std::endl;
        return {};
    }
    std::cout << "\nSaved high-quality 16-bit PNG (" << width << "x" << height << ", "
              << image.SampleCount() << " spp, OIDN denoised): " << out_path << std::endl;
    return out_path;
}

void Renderer::Run()
{
    ProgressiveImage image(width, height, integrator->GetNumThreads());
    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();
        if (request_toggle_denoise) {
            request_toggle_denoise = false;
            image.SetDenoiseEnabled(!image.DenoiseEnabled());
            if (image.SampleCount() > 0) {
                glBindTexture(GL_TEXTURE_2D, nowFrame);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGB, GL_FLOAT, image.DisplayPixels());
            }
        }
        if (request_save_snapshot) {
            request_save_snapshot = false;
            SaveHighQualityImage(image);
        }
        if (glfwWindowShouldClose(window)) {
            break;
        }

        auto frame_start = std::chrono::steady_clock::now();

        integrator->RenderImage(*camera, *scene, *sampler, frameCounter);

        image.AddSample(integrator->GetFloatPixels(), integrator->GetAlbedoPixels(), integrator->GetNormalPixels());
        frameCounter = image.SampleCount();
        if (image.DisplayUpdated()) {
            glBindTexture(GL_TEXTURE_2D, nowFrame);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGB, GL_FLOAT, image.DisplayPixels());
        }
        glfwGetFramebufferSize(window, &displayPass.width, &displayPass.height);
        displayPass.Draw(nowFrame);

        glfwSwapBuffers(window);

        auto frame_end = std::chrono::steady_clock::now();
        dt = std::chrono::duration<float>(frame_end - frame_start).count();
        fps = dt > 0.0f ? 1.0f / dt : 0.0f;

        std::ostringstream title;
        title << "HoRenderer - " << options.scene_name << " (" << width << "x" << height << ") | "
              << frameCounter << " spp | " << std::fixed << std::setprecision(2) << fps << " spp/s | "
              << "Denoise: " << (image.DenoiseEnabled() && frameCounter >= 16 ? "ON" : "LIVE")
              << " | [S] Save  [D] Denoise  [ESC] Quit & Save";
        glfwSetWindowTitle(window, title.str().c_str());

        std::cout << '\r' << std::fixed << std::setprecision(2)
                  << "Samples: " << frameCounter << " spp    Last sample: " << 1000.0f * dt
                  << " ms    Rate: " << fps << " spp/s    " << std::flush;
    }
    std::cout << std::endl;

    if (options.save_on_exit && image.SampleCount() > 0) {
        SaveHighQualityImage(image);
    }
}

void Renderer::CleanupOpenGLResources()
{
    if (nowFrame != 0) {
        glDeleteTextures(1, &nowFrame);
        nowFrame = 0;
    }
    displayPass.Clean();
}

GLuint CreateTextureRGB32F(int w, int h)
{
    GLuint renderTexture = 0;
    glGenTextures(1, &renderTexture);
    glBindTexture(GL_TEXTURE_2D, renderTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB32F, w, h, 0, GL_RGB, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    return renderTexture;
}
