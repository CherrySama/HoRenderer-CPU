/*
	Created by Yinghao He on 2025-05-21
*/
#pragma once

#include "Util.hpp"
#include "Ray.hpp"
#include "Texture.hpp"

// The caller chooses the normal orientation: face-forward for local shading,
// outward for transport across a layered boundary.
struct ShadingFrame {
    Vector3f x, y, z;
    ShadingFrame(const Hit_Payload& hit, const Vector3f& normal, const Texture* tangent_map = nullptr);
    Vector3f Local(const Vector3f& direction) const
    {
        return Vector3f(glm::dot(direction, x), glm::dot(direction, y), glm::dot(direction, z));
    }
    Vector3f World(const Vector3f& direction) const
    {
        return direction.x * x + direction.y * y + direction.z * z;
    }
};

enum class BSDFEvent { Surface, Null, Nonlocal };

// Denoiser guide features (not used for light transport).
// albedo: approximate hemispherical reflectance color in [0,1].
// specular: the surface is (nearly) a perfect mirror/dielectric, so the guide
// should follow the specular path to the next non-specular hit; tint is the
// color applied to features seen through that bounce.
struct MaterialAov {
    Vector3f albedo = Vector3f(1.0f);
    Vector3f tint = Vector3f(1.0f);
    bool specular = false;
};

struct BSDFSample {
    Vector3f direction = Vector3f(0.0f);
    // Throughput multiplier is value * abs(dot(surface_normal, direction)) / pdf,
    // including discrete Surface events. Null and Nonlocal events instead use
    // value/pdf directly. Evaluate() returns continuous density only.
    Vector3f value = Vector3f(0.0f);
    // Solid-angle density for continuous Surface events, discrete probability
    // for delta/Null events, or continuation probability for Nonlocal events.
    float pdf = 0.0f;
    bool delta = false;
    // Null: a cutout crossing that preserves the preceding scattering vertex.
    // Nonlocal: a BSSRDF exit or virtual-layer continuation, with no competing
    // local Evaluate/NEE technique. Its exit is specified by the fields below.
    BSDFEvent event = BSDFEvent::Surface;
    Vector3f position = Vector3f(0.0f);
    Vector3f geometric_normal = Vector3f(0.0f);
    bool medium_transition = false;
    int transport_channel = -1;
};

class Material {
public:
    Material() = default;
    virtual ~Material() = default;

    virtual BSDFSample Sample(const Ray& r_in, const Hit_Payload& rec, Sampler& sampler) const = 0;
    virtual Vector3f Evaluate(const Ray& r_in, const Hit_Payload& rec, const Vector3f& scatter_direction, float& pdf) const = 0;
    virtual Vector3f Emit(const Ray& r_in, const Hit_Payload& rec, float u, float v) const;
    virtual Vector3f Emit(const Vector2f& uv) const { return Vector3f(0); }
    virtual bool IsEmit() const { return false; }
    virtual bool SupportsTransmission() const { return false; }
    virtual bool IsThinWalled() const { return false; }
    virtual float Opacity(const Vector2f&) const { return 1.0f; }
    // True if Opacity can be below one anywhere on the surface.
    virtual bool HasCutout() const { return false; }
    // Closed transmissive materials can provide an implicit homogeneous interior.
    // Explicit scene medium bindings take precedence. A null interior is vacuum.
    virtual bool OwnsInteriorMedium() const { return false; }
    virtual std::shared_ptr<Medium> InteriorMedium(const Vector2f& = Vector2f(0)) const { return nullptr; }
    virtual Vector3f InteriorIOR(const Vector2f& = Vector2f(0)) const { return Vector3f(1.0f); }
    virtual float ExteriorIOR() const { return 1.0f; }
    // Optional immutable material variant for the actual surrounding medium.
    virtual std::shared_ptr<Material> InMedium(float exterior_ior) const { return nullptr; }
    // Albedo/specular classification for denoiser auxiliary buffers.
    virtual MaterialAov Aov(const Hit_Payload&) const { return {}; }
    // The integrator's cosine measure must use the same normal as the BSDF.
    Vector3f GetSurfaceNormal(const Hit_Payload &rec) const;
    static Vector3f MappedNormal(const Hit_Payload& rec, const Texture* map);
    bool IsScatteringDirectionValid(const Hit_Payload& rec,
                                    const Vector3f& view_direction,
                                    const Vector3f& scatter_direction) const;
    
protected:
    std::shared_ptr<Texture> normal_texture = nullptr;
};
