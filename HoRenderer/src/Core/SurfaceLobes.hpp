/*
    Created by Yinghao He on 2026-10-25
*/
#pragma once

#include "Util.hpp"
#include <array>
namespace ThinFilm {
class Fresnel;
}

// Local coordinates: z is the surface normal, x is the surface tangent.
// All continuous densities are with respect to solid angle.
namespace SurfaceLobes {

float DielectricFresnel(double cosine, double relative_ior);
// OpenPBR's signed F0 modulation. The perfect-reflector endpoint is approached
// with a finite IOR so float transport does not introduce infinities.
float ModulatedIOR(double relative_ior, double weight);

// Three scalar integrals, not an RGB color.
struct GGXAlbedo {
    float reflector;
    float grazing;
    float dielectric;
};

class GGXReflection {
public:
    GGXReflection(float roughness, float anisotropy, float relative_ior,
                  std::shared_ptr<const ThinFilm::Fresnel> film = nullptr, bool preintegrate = true);
    bool IsDelta() const { return delta; }
    Vector3f Sample(const Vector3f& view, const Vector2f& u) const;
    float Pdf(const Vector3f& view, const Vector3f& light) const;
    float Evaluate(const Vector3f& view, const Vector3f& light) const;
    // Integral of f*cos: white reflector, Schlick grazing term, exact dielectric.
    GGXAlbedo Albedo(const Vector3f& view) const;
    // Integral of GGX * cos(theta_h) * (1-cos(theta_h))^6 * cos(theta_l).
    float EdgeTintAlbedo(const Vector3f& view) const;
    float InterfaceLoss(const Vector3f& view, bool inside) const;
    float AverageInterfaceLoss(bool inside) const;
    float AverageReflectionLoss() const;
    float Fresnel(float cosine) const { return DielectricFresnel(cosine, ior); }
    float AverageFresnel() const { return average_fresnel; }
    bool HasFilm() const { return bool(film); }
    Vector3f FilmFresnel(float cosine, bool inside = false) const;
    Vector3f FilmMetalFresnel(float cosine) const;
    Vector3f FilmAlbedo(const Vector3f& view, bool metallic = false) const;
    Vector3f FilmAverageFresnel(bool metallic = false) const;
    Vector3f FilmInterfaceLoss(const Vector3f& view, bool inside) const;
    Vector3f FilmAverageInterfaceLoss(bool inside) const;
    Vector3f SampleNormal(const Vector3f& view, const Vector2f& u) const;
    float MaskingWeight(const Vector3f& view, const Vector3f& light) const;

private:
    friend class DielectricInterface;
    friend class GGXRoughnessTable;
    GGXReflection(float roughness, float anisotropy, float relative_ior, const GGXReflection& lower,
                  const GGXReflection& upper, float blend);
    const GGXReflection* lower = nullptr;
    const GGXReflection* upper = nullptr;
    float blend = 0.0f;
    // Spatially varying optical parameters use lazily populated shared angular
    // moment caches; each value object also retains its last queried view.
    bool dynamic = false;
    struct Moments {
        Vector3f albedo{0}; // Packed reflector/grazing/dielectric quadrature moments.
        float edge = 0;
        Vector2f loss{0};
        Vector3f film_albedo{0}, metal_albedo{0};
        std::array<Vector3f, 2> film_loss{Vector3f(0), Vector3f(0)};
    };
    Moments Integrand(const Vector3f&, const Vector2f&) const;
    const Moments& Measure(const Vector3f&) const;
    void MeasureAverages() const;
    mutable bool measured_view = false, measured_averages = false;
    mutable Vector3f last_view{0};
    mutable Moments last_moments;
    static constexpr int CosineBins = 64;
    static constexpr int AzimuthBins = 16;
    float Distribution(const Vector3f& half) const;
    float Lambda(const Vector3f& direction) const;
    float G1(const Vector3f& direction) const;
    Vector2f alpha;
    float ior;
    float average_fresnel;
    bool delta;
    std::vector<Vector3f> albedo; // Same packed moments; exposed through GGXAlbedo.
    std::vector<float> edge_albedo;
    std::vector<Vector2f> interface_loss;
    mutable Vector2f interface_loss_average = Vector2f(0.0f);
    mutable float reflection_loss_average = 0.0f;
    std::shared_ptr<const ThinFilm::Fresnel> film;
    std::vector<Vector3f> film_albedo, film_metal_albedo;
    std::array<std::vector<Vector3f>, 2> film_loss;
    mutable std::array<Vector3f, 2> film_loss_average{Vector3f(0), Vector3f(0)};
};

// Immutable per-material roughness slices. At() returns a lightweight borrowed
// view: exact local GGX distribution, interpolated directional/average albedos.
// Keep the table alive for the lifetime of each returned view.
class GGXRoughnessTable {
public:
    GGXRoughnessTable(float roughness, float anisotropy, float ior, bool textured,
                      std::shared_ptr<const ThinFilm::Fresnel> film = nullptr);
    GGXReflection At(float roughness) const&;
    GGXReflection At(float roughness) const&& = delete;
    // Non-null for constant-roughness tables; callers can borrow directly without copying.
    const GGXReflection* Constant() const { return slices.size() == 1 ? &slices.front() : nullptr; }

private:
    static constexpr int RoughnessBins = 64;
    float constant_roughness, anisotropy, ior;
    std::vector<GGXReflection> slices;
};

struct InterfaceSample {
    Vector3f direction = Vector3f(0.0f);
    float value = 0.0f;
    float pdf = 0.0f;
    bool delta = false;
};

// Thick dielectric interface, radiance transport convention. Uses the same
// anisotropic GGX distribution as reflection. Rough interfaces are single scatter.
class DielectricInterface {
public:
    DielectricInterface(const GGXReflection& distribution, double transmitted_over_incident_ior)
        : distribution(distribution), eta(transmitted_over_incident_ior)
    {
    }
    bool IsDelta() const { return distribution.IsDelta() || eta == 1.0f; }
    float Fresnel(double cosine) const { return DielectricFresnel(cosine, eta); }
    float Eta() const { return eta; }
    InterfaceSample Sample(const Vector3f& view, const Vector2f& u, float branch) const;
    float Evaluate(const Vector3f& view, const Vector3f& light, float& pdf) const;

private:
    const GGXReflection& distribution;
    double eta;
};

// Coupled separable missing-energy approximation. It preserves the two-sided
// radiance reciprocity relation and closes the R + eta^2 T furnace deficit;
// it does not reproduce the angular distribution of a microsurface random walk.
class CompensatedDielectric {
public:
    CompensatedDielectric(const GGXReflection& distribution, double eta, bool inside)
        : distribution(distribution), single(distribution, eta), inside(inside)
    {
    }
    bool IsDelta() const { return single.IsDelta(); }
    float Fresnel(double c) const { return single.Fresnel(c); }
    float Eta() const { return single.Eta(); }
    InterfaceSample Sample(const Vector3f& view, const Vector2f& u, float branch) const;
    float Evaluate(const Vector3f& view, const Vector3f& light, float& pdf) const;

private:
    float SingleProbability(const Vector3f& view) const;
    float TransmissionProbability() const;
    const GGXReflection& distribution;
    DielectricInterface single;
    bool inside;
};

struct SheetWeights {
    Vector3f reflection, transmission;
    float ReflectionProbability() const;
};

struct SheetSample {
    Vector3f direction = Vector3f(0.0f);
    Vector3f value = Vector3f(0.0f);
    float pdf = 0.0f;
    bool delta = false;
};

// Conditional internal-interface estimator. The returned value*cos/pdf is
// the full RGB weight; its hidden microfacet proposal is not a local NEE PDF.
SheetSample SampleFilmInterface(const GGXReflection&, double eta, bool inside, const Vector3f& view, const Vector2f& u,
                                float branch);

// Symmetric thin sheet with the same ambient IOR on both sides. Smooth sheets
// sum the incoherent Fresnel/absorption series exactly. Rough sheets use a
// reciprocal GGX kernel folded across the tangent plane, with separable
// missing-energy compensation; this approximates, not simulates, two rough faces.
class ThinDielectric {
public:
    ThinDielectric(const GGXReflection& distribution, float ior, const Vector3f& color)
        : distribution(distribution), ior(ior), color(color)
    {
    }
    bool IsDelta() const { return distribution.IsDelta() || ior == 1.0f; }
    SheetWeights Weights(float cosine) const;
    SheetSample Sample(const Vector3f& view, const Vector2f& u, float branch) const;
    Vector3f Evaluate(const Vector3f& view, const Vector3f& light, float& pdf) const;

private:
    const GGXReflection& distribution;
    float ior;
    Vector3f color;
};

Vector3f EON(const Vector3f& view, const Vector3f& light, float roughness, const Vector3f& color);
Vector3f EONAlbedo(float cosine, float roughness, const Vector3f& color);

// Zeltner et al. 2022: normalized LTC lobe and its directional reflectance.
class Fuzz {
public:
    Fuzz(const Vector3f& view, float roughness);
    float Albedo() const { return reflectance; }
    float Pdf(const Vector3f& light) const;
    Vector3f Sample(const Vector2f& u) const;

private:
    Vector3f tangent;
    Vector3f bitangent;
    float a, b, reflectance;
};

Vector3f CosineSample(const Vector2f& u);
}
