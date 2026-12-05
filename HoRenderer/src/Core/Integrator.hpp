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
    // Pass AllThreads to use every logical core (performance and efficiency cores).
    static constexpr int AllThreads = 0;

    Integrator(int width, int height, int threads = AllThreads, int bounce = 10) :
        max_bounce(bounce) {
        SetNumThreads(threads);
        Resize(width, height);
    }
    ~Integrator();

    void RenderImage(Camera &cam, Scene &world, Sampler &sampler, int sample_index);
    void write_radiance(int u, int v, const Vector3f &radiance);
    void write_aov(int u, int v, const PixelAov &aov);
    // aov is optional and does not change the radiance estimate or sample sequence.
    Vector3f VolumeIntegrator(const Ray &r, int max_depth, const Scene &world, Sampler &sampler, int initial_medium_id,
                              PixelAov *aov = nullptr);
    Vector3f EstimateDirectLighting(const Ray &r_in, const Hit_Payload &rec, const Scene &world, Sampler &sampler, int current_medium_id,
                                   const Medium* current_medium = nullptr, const Medium* transmitted_medium = nullptr);
    float PowerHeuristic(float pdf1, float pdf2, int beta = 2);
    Vector3f CalculateShadowTransmittance(const Ray &shadow_ray, const Scene &world, Sampler& sampler, int initial_medium_id, const Hittable* target_light_shape,
                                        const Medium* initial_medium = nullptr);

    void SetNumThreads(int threads);
    int GetNumThreads() const;
    // Reallocate the per-pixel buffers for a new image size.
    void Resize(int new_width, int new_height);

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
