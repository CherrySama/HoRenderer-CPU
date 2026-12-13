/*
    Created by Yinghao He on 2025-06-22
*/
#pragma once

#include "Material.hpp"
#include "SurfaceLobes.hpp"
#include <atomic>
#include <mutex>

class LayeredDielectric;

// Authoring space: linear sRGB, uplifted to smooth spectra during evaluation.
// ImageTexture defaults to sRGB decoding; data maps must explicitly use Linear.
struct SurfaceColor {
    Vector3f value = Vector3f(1.0f);
    std::shared_ptr<Texture> texture;
    RGBAlbedoSpectrum cached_albedo{};
    RGBIlluminantSpectrum cached_illuminant{};
    bool precomputed = false;

    SurfaceColor() = default;
    SurfaceColor(const Vector3f& v, std::shared_ptr<Texture> tex = nullptr)
        : value(v), texture(std::move(tex)) {}

    SurfaceColor& operator=(const Vector3f& color)
    {
        value = color;
        precomputed = false;
        return *this;
    }

    void Precompute(bool as_illuminant = false)
    {
        if (!texture) {
            if (as_illuminant)
                cached_illuminant = RGBIlluminantSpectrum(glm::max(value, Vector3f(0.0f)));
            else
                cached_albedo = RGBAlbedoSpectrum(glm::clamp(value, Vector3f(0.0f), Vector3f(1.0f)));
            precomputed = true;
        } else {
            precomputed = false;
        }
    }

    Vector3f Evaluate(const Vector2f& uv) const
    {
        return value * (texture ? texture->GetColor(uv.x, uv.y) : Vector3f(1.0f));
    }

    SampledSpectrum EvaluateAlbedo(const Vector2f& uv, const SampledWavelengths& lambda) const
    {
        if (!texture && precomputed)
            return Clamp(cached_albedo.Sample(lambda), 0.0f, 1.0f);
        return Clamp(RGBAlbedoSpectrum(glm::clamp(Evaluate(uv), Vector3f(0.0f), Vector3f(1.0f))).Sample(lambda), 0.0f, 1.0f);
    }

    SampledSpectrum EvaluateIlluminant(const Vector2f& uv, const SampledWavelengths& lambda) const
    {
        if (!texture && precomputed)
            return ClampZero(cached_illuminant.Sample(lambda));
        return ClampZero(RGBIlluminantSpectrum(glm::max(Evaluate(uv), Vector3f(0.0f))).Sample(lambda));
    }
};

struct SurfaceScalar {
    float value = 1.0f;
    std::shared_ptr<Texture> texture;
    int channel = 0; // Packed data maps can select R, G or B.
    SurfaceScalar() = default;
    SurfaceScalar(float value) : value(value) {}
    float Evaluate(const Vector2f& uv) const
    {
        if (value == 0.0f)
            return 0.0f;
        return value * (texture ? texture->GetColor(uv.x, uv.y)[channel] : 1.0f);
    }
};

// OpenPBR 1.1.1 spectral implementation (pbrt-v4 Hero Wavelength transport).
struct OpenPBRParameters {
    SurfaceScalar base_weight{1.0f};
    SurfaceColor base_color{Vector3f(0.8f)};
    SurfaceScalar base_metalness{0.0f};
    SurfaceScalar base_diffuse_roughness{0.0f};
    SurfaceScalar specular_weight{1.0f};
    SurfaceColor specular_color; // Dielectric reflection tint / metallic F82 tint.
    SurfaceScalar specular_roughness{0.3f};
    SurfaceScalar specular_roughness_anisotropy{0.0f};
    SurfaceScalar specular_ior{1.5f};
    // Initial embedding-medium context, not an OpenPBR artist control.
    float exterior_ior = 1.0f;
    SurfaceScalar subsurface_weight{0.0f};
    SurfaceColor subsurface_color{Vector3f(0.8f)};
    SurfaceScalar subsurface_radius{1.0f};
    SurfaceColor subsurface_radius_scale{Vector3f(1.0f, 0.5f, 0.25f)};
    SurfaceScalar subsurface_scatter_anisotropy{0.0f};
    SurfaceScalar transmission_weight{0.0f};
    SurfaceColor transmission_color;
    float transmission_depth = 0.0f; // Scene units; zero selects surface tint.
    SurfaceColor transmission_scatter{Vector3f(0.0f)};
    SurfaceScalar transmission_scatter_anisotropy{0.0f};
    SurfaceScalar transmission_dispersion_scale{0.0f};
    SurfaceScalar transmission_dispersion_abbe_number{20.0f};
    SurfaceScalar thin_film_weight{0.0f};
    SurfaceScalar thin_film_thickness{0.5f}; // Micrometers; very thick films use the incoherent limit.
    SurfaceScalar thin_film_ior{1.4f};
    SurfaceScalar coat_weight{0.0f};
    SurfaceColor coat_color;
    SurfaceScalar coat_roughness{0.0f};
    SurfaceScalar coat_roughness_anisotropy{0.0f};
    SurfaceScalar coat_ior{1.6f};
    SurfaceScalar coat_darkening{1.0f};
    SurfaceScalar fuzz_weight{0.0f};
    SurfaceColor fuzz_color;
    SurfaceScalar fuzz_roughness{0.5f};
    SurfaceScalar emission_luminance{0.0f};
    SurfaceColor emission_color;
    std::shared_ptr<Texture> geometry_normal, geometry_coat_normal;
    std::shared_ptr<Texture> geometry_tangent, geometry_coat_tangent;
    SurfaceScalar geometry_opacity{1.0f};
    bool geometry_thin_walled = false;

