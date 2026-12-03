/*
    Created by Yinghao He on 2025-05-16
*/
#pragma once

#include "Util.hpp"
#include "Ray.hpp"
#include "Scene.hpp"
#include "Camera.hpp"


// Denoiser guide features of one camera path: first non-specular hit,
// following smooth mirrors/dielectrics (OIDN recommendation).
struct PixelAov {
    Vector3f albedo = Vector3f(0.0f);
    Vector3f normal = Vector3f(0.0f);
};

class Integrator{
public:
    Integrator(int width, int height, int threads = 16, int bounce = 10) :
        width(width), height(height),
        float_pixels(std::make_unique<float[]>(width * height * 4)),
        albedo_pixels(std::make_unique<float[]>(width * height * 3)),
        normal_pixels(std::make_unique<float[]>(width * height * 3)),
        num_threads(threads), max_bounce(bounce) {
        std::fill(float_pixels.get(), float_pixels.get() + width * height * 4, 0.0f);
        std::fill(albedo_pixels.get(), albedo_pixels.get() + width * height * 3, 0.0f);
        std::fill(normal_pixels.get(), normal_pixels.get() + width * height * 3, 0.0f);
    }
    ~Integrator();

    void RenderImage(Camera &cam, Scene &world, Sampler &sampler, int sample_index);
    void write_radiance(int u, int v, const Vector3f &radiance);
    void write_aov(int u, int v, const PixelAov &aov);
    // aov is optional and does not change the radiance estimate or sample sequence.
    Vector3f VolumeIntegrator(const Ray &r, int max_depth, const Scene &world, Sampler &sampler, int initial_medium_id,
                              PixelAov *aov = nullptr);
    Vector3f EstimateDirectLighting(const Ray &r_in, const Hit_Payload &rec, const Scene &world, Sampler &sampler, int current_medium_id,
                                   std::shared_ptr<Medium> current_medium = nullptr, std::shared_ptr<Medium> transmitted_medium = nullptr);
    float PowerHeuristic(float pdf1, float pdf2, int beta = 2);
    Vector3f CalculateShadowTransmittance(const Ray &shadow_ray, const Scene &world, Sampler& sampler, int initial_medium_id, const Hittable* target_light_shape,
                                        std::shared_ptr<Medium> initial_medium = nullptr);

    void SetNumThreads(int threads);
    int GetNumThreads() const;

    const float* GetFloatPixels() const;
    const float* GetAlbedoPixels() const { return albedo_pixels.get(); }
    const float* GetNormalPixels() const { return normal_pixels.get(); }
    void Clean();

private:
    int width, height;
    std::unique_ptr<float[]> float_pixels;
    std::unique_ptr<float[]> albedo_pixels;
    std::unique_ptr<float[]> normal_pixels;
    int num_threads;
    int max_bounce;
};
