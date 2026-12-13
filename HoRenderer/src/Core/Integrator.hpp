/*
    Created by Yinghao He on 2025-05-16
*/
#pragma once

#include "Util.hpp"
#include "Ray.hpp"
#include "Scene.hpp"
#include "Camera.hpp"
#include "Spectrum.hpp"
#include "PhotonMapper.hpp"

class VertexBSDF;

// Denoiser guide features of one camera path: first non-specular hit,
// following smooth mirrors/dielectrics (OIDN recommendation).
struct PixelAov {
    Vector3f albedo = Vector3f(0.0f);
    Vector3f normal = Vector3f(0.0f);
};

class Integrator {
public:
    static constexpr int AllThreads = 0;

    Integrator(int width, int height, int threads = AllThreads, int bounce = 10)
        : max_bounce(bounce)
    {
        SetNumThreads(threads);
        Resize(width, height);
    }
    ~Integrator() = default;

    void SetCausticConfig(const CausticConfig& config) { caustic_config = config; }
    const CausticConfig& GetCausticConfig() const { return caustic_config; }

    void RenderImage(Camera& cam, Scene& world, Sampler& sampler, int sample_index);
    void write_radiance(int u, int v, const Vector3f& radiance);
    void write_aov(int u, int v, const PixelAov& aov);

    SampledSpectrum VolumeIntegrator(const Ray& r,
                                     SampledWavelengths& lambda,
                                     int max_depth,
                                     const Scene& world,
                                     Sampler& sampler,
                                     int initial_medium_id,
                                     PixelAov* aov = nullptr,
                                     Vector3f* caustic_rgb_out = nullptr);

    SampledSpectrum EstimateDirectLighting(const Ray& r_in,
                                           const Hit_Payload& rec,
                                           const SampledWavelengths& lambda,
                                           const Scene& world,
                                           Sampler& sampler,
                                           int current_medium_id,
                                           const Medium* current_medium = nullptr,
                                           const Medium* transmitted_medium = nullptr,
                                           const VertexBSDF* vertex_bsdf = nullptr);

    SampledSpectrum EstimateVolumeDirectLighting(const Ray& current_ray,
                                                 const Vector3f& scatter_pos,
                                                 const SampledWavelengths& lambda,
                                                 const Scene& world,
                                                 Sampler& sampler,
                                                 int current_medium_id,
                                                 const Medium& medium);

    float PowerHeuristic(float pdf1, float pdf2, int beta = 2);

    SampledSpectrum CalculateShadowTransmittance(const Ray& shadow_ray,
                                                 float max_shadow_distance,
                                                 const SampledWavelengths& lambda,
                                                 const Scene& world,
                                                 Sampler& sampler,
                                                 int initial_medium_id,
                                                 const Hittable* target_light_shape,
                                                 const Medium* initial_medium = nullptr);

    void SetNumThreads(int threads);
    int GetNumThreads() const;
    void Resize(int new_width, int new_height);

    const float* GetFloatPixels() const;
    const float* GetAlbedoPixels() const { return albedo_pixels.get(); }
    const float* GetNormalPixels() const { return normal_pixels.get(); }

private:
    int width, height;
    std::unique_ptr<float[]> float_pixels;
    std::unique_ptr<float[]> albedo_pixels;
    std::unique_ptr<float[]> normal_pixels;
    int num_threads;
    int max_bounce;
    CausticConfig caustic_config{};
    PhotonMapper photon_mapper;
};