    float SpecularWeight(const Vector2f& uv) const;
    float SpecularIOR(const Vector2f& uv) const;
    float CoatIOR(const Vector2f& uv) const;
    float InteriorIOR(const Vector2f& uv = Vector2f(0), float wavelength_nm = 587.6f, float exterior_ior_override = 0.0f) const;

    bool HasVaryingBaseOptics() const
    {
        return specular_weight.texture || specular_ior.texture || (coat_weight.value > 0 && coat_ior.texture) ||
               (specular_roughness_anisotropy.value > 0 && specular_roughness_anisotropy.texture);
    }
    bool HasVaryingCoatOptics() const
    {
        return coat_weight.value > 0 &&
               (coat_ior.texture || (coat_roughness_anisotropy.value > 0 && coat_roughness_anisotropy.texture));
    }
    bool HasVaryingInterior() const
    {
        return specular_weight.texture || specular_ior.texture || transmission_color.texture ||
               transmission_scatter.texture || transmission_scatter_anisotropy.texture ||
               transmission_dispersion_scale.texture || transmission_dispersion_abbe_number.texture;
    }
};

class OpenPBR : public Material {
public:
    explicit OpenPBR(const OpenPBRParameters& parameters);
    VertexBSDF GetBSDF(const Ray& r_in, const Hit_Payload& rec, TransportContext& ctx) const override;
    BSDFSample Sample(const Ray&, const Hit_Payload&, Sampler&) const override;
    SampledSpectrum Evaluate(const Ray&, const Hit_Payload&, const Vector3f&, float&) const override;
    bool SupportsTransmission() const override;
    bool IsDispersive(const Vector2f& uv = Vector2f(0)) const override;
    bool IsPureSpecular(const Vector2f& uv = Vector2f(0)) const override;
    bool OwnsInteriorMedium() const override;
    std::shared_ptr<Medium> InteriorMedium(const Vector2f& uv = Vector2f(0)) const override;
    const Medium* ConstInteriorMedium() const override
    {
        return parameters.HasVaryingInterior() ? nullptr : interior_medium.get();
    }
    float InteriorIOR(const Vector2f& uv = Vector2f(0), float wavelength_nm = 587.6f) const override;
    float ExteriorIOR() const override { return parameters.exterior_ior; }
    bool IsThinWalled() const override { return parameters.geometry_thin_walled; }
    float Opacity(const Vector2f& uv) const override;
    bool HasCutout() const override
    {
        return parameters.geometry_opacity.value < 1.0f || bool(parameters.geometry_opacity.texture);
    }
    MaterialAov Aov(const Hit_Payload& hit) const override;
    bool IsEmit() const override { return parameters.emission_luminance.value > 0.0f; }
    SampledSpectrum Emit(const Ray&, const Hit_Payload&, float u, float v) const override;
    SampledSpectrum Emit(const Vector2f& uv, const SampledWavelengths& lambda) const override;
    Vector3f EmitRGB(const Vector2f& uv) const override;
    std::shared_ptr<Medium> CreateInteriorMedium(const Vector2f& uv = Vector2f(0)) const;

private:
    SampledSpectrum EvaluateDelta(const Ray&, const Hit_Payload&, const Vector3f&, float&) const;
    const SurfaceLobes::GGXReflection* CachedExteriorBase(float exterior_ior) const;
    const SurfaceLobes::GGXReflection* CachedExteriorCoat(float exterior_ior) const;
    std::array<std::shared_ptr<OpenPBR>, 2> coat_components;
    OpenPBRParameters parameters;
    SurfaceLobes::GGXRoughnessTable base;
    SurfaceLobes::GGXRoughnessTable coat;
    // Lock-free single-slot preintegrated GGX cache for immersion in a constant exterior medium (e.g. water IOR 1.333).
    mutable std::mutex ext_lobe_mutex;
    mutable std::atomic<const SurfaceLobes::GGXReflection*> cached_ext_base{nullptr};
    mutable float cached_ext_base_ior = 0.0f;
    mutable std::unique_ptr<SurfaceLobes::GGXReflection> owned_ext_base;
    mutable std::atomic<const SurfaceLobes::GGXReflection*> cached_ext_coat{nullptr};
    mutable float cached_ext_coat_ior = 0.0f;
    mutable std::unique_ptr<SurfaceLobes::GGXReflection> owned_ext_coat;
    std::shared_ptr<LayeredDielectric> layered_transmission;
    std::shared_ptr<Medium> interior_medium;
};
