/*
	Created by Yinghao He on 2025-05-21
*/
#pragma once

#include "Util.hpp"
#include "Ray.hpp"
#include "Texture.hpp"
#include "Spectrum.hpp"
#include <cstddef>
#include <new>
#include <utility>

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
    SampledSpectrum value{0.0f};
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
    bool wavelength_dependent = false;
};

struct TransportContext {
    SampledWavelengths* lambda = nullptr;
    float exterior_ior = 0.0f; // > 0 overrides Material::ExteriorIOR() with exact surrounding medium IOR
    float interior_ior = 0.0f; // > 0 overrides Material::InteriorIOR() with explicit/frozen interior IOR
    const Medium* incident_medium = nullptr;
    bool scene_transport = true;
};

// Stack-allocated per-vertex BSDF closure: built once per surface hit and reused across
// NEE Evaluate(), path Sample(), and caustic photon gather EvaluateAtWavelengths().
class VertexBSDF {
public:
    static constexpr size_t kStorageSize = 2048;
    static constexpr size_t kStorageAlign = 16;

    struct Ops {
        void (*destroy)(void*);
        void (*move)(void* dst, void* src);
        SampledSpectrum (*evaluate)(const void*, const Vector3f&, float&);
        SampledSpectrum (*evaluate_at_wl)(const void*, const Vector3f&, const SampledWavelengths&, float&);
        BSDFSample (*sample)(const void*, Sampler&);
    };

    VertexBSDF() = default;
    ~VertexBSDF() { Reset(); }
    VertexBSDF(const VertexBSDF&) = delete;
    VertexBSDF& operator=(const VertexBSDF&) = delete;
    VertexBSDF(VertexBSDF&& other) noexcept
    {
        if (other.ops) {
            other.ops->move(storage, other.storage);
            ops = other.ops;
            other.ops->destroy(other.storage);
            other.ops = nullptr;
        }
    }
    VertexBSDF& operator=(VertexBSDF&& other) noexcept
    {
        if (this != &other) {
            Reset();
            if (other.ops) {
                other.ops->move(storage, other.storage);
                ops = other.ops;
                other.ops->destroy(other.storage);
                other.ops = nullptr;
            }
        }
        return *this;
    }

    template <typename T, typename... Args>
    T& Emplace(const Ops* vtable, Args&&... args)
    {
        static_assert(sizeof(T) <= kStorageSize, "VertexBSDF storage too small");
        static_assert(alignof(T) <= kStorageAlign, "VertexBSDF alignment too small");
        Reset();
        T* ptr = new (storage) T(std::forward<Args>(args)...);
        ops = vtable;
        return *ptr;
    }

    void Reset()
    {
        if (ops) {
            ops->destroy(storage);
            ops = nullptr;
        }
    }

    bool Valid() const { return ops != nullptr; }

    SampledSpectrum Evaluate(const Vector3f& scatter_direction, float& pdf) const
    {
        if (!ops) {
            pdf = 0.0f;
            return SampledSpectrum(0.0f);
        }
        return ops->evaluate(storage, scatter_direction, pdf);
    }

    SampledSpectrum EvaluateAtWavelengths(const Vector3f& scatter_direction,
                                          const SampledWavelengths& photon_lambda,
                                          float& pdf) const
    {
        if (!ops) {
            pdf = 0.0f;
            return SampledSpectrum(0.0f);
        }
        return ops->evaluate_at_wl(storage, scatter_direction, photon_lambda, pdf);
    }

    BSDFSample Sample(Sampler& sampler) const
    {
        if (!ops)
            return BSDFSample{};
        return ops->sample(storage, sampler);
    }

private:
    alignas(kStorageAlign) std::byte storage[kStorageSize]{};
    const Ops* ops = nullptr;
};

class Material {
public:
    Material() = default;
    virtual ~Material() = default;

    virtual VertexBSDF GetBSDF(const Ray& r_in, const Hit_Payload& rec, TransportContext& ctx) const = 0;

    virtual BSDFSample Sample(const Ray& r_in, const Hit_Payload& rec, Sampler& sampler) const = 0;
    virtual SampledSpectrum Evaluate(const Ray& r_in, const Hit_Payload& rec, const Vector3f& scatter_direction, float& pdf) const = 0;
    virtual SampledSpectrum Emit(const Ray& r_in, const Hit_Payload& rec, float u, float v) const;
    virtual SampledSpectrum Emit(const Vector2f& uv, const SampledWavelengths& lambda) const { return SampledSpectrum(0.0f); }
    virtual Vector3f EmitRGB(const Vector2f& uv) const { return Vector3f(0.0f); }
    virtual bool IsEmit() const { return false; }
    virtual bool SupportsTransmission() const { return false; }
    virtual bool IsDispersive(const Vector2f& = Vector2f(0)) const { return false; }
    virtual bool IsPureSpecular(const Vector2f& = Vector2f(0)) const { return false; }
    virtual bool IsThinWalled() const { return false; }
    virtual float Opacity(const Vector2f&) const { return 1.0f; }
    // True if Opacity can be below one anywhere on the surface.
    virtual bool HasCutout() const { return false; }
    // Closed transmissive materials can provide an implicit homogeneous interior.
    // Explicit scene medium bindings take precedence. A null interior is vacuum.
    virtual bool OwnsInteriorMedium() const { return false; }
    virtual std::shared_ptr<Medium> InteriorMedium(const Vector2f& = Vector2f(0)) const { return nullptr; }
    // Fast non-owning lookup when the interior medium is spatially constant and owned by the material.
    virtual const Medium* ConstInteriorMedium() const { return nullptr; }
    virtual float InteriorIOR(const Vector2f& = Vector2f(0), float wavelength_nm = 587.6f) const { return 1.0f; }
    virtual float ExteriorIOR() const { return 1.0f; }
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
