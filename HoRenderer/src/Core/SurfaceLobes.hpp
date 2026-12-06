/*
    Created by Yinghao He on 2026-10-25
*/
#pragma once

#include "Util.hpp"
#include "Spectrum.hpp"
#include <array>
#include <complex>

// Local coordinates: z is the surface normal, x is the surface tangent.
// All continuous densities are with respect to solid angle.
namespace SurfaceLobes {

float DielectricFresnel(double cosine, double relative_ior);
// OpenPBR's signed F0 modulation. The perfect-reflector endpoint is approached
// with a finite IOR so float transport does not introduce infinities.
float ModulatedIOR(double relative_ior, double weight);

// Direct 4-wavelength thin-film power evaluation over a dielectric or conductor substrate.
SampledSpectrum EvaluateThinFilmDielectric(double cosine,
                                           const SampledWavelengths& lambda,
                                           double thickness_um,
                                           double incident_ior,
                                           double film_ior,
                                           double substrate_ior,
                                           bool from_inside = false);

SampledSpectrum EvaluateThinFilmConductor(double cosine,
                                          const SampledWavelengths& lambda,
                                          double thickness_um,
                                          double incident_ior,
                                          double film_ior,
                                          const SampledSpectrum& metal_f0,
                                          const SampledSpectrum& edge_tint);

// Three scalar integrals, not a color.
struct GGXAlbedo {
    float reflector;
    float grazing;
    float dielectric;
};

class GGXReflection {
public:
    GGXReflection(float roughness, float anisotropy, float relative_ior, bool preintegrate = true);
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
    bool dynamic = false;
    struct Moments {
        Vector3f albedo{0}; // Packed reflector/grazing/dielectric quadrature moments.
        float edge = 0;
        Vector2f loss{0};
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
    std::vector<Vector3f> albedo;
    std::vector<float> edge_albedo;
    std::vector<Vector2f> interface_loss;
    mutable Vector2f interface_loss_average = Vector2f(0.0f);
    mutable float reflection_loss_average = 0.0f;
};

// Immutable per-material roughness slices. At() returns a lightweight borrowed
// view: exact local GGX distribution, interpolated directional/average albedos.
class GGXRoughnessTable {
public:
    GGXRoughnessTable(float roughness, float anisotropy, float ior, bool textured);
    GGXReflection At(float roughness) const&;
    GGXReflection At(float roughness) const&& = delete;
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

class DielectricInterface {
public:
    DielectricInterface(const GGXReflection& distribution, double transmitted_over_incident_ior)
        : distribution(distribution), eta(transmitted_over_incident_ior)
    {
    }
    bool IsDelta() const { return distribution.IsDelta() || eta == 1.0; }
    float Fresnel(double cosine) const { return DielectricFresnel(cosine, eta); }
    float Eta() const { return static_cast<float>(eta); }
    InterfaceSample Sample(const Vector3f& view, const Vector2f& u, float branch) const;
    float Evaluate(const Vector3f& view, const Vector3f& light, float& pdf) const;

private:
    const GGXReflection& distribution;
    double eta;
};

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
    SampledSpectrum reflection{0.0f};
    SampledSpectrum transmission{0.0f};
    float ReflectionProbability(const SampledWavelengths& lambda) const;
};

struct SheetSample {
    Vector3f direction = Vector3f(0.0f);
    SampledSpectrum value{0.0f};
    float pdf = 0.0f;
    bool delta = false;
};

struct ThinFilmInterfaceParams {
    double exterior_ior = 1.0;
    double film_ior = 1.4;
    double substrate_ior = 1.5;
    double thickness_um = 0.0;
};

// Conditional internal-interface estimator with spectral Airy thin-film interference.
SheetSample SampleFilmInterface(const GGXReflection& distribution,
                                double eta,
                                bool inside,
                                const ThinFilmInterfaceParams& film,
                                const SampledWavelengths& lambda,
                                const Vector3f& view,
                                const Vector2f& u,
                                float branch);

class ThinDielectric {
public:
    ThinDielectric(const GGXReflection& distribution,
                   float ior,
                   const SampledSpectrum& color,
                   const SampledWavelengths& lambda)
        : distribution(distribution), ior(ior), color(color), lambda(lambda)
    {
    }
    bool IsDelta() const { return distribution.IsDelta() || ior == 1.0f; }
    SheetWeights Weights(float cosine) const;
    SheetSample Sample(const Vector3f& view, const Vector2f& u, float branch) const;
    SampledSpectrum Evaluate(const Vector3f& view, const Vector3f& light, float& pdf) const;

private:
    const GGXReflection& distribution;
    float ior;
    SampledSpectrum color;
    SampledWavelengths lambda;
};

SampledSpectrum EON(const Vector3f& view, const Vector3f& light, float roughness, const SampledSpectrum& color);
SampledSpectrum EONAlbedo(float cosine, float roughness, const SampledSpectrum& color);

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
} // namespace SurfaceLobes
