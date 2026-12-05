/*
    Created by Yinghao He on 2025-06-22
*/
#pragma once

#include "Material.hpp"
#include "SurfaceLobes.hpp"
#include <mutex>

class LayeredDielectric;

// RGB working space: linear sRGB, as in the rest of this renderer.
// ImageTexture defaults to sRGB decoding; data maps must explicitly use Linear.
struct SurfaceColor {
    Vector3f value = Vector3f(1.0f);
    std::shared_ptr<Texture> texture;
    SurfaceColor& operator=(const Vector3f& color)
    {
        value = color;
        return *this;
    }
    Vector3f Evaluate(const Vector2f& uv) const
    {
        return value * (texture ? texture->GetColor(uv.x, uv.y) : Vector3f(1.0f));
    }
};

struct SurfaceScalar {
    // Multiplier * selected texture channel; a zero multiplier disables the map.
    // Unit controls clamp the evaluated result to [0,1]. Emission is unbounded.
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

// OpenPBR 1.1.1 RGB implementation with the limitations below.
// SurfaceScalar controls support linear RGB data maps;
// GGX roughness maps interpolate preintegrated albedos across roughness slices;
// optical scalar controls can use linear data maps. Coat coverage mixes two
// complete closures, including their continuous and discrete proposal measures.
// IOR is absolute and positive; exterior_ior supplies standalone/initial context.
// The scene integrator resolves the surrounding IOR on nested closed boundaries.
// Ordinary uncoated transmission has a local BSDF. Coat, thin film or dispersion
// selects sampling through the virtual coating (or mirrored thin sheet), without
// local interface NEE. Real interior segments are traced by the scene integrator,
// including objects/lights and volume NEE. Standalone BSDF calls retain the
// object-local path. Dispersion uses a retained three-line RGB channel.
// Thick boundaries require closed, consistently wound, properly nested geometry.
// SSS uses an object-local random walk with diffuse boundaries (see Subsurface.hpp)
// or the thin-sheet diffuse reflection/transmission model. Thin film uses CIE/D65
// RGB integration and Fresnel-dependent GGX energy tables. Textured optical
// controls use bounded per-point profile caches. Thick rough
// transmission uses a reciprocal separable multiple-scattering approximation.
// Turquin GGX compensation and directional-albedo layering are non-reciprocal
// approximations, not a full random walk through the physical layer stack.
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
    // The integrator replaces it with the actual surrounding medium when known.
    float exterior_ior = 1.0f;
    SurfaceScalar subsurface_weight{0.0f};
    SurfaceColor subsurface_color{Vector3f(0.8f)};
    // Scene-unit MFP; zero is the local diffuse limit. Positive radii require
    // a closed owning shape. Coefficients are sampled at the entry UV and held
    // constant during the internal walk; no explicit scene medium is required.
    SurfaceScalar subsurface_radius{1.0f};
    SurfaceColor subsurface_radius_scale{Vector3f(1.0f, 0.5f, 0.25f)};
    // Signed data map, multiplied by value, then clamped to [-1,1].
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
    SurfaceScalar fuzz_roughness{0.5f}; // LTC fit is evaluated in [0.01,1].
    SurfaceScalar emission_luminance{0.0f};
    SurfaceColor emission_color;
    // Linear tangent-space RGB normals, and RG tangent directions in [0,1].
    // Without a separate coat normal/tangent, the base frame is inherited.
    std::shared_ptr<Texture> geometry_normal, geometry_coat_normal;
    std::shared_ptr<Texture> geometry_tangent, geometry_coat_tangent;
    SurfaceScalar geometry_opacity{1.0f};
    // Symmetric sheet: no medium transition, depth/scatter are ignored, and
    // transmission_color is one-pass normal-incidence absorption on either side.
    bool geometry_thin_walled = false;
    float SpecularWeight(const Vector2f& uv) const;
    float SpecularIOR(const Vector2f& uv) const;
    float CoatIOR(const Vector2f& uv) const;
    Vector3f InteriorIOR(const Vector2f& uv = Vector2f(0)) const;
    bool HasVaryingFilm() const
    {
        return thin_film_weight.value > 0 && thin_film_thickness.value > 0 &&
               (thin_film_thickness.texture || thin_film_ior.texture ||
                (base_metalness.value > 0 && (base_color.texture || base_weight.texture || specular_color.texture)));
    }
    bool HasVaryingBaseOptics() const
    {
        return specular_weight.texture || specular_ior.texture || (coat_weight.value > 0 && coat_ior.texture) ||
               (specular_roughness_anisotropy.value > 0 && specular_roughness_anisotropy.texture) || HasVaryingFilm();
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
    BSDFSample Sample(const Ray&, const Hit_Payload&, Sampler&) const override;
    Vector3f Evaluate(const Ray&, const Hit_Payload&, const Vector3f&, float&) const override;
    bool SupportsTransmission() const override;
    bool OwnsInteriorMedium() const override;
    std::shared_ptr<Medium> InteriorMedium(const Vector2f& uv = Vector2f(0)) const override;
    Vector3f InteriorIOR(const Vector2f& uv = Vector2f(0)) const override;
    float ExteriorIOR() const override { return parameters.exterior_ior; }
    std::shared_ptr<Material> InMedium(float exterior_ior) const override;
    bool IsThinWalled() const override { return parameters.geometry_thin_walled; }
    float Opacity(const Vector2f& uv) const override;
    bool HasCutout() const override
    {
        return parameters.geometry_opacity.value < 1.0f || bool(parameters.geometry_opacity.texture);
    }
    MaterialAov Aov(const Hit_Payload& hit) const override;
    bool IsEmit() const override { return parameters.emission_luminance.value > 0.0f; }
    Vector3f Emit(const Ray&, const Hit_Payload&, float u, float v) const override;
    Vector3f Emit(const Vector2f& uv) const override;
    // Closed transmission supplies its interior to the integrator automatically.
    // Explicit shape medium bindings override this default. Register the returned
    // medium and use its ID on a camera starting inside; zero depth returns a
    // nonabsorbing medium carrying the optical IOR. SSS remains object-local.
    // Volume color, scatter, anisotropy and dispersion maps are sampled at the
    // entry UV and frozen into the homogeneous interior for that segment.
    // HG anisotropy endpoints are regularized to +/-0.999. Thin sheets return null.
    std::shared_ptr<Medium> CreateInteriorMedium(const Vector2f& uv = Vector2f(0)) const;

private:
    Vector3f EvaluateDelta(const Ray&, const Hit_Payload&, const Vector3f&, float&) const;
    // Unique per instance (never reused), keys the per-thread variant cache.
    const uint64_t variant_cache_id;
    std::array<std::shared_ptr<OpenPBR>, 2> coat_components;
    OpenPBRParameters parameters;
    SurfaceLobes::GGXRoughnessTable base;
    SurfaceLobes::GGXRoughnessTable coat;
    std::shared_ptr<LayeredDielectric> layered_transmission;
    std::shared_ptr<Medium> interior_medium;
    mutable std::mutex medium_variants_mutex;
    mutable std::map<float, std::shared_ptr<Material>> medium_variants;
};
