/*
    Created by Yinghao He on 2025-06-06
*/
#pragma once

#include "Util.hpp"
#include "DensityField.hpp"
#include "PhaseFunction.hpp"
#include "Spectrum.hpp"

struct MediumSample {
    bool scattered = false;
    float t = Infinity;
    float pdf = 1.0f;
    Vector3f position = Vector3f(0.0f);
    SampledSpectrum weight{1.0f};
};

class Medium {
public:
    virtual ~Medium() = default;
    virtual float RefractiveIndex(float wavelength_nm = 587.6f) const { return 1.0f; }
    virtual bool IsDispersive() const { return false; }

    virtual SampledSpectrum GetSigmaA(const Vector3f& p, const SampledWavelengths& lambda) const = 0;
    virtual SampledSpectrum GetSigmaS(const Vector3f& p, const SampledWavelengths& lambda) const = 0;
    virtual SampledSpectrum GetSigmaT(const Vector3f& p, const SampledWavelengths& lambda) const = 0;
    virtual const PhaseFunction* GetPhaseFunction() const = 0;

    // Noise-free RGB guide helpers for denoiser auxiliary buffers (not used in transport).
    virtual Vector3f GetAlbedoRGB(const Vector3f& p) const = 0;
    virtual Vector3f DeterministicTintRGB(float distance) const { return Vector3f(1.0f); }

    virtual bool IsHomogeneous() const = 0;
    // Fast path for homogeneous media: evaluates sigma_s and sigma_t in a single pass.
    virtual bool TryGetHomogeneousCoeffs(const SampledWavelengths& lambda,
                                         SampledSpectrum& out_sigma_s,
                                         SampledSpectrum& out_sigma_t) const
    {
        return false;
    }
    // Samples either a scattering event before max_t or passage through the segment.
    // weight already includes transmittance and the sampling-probability correction.
    virtual MediumSample Sample(const Ray& ray, float max_t, const SampledWavelengths& lambda, Sampler& sampler) const = 0;
    virtual MediumSample SampleCached(const Ray& ray,
                                      float max_t,
                                      const SampledWavelengths& lambda,
                                      Sampler& sampler,
                                      const SampledSpectrum& /*cached_sigma_s*/,
                                      const SampledSpectrum& /*cached_sigma_t*/) const
    {
        return Sample(ray, max_t, lambda, sampler);
    }
    // Unbiased segment transmittance estimator. Homogeneous media evaluate it exactly.
    virtual SampledSpectrum Transmittance(const Ray& ray, float max_t, const SampledWavelengths& lambda, Sampler& sampler) const = 0;
};

class HomogeneousMedium : public Medium {
public:
    HomogeneousMedium(const Vector3f& sigma_s_rgb,
                      const Vector3f& sigma_a_rgb,
                      std::shared_ptr<PhaseFunction> phase,
                      float ior_nd = 1.0f,
                      float dispersion_scale = 0.0f,
                      float abbe_number = 20.0f);

    // Pre-sampled 4-lane constructor for per-ray internal walks (e.g., BSSRDF).
    HomogeneousMedium(const SampledSpectrum& sigma_s_sampled,
                      const SampledSpectrum& sigma_a_sampled,
                      std::shared_ptr<PhaseFunction> phase);

    SampledSpectrum GetSigmaA(const Vector3f& p, const SampledWavelengths& lambda) const override;
    SampledSpectrum GetSigmaS(const Vector3f& p, const SampledWavelengths& lambda) const override;
    SampledSpectrum GetSigmaT(const Vector3f& p, const SampledWavelengths& lambda) const override;
    const PhaseFunction* GetPhaseFunction() const override;

    Vector3f GetAlbedoRGB(const Vector3f& p) const override;
    Vector3f DeterministicTintRGB(float distance) const override;

    bool IsHomogeneous() const override { return true; }
    bool TryGetHomogeneousCoeffs(const SampledWavelengths& lambda,
                                 SampledSpectrum& out_sigma_s,
                                 SampledSpectrum& out_sigma_t) const override;
    float RefractiveIndex(float wavelength_nm = 587.6f) const override;
    bool IsDispersive() const override { return dispersion_scale > 0.0f && ior_nd != 1.0f; }

    MediumSample Sample(const Ray& ray, float max_t, const SampledWavelengths& lambda, Sampler& sampler) const override;
    MediumSample SampleCached(const Ray& ray,
                              float max_t,
                              const SampledWavelengths& lambda,
                              Sampler& sampler,
                              const SampledSpectrum& cached_sigma_s,
                              const SampledSpectrum& cached_sigma_t) const override;
    SampledSpectrum Transmittance(const Ray& ray, float max_t, const SampledWavelengths& lambda, Sampler& sampler) const override;

private:
    RGBUnboundedSpectrum sigma_s_spec;
    RGBUnboundedSpectrum sigma_a_spec;
    Vector3f sigma_s_rgb{0.0f};
    Vector3f sigma_t_rgb{0.0f};
    SampledSpectrum fixed_sigma_s{0.0f};
    SampledSpectrum fixed_sigma_a{0.0f};
    bool use_fixed_sampled = false;
    std::shared_ptr<PhaseFunction> phase_function;
    float ior_nd = 1.0f;
    float dispersion_scale = 0.0f;
    float abbe_number = 20.0f;
};

class HeterogeneousMedium : public Medium {
public:
    HeterogeneousMedium(std::shared_ptr<DensityField> density_field,
                        const Vector3f& sigma_s_base,
                        const Vector3f& sigma_a_base,
                        std::shared_ptr<PhaseFunction> phase);

    SampledSpectrum GetSigmaA(const Vector3f& p, const SampledWavelengths& lambda) const override;
    SampledSpectrum GetSigmaS(const Vector3f& p, const SampledWavelengths& lambda) const override;
    SampledSpectrum GetSigmaT(const Vector3f& p, const SampledWavelengths& lambda) const override;
    const PhaseFunction* GetPhaseFunction() const override;

    Vector3f GetAlbedoRGB(const Vector3f& p) const override;

    bool IsHomogeneous() const override { return false; }
    MediumSample Sample(const Ray& ray, float max_t, const SampledWavelengths& lambda, Sampler& sampler) const override;
    SampledSpectrum Transmittance(const Ray& ray, float max_t, const SampledWavelengths& lambda, Sampler& sampler) const override;

private:
    float LookupDensity(const Vector3f& p) const;
    bool IntersectDensityBounds(const Ray& ray, float max_t, Vector2f& interval) const;
    void BuildMajorantGrid(float max_sigma_t);

private:
    std::shared_ptr<DensityField> density_field;
    RGBUnboundedSpectrum sigma_s_spec;
    RGBUnboundedSpectrum sigma_a_spec;
    Vector3f albedo_rgb{0.0f};
    std::shared_ptr<PhaseFunction> phase_function;
    float max_sigma_t_base = 0.0f;
    float majorant = 0.0f;

    // Coarse 3D grid of conservative per-cell extinction majorants for DDA tracking.
    Vector3i macro_res{0};
    Vector3d macro_min{0.0};
    Vector3d macro_cell_size{1.0};
    Vector3d macro_inv_cell_size{0.0};
    std::vector<float> macro_majorants;
};
