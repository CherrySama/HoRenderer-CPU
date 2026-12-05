/*
    Created by Yinghao He on 2025-06-22
*/
#include "OpenPBR.hpp"
#include "Hittable.hpp"
#include "Sampler.hpp"
#include "Medium.hpp"
#include "Subsurface.hpp"
#include "LayeredDielectric.hpp"
#include "FilmFresnel.hpp"
#include <array>
#include <atomic>
#include <limits>
#include <optional>

namespace {
// OpenPBR's Cauchy model. Wavelengths are in micrometers; nd is the
// specular-weight-modulated IOR at the Fraunhofer d line.
double CauchyIOR(double nd, double scale, double abbe, double wavelength)
{
    if (scale == 0 || nd == 1)
        return nd;
    constexpr double C = .6563, d = .5876, F = .4861;
    const double b = (nd - 1) * scale / (abbe * (1 / (F * F) - 1 / (C * C)));
    return nd + b * (1 / (wavelength * wavelength) - 1 / (d * d));
}

// A retained RGB channel selects one of these three lines; this is not
// continuous wavelength transport.
constexpr double DispersionWavelengths[3] = {.6563, .5876, .4861};

float Pow5(float x)
{
    return x * x * x * x * x;
}
float Brightness(const Vector3f& x)
{
    return glm::compMax(x);
}
Vector3f Reflectance(const Vector3f& x)
{
    return glm::clamp(x, Vector3f(0.0f), Vector3f(1.0f));
}
bool GeometricReflection(const Hit_Payload& hit, const Vector3f& view, const Vector3f& light)
{
    const Vector3f n =
        glm::dot(hit.geometric_normal, hit.geometric_normal) > Epsilon * Epsilon ? hit.geometric_normal : hit.normal;
    return glm::dot(view, n) * glm::dot(light, n) > 0.0f;
}

bool CanTransmit(const OpenPBRParameters& p)
{
    // Texture values are unknown at construction. Only a constant all-metal
    // surface can rule out dielectric transmission for every shading point.
    return p.transmission_weight.value > 0.0f && (p.base_metalness.value < 1.0f || bool(p.base_metalness.texture));
}

bool HasFilm(const OpenPBRParameters& p)
{
    return p.thin_film_weight.value > 0 && p.thin_film_thickness.value > 0;
}
bool HasCoatMixture(const OpenPBRParameters& p)
{
    return p.coat_weight.value > 0 && (p.coat_weight.texture || p.coat_weight.value < 1);
}

struct SurfaceControls {
    float base_weight, metalness, diffuse_roughness, transmission_weight;
    float coat_darkening, fuzz_weight, fuzz_roughness;
    float specular_roughness, subsurface_weight, thin_film_weight;
    float specular_weight, coat_ior;
    Vector3f subsurface_mfp;
    float subsurface_anisotropy;
    bool subsurface_volume;
    SurfaceControls(const OpenPBRParameters& p, const Vector2f& uv)
        : base_weight(glm::clamp(p.base_weight.Evaluate(uv), 0.0f, 1.0f)),
          metalness(glm::clamp(p.base_metalness.Evaluate(uv), 0.0f, 1.0f)),
          diffuse_roughness(glm::clamp(p.base_diffuse_roughness.Evaluate(uv), 0.0f, 1.0f)),
          transmission_weight(glm::clamp(p.transmission_weight.Evaluate(uv), 0.0f, 1.0f)),
          coat_darkening(glm::clamp(p.coat_darkening.Evaluate(uv), 0.0f, 1.0f)),
          fuzz_weight(glm::clamp(p.fuzz_weight.Evaluate(uv), 0.0f, 1.0f)),
          fuzz_roughness(glm::clamp(p.fuzz_roughness.Evaluate(uv), 0.0f, 1.0f)),
          specular_roughness(glm::clamp(p.specular_roughness.Evaluate(uv), 0.0f, 1.0f)),
          subsurface_weight(glm::clamp(p.subsurface_weight.Evaluate(uv), 0.0f, 1.0f)),
          thin_film_weight(glm::clamp(p.thin_film_weight.Evaluate(uv), 0.0f, 1.0f)),
          specular_weight(p.SpecularWeight(uv)), coat_ior(p.CoatIOR(uv)),
          subsurface_mfp(std::max(0.0f, p.subsurface_radius.Evaluate(uv)) *
                         Reflectance(p.subsurface_radius_scale.Evaluate(uv))),
          subsurface_anisotropy(glm::clamp(p.subsurface_scatter_anisotropy.Evaluate(uv), -1.0f, 1.0f)),
          subsurface_volume(!p.geometry_thin_walled && glm::compMax(subsurface_mfp) > 0.0f)
    {
    }
};

OpenPBRParameters Validate(OpenPBRParameters p)
{
    auto unit = [](float x, const char* name) {
        if (!std::isfinite(x) || x < 0.0f || x > 1.0f)
            throw std::invalid_argument(std::string("OpenPBR: ") + name + " must be in [0, 1]");
    };
    auto scalar = [&](const SurfaceScalar& x, const char* name, bool bounded = true) {
        if (x.channel < 0 || x.channel > 2)
            throw std::invalid_argument(std::string("OpenPBR: ") + name + " texture channel must be 0, 1 or 2");
        if (bounded)
            unit(x.value, name);
        else if (!std::isfinite(x.value) || x.value < 0.0f)
            throw std::invalid_argument(std::string("OpenPBR: ") + name + " must be finite and nonnegative");
    };
    scalar(p.base_weight, "base_weight");
    scalar(p.base_metalness, "base_metalness");
    scalar(p.base_diffuse_roughness, "base_diffuse_roughness");
    scalar(p.specular_weight, "specular_weight", false);
    scalar(p.thin_film_weight, "thin_film_weight");
    scalar(p.thin_film_thickness, "thin_film_thickness", false);
    scalar(p.thin_film_ior, "thin_film_ior", false);
    if (!std::isfinite(p.thin_film_ior.value) || p.thin_film_ior.value <= 0)
        throw std::invalid_argument("OpenPBR: thin_film_ior must be finite and positive");
    scalar(p.specular_roughness, "specular_roughness");
    scalar(p.specular_roughness_anisotropy, "specular_roughness_anisotropy");
    scalar(p.subsurface_weight, "subsurface_weight");
    scalar(p.subsurface_radius, "subsurface_radius", false);
    for (int c = 0; c < 3; ++c)
        unit(p.subsurface_radius_scale.value[c], "subsurface_radius_scale");
    if (p.subsurface_scatter_anisotropy.channel < 0 || p.subsurface_scatter_anisotropy.channel > 2)
        throw std::invalid_argument("OpenPBR: subsurface_scatter_anisotropy texture channel must be 0, 1 or 2");
    if (!std::isfinite(p.subsurface_scatter_anisotropy.value) || std::abs(p.subsurface_scatter_anisotropy.value) > 1.0f)
        throw std::invalid_argument("OpenPBR: subsurface_scatter_anisotropy must be in [-1, 1]");
    scalar(p.transmission_weight, "transmission_weight");
    scalar(p.transmission_dispersion_scale, "transmission_dispersion_scale");
    scalar(p.transmission_dispersion_abbe_number, "transmission_dispersion_abbe_number", false);
    if (p.transmission_dispersion_scale.value > 0 && p.transmission_dispersion_abbe_number.value == 0)
        throw std::invalid_argument(
            "OpenPBR: Abbe number must be nonnegative, and positive when dispersion is enabled");
    for (int c = 0; c < 3; ++c)
        unit(p.transmission_scatter.value[c], "transmission_scatter");
    if (p.transmission_scatter_anisotropy.channel < 0 || p.transmission_scatter_anisotropy.channel > 2)
        throw std::invalid_argument("OpenPBR: transmission_scatter_anisotropy texture channel must be 0, 1 or 2");
    if (!std::isfinite(p.transmission_scatter_anisotropy.value) ||
        std::abs(p.transmission_scatter_anisotropy.value) > 1.0f)
        throw std::invalid_argument("OpenPBR: transmission_scatter_anisotropy must be in [-1, 1]");
    if (!std::isfinite(p.transmission_depth) || p.transmission_depth < 0.0f)
        throw std::invalid_argument("OpenPBR: transmission_depth must be finite and nonnegative");
    scalar(p.coat_weight, "coat_weight");
    scalar(p.coat_roughness, "coat_roughness");
    scalar(p.coat_roughness_anisotropy, "coat_roughness_anisotropy");
    scalar(p.specular_ior, "specular_ior", false);
    scalar(p.coat_ior, "coat_ior", false);
    if (p.specular_ior.value <= 0 || p.coat_ior.value <= 0)
        throw std::invalid_argument("OpenPBR: IOR must be finite and positive");
    scalar(p.coat_darkening, "coat_darkening");
    scalar(p.fuzz_weight, "fuzz_weight");
    scalar(p.fuzz_roughness, "fuzz_roughness");
    scalar(p.geometry_opacity, "geometry_opacity");
    scalar(p.emission_luminance, "emission_luminance", false);
    for (int c = 0; c < 3; ++c)
        if (!std::isfinite(p.emission_color.value[c]) || p.emission_color.value[c] < 0.0f)
            throw std::invalid_argument("OpenPBR: emission_color must be finite and nonnegative");
    auto ior = [](float x) {
        if (!std::isfinite(x) || x <= 0)
            throw std::invalid_argument("OpenPBR: IOR must be finite and positive");
    };
    ior(p.exterior_ior);
    for (const auto* color :
         {&p.base_color, &p.specular_color, &p.coat_color, &p.fuzz_color, &p.transmission_color, &p.subsurface_color})
        for (int c = 0; c < 3; ++c)
            unit(color->value[c], "color");
    return p;
}

float BaseRoughness(float r, float c, float coat_weight)
{
    const float broadened = std::pow(std::min(1.0f, r * r * r * r + 2.0f * c * c * c * c), 0.25f);
    return glm::mix(r, broadened, coat_weight);
}

float BaseIOR(const OpenPBRParameters& p, const Vector2f& uv = Vector2f(0), float interior_nd = 0)
{
    if (interior_nd > 0)
        return interior_nd / p.exterior_ior;
    // OpenPBR's IOR-ratio inversion approximation suppresses spurious coat/base
    // TIR when refracted directions are represented by independent surface lobes.
    const float specular_ior = p.SpecularIOR(uv), coat_ior = p.CoatIOR(uv);
    const float ratio = specular_ior / coat_ior;
    const float eta = glm::mix(specular_ior / p.exterior_ior, std::max(ratio, 1.0f / ratio), p.coat_weight.value);
    return SurfaceLobes::ModulatedIOR(eta, p.SpecularWeight(uv));
}

std::shared_ptr<const ThinFilm::Fresnel> BaseFilm(const OpenPBRParameters& p)
{
    if (!HasFilm(p) || HasCoatMixture(p) || p.HasVaryingBaseOptics())
        return nullptr;
    const double exterior = glm::mix(p.exterior_ior, p.coat_ior.value, p.coat_weight.value);
    const double ratio = p.specular_ior.value / exterior;
    // Keep the signed IOR ratio for the film's phase and evanescent waves;
    // the opaque lobe's no-film ratio inversion is not valid for interference.
    const double substrate = exterior * SurfaceLobes::ModulatedIOR(ratio, p.specular_weight.value);
    return std::make_shared<ThinFilm::Fresnel>(exterior, substrate, p.thin_film_ior.value, p.thin_film_thickness.value,
                                               1, p.base_weight.value * p.base_color.value, p.specular_color.value);
}

// Borrows an immutable constant-roughness GGX lobe when possible, avoiding
// per-hit construction/destruction of GGXReflection's internal tables.
struct ResolvedLobe {
    std::optional<SurfaceLobes::GGXReflection> owned;
    const SurfaceLobes::GGXReflection* ptr = nullptr;
    const SurfaceLobes::GGXReflection& Get() const { return *ptr; }
    explicit operator bool() const { return ptr != nullptr; }
};

void ResolveBaseInto(ResolvedLobe& out, const OpenPBRParameters& p, const Vector2f& uv,
                     const SurfaceLobes::GGXRoughnessTable& table, float interior_nd = 0)
{
    const float eta = BaseIOR(p, uv, interior_nd);
    const bool overridden = interior_nd > 0 && std::abs(eta - BaseIOR(p, uv)) > 1e-6f * std::max(1.0f, eta);
    if (!p.HasVaryingBaseOptics() && !overridden) {
        if (const auto* constant = table.Constant()) {
            out.ptr = constant;
            return;
        }
        const float r = BaseRoughness(glm::clamp(p.specular_roughness.Evaluate(uv), 0.0f, 1.0f),
                                      glm::clamp(p.coat_roughness.Evaluate(uv), 0.0f, 1.0f), p.coat_weight.value);
        out.owned.emplace(table.At(r));
        out.ptr = &*out.owned;
        return;
    }
    const float r = BaseRoughness(glm::clamp(p.specular_roughness.Evaluate(uv), 0.0f, 1.0f),
                                  glm::clamp(p.coat_roughness.Evaluate(uv), 0.0f, 1.0f), p.coat_weight.value);
    std::shared_ptr<const ThinFilm::Fresnel> film;
    const float thickness = std::max(0.0f, p.thin_film_thickness.Evaluate(uv));
    if (p.thin_film_weight.value > 0 && thickness > 0) {
        const double exterior = glm::mix(p.exterior_ior, p.CoatIOR(uv), p.coat_weight.value);
        const double substrate =
            exterior * SurfaceLobes::ModulatedIOR(p.SpecularIOR(uv) / exterior, p.SpecularWeight(uv));
        film = ThinFilm::Fresnel::ForPoint(
            exterior, substrate, std::max(1e-4f, p.thin_film_ior.Evaluate(uv)), thickness,
            glm::clamp(p.base_weight.Evaluate(uv), 0.0f, 1.0f) * Reflectance(p.base_color.Evaluate(uv)),
            Reflectance(p.specular_color.Evaluate(uv)));
    }
    out.owned.emplace(r, glm::clamp(p.specular_roughness_anisotropy.Evaluate(uv), 0.0f, 1.0f), eta, film, false);
    out.ptr = &*out.owned;
}

void ResolveCoatInto(ResolvedLobe& out, const OpenPBRParameters& p, const Vector2f& uv,
                     const SurfaceLobes::GGXRoughnessTable& table)
{
    if (!p.HasVaryingCoatOptics()) {
        if (const auto* constant = table.Constant()) {
            out.ptr = constant;
            return;
        }
        const float r = glm::clamp(p.coat_roughness.Evaluate(uv), 0.0f, 1.0f);
        out.owned.emplace(table.At(r));
        out.ptr = &*out.owned;
        return;
    }
    const float r = glm::clamp(p.coat_roughness.Evaluate(uv), 0.0f, 1.0f);
    out.owned.emplace(r, glm::clamp(p.coat_roughness_anisotropy.Evaluate(uv), 0.0f, 1.0f),
                      p.CoatIOR(uv) / p.exterior_ior, nullptr, false);
    out.ptr = &*out.owned;
}

glm::mat3 CoatTransform(const OpenPBRParameters& p, const Hit_Payload& hit, const ShadingFrame& base)
{
    if (!p.geometry_coat_normal && !p.geometry_coat_tangent)
        return glm::mat3(1);
    const ShadingFrame coat_frame(
        hit, p.geometry_coat_normal ? Material::MappedNormal(hit, p.geometry_coat_normal.get()) : base.z,
        p.geometry_coat_tangent ? p.geometry_coat_tangent.get() : p.geometry_tangent.get());
    return glm::mat3(coat_frame.Local(base.x), coat_frame.Local(base.y), coat_frame.Local(base.z));
}

glm::mat3 FuzzTransform(const glm::mat3& to_coat, float weight)
{
    const Vector3f normal =
        glm::normalize(glm::mix(Vector3f(0, 0, 1), glm::transpose(to_coat) * Vector3f(0, 0, 1), weight));
    Vector3f x = Vector3f(1, 0, 0) - normal * normal.x;
    if (glm::length2(x) < 1e-12f)
        x = glm::cross(Vector3f(0, 1, 0), normal);
    x = glm::normalize(x);
    return glm::transpose(glm::mat3(x, glm::cross(normal, x), normal));
}

enum Lobe { DiffuseLobe, BaseSpecularLobe, CoatLobe, FuzzLobe, TransmissionLobe, SubsurfaceLobe, LobeCount };

// One resolved shading point shared by evaluation and sampling. The lobe
// probabilities are proposal densities; the BSDF always evaluates the full sum.
struct ShadingPoint {
    const OpenPBRParameters& p;
    const SurfaceControls controls;
    ResolvedLobe base_lobe;
    ResolvedLobe coat_lobe;
    Vector3f v, color{0}, metal_f0{0}, metal_comp{1}, fuzz_color{0}, coat_color{1}, darkening{1};
    glm::mat3 to_coat;
    Vector3f coat_view;
    glm::mat3 to_fuzz{1};
    Vector3f fuzz_view{0};
    std::optional<SurfaceLobes::Fuzz> fuzz;
    std::optional<SurfaceLobes::CompensatedDielectric> glass;
    std::optional<SurfaceLobes::ThinDielectric> sheet;
    Vector3f transmission_tint{1};
    Vector3f specular_tint{1}, edge_coefficient{0};
    float opaque_dielectric_weight = 0.0f, glass_weight = 0.0f;
    float dielectric_comp = 1.0f, coat_comp = 1.0f, coat_e = 0.0f, fuzz_e = 0.0f;
    Vector3f diffuse_weight{0}, subsurface_weight{0}, dielectric_factor{1};
    Vector3f film_metal_comp{1};
    Vector3f subsurface_color{0};
    bool has_coat = false, has_fuzz = false, has_metal = false, has_opaque = false, has_subsurface = false;
    bool layered_glass = false;
    float coat_reflection_weight = 0.0f;
    std::array<float, LobeCount> probability{};

    const SurfaceLobes::GGXReflection& Base() const { return base_lobe.Get(); }
    const SurfaceLobes::GGXReflection& Coat() const { return coat_lobe.Get(); }

    ShadingPoint(const OpenPBRParameters& p, const SurfaceLobes::GGXRoughnessTable& base_table,
                 const SurfaceLobes::GGXRoughnessTable& coat_table, const Vector3f& v, const Vector2f& uv,
                 bool front_face, const glm::mat3& to_coat = glm::mat3(1), float interior_nd = 0)
        : p(p), controls(p, uv), v(v), to_coat(to_coat), coat_view(to_coat * v)
    {
        opaque_dielectric_weight = (1.0f - controls.metalness) * (1.0f - controls.transmission_weight);
        glass_weight = (1.0f - controls.metalness) * controls.transmission_weight;
        has_coat = p.coat_weight.value > 0.0f;
        has_fuzz = controls.fuzz_weight > 0.0f;
        has_metal = controls.metalness > 0.0f;
        has_opaque = opaque_dielectric_weight > 0.0f;
        has_subsurface = has_opaque && controls.subsurface_weight > 0.0f;
        layered_glass = (has_coat || HasFilm(p) || p.transmission_dispersion_scale.value > 0) && glass_weight > 0.0f;
        // The sampling-only coated-glass branch already includes coat reflection.
        coat_reflection_weight = p.coat_weight.value * (layered_glass ? 1.0f - glass_weight : 1.0f);

        ResolveBaseInto(base_lobe, p, uv, base_table, interior_nd);
        const auto& base = Base();

        if (has_coat)
            ResolveCoatInto(coat_lobe, p, uv, coat_table);

        if (has_fuzz) {
            to_fuzz = FuzzTransform(to_coat, p.coat_weight.value);
            fuzz_view = to_fuzz * v;
            fuzz.emplace(fuzz_view, controls.fuzz_roughness);
            fuzz_color = Reflectance(p.fuzz_color.Evaluate(uv));
            fuzz_e = fuzz_view.z > 0 ? controls.fuzz_weight * fuzz->Albedo() : 0;
        }

        specular_tint = (!front_face && !p.geometry_thin_walled) ? Vector3f(1.0f)
                                                                 : Reflectance(p.specular_color.Evaluate(uv));

        if (has_opaque || has_metal) {
            color = Reflectance(p.base_color.Evaluate(uv));
            if (has_subsurface)
                subsurface_color = Reflectance(p.subsurface_color.Evaluate(uv));
        }

        if (has_coat) {
            coat_color = Reflectance(p.coat_color.Evaluate(uv));
            const auto& coat = Coat();
            const auto coat_albedo = coat_view.z > 0 ? coat.Albedo(coat_view) : SurfaceLobes::GGXAlbedo{1, 0, 0};
            coat_comp =
                1.0f + coat.AverageFresnel() * (1.0f - coat_albedo.reflector) / std::max(coat_albedo.reflector, 1e-6f);
            coat_e = glm::clamp(coat_albedo.dielectric * coat_comp, 0.0f, 1.0f);
        }

        Vector3f dielectric_energy(0.0f);
        Vector3f metal_e(0.0f);
        if (has_opaque || has_metal) {
            const auto base_albedo = base.Albedo(v);
            const float missing = (1.0f - base_albedo.reflector) / std::max(base_albedo.reflector, 1e-6f);
            // Turquin multiple-scattering approximation. Directional albedos use
            // exactly the same Fresnel/Smith model as the single-scattering lobe.
            dielectric_comp = 1.0f + base.AverageFresnel() * missing;
            const float dielectric_e = glm::clamp(base_albedo.dielectric * dielectric_comp, 0.0f, 1.0f);
            dielectric_factor = Vector3f(dielectric_comp);
            dielectric_energy = Vector3f(dielectric_e);
            if (has_metal) {
                metal_f0 = controls.base_weight * color;
                constexpr float edge_cosine = 1.0f / 7.0f;
                const float edge_schlick = Pow5(1.0f - edge_cosine);
                edge_coefficient = (metal_f0 + (Vector3f(1.0f) - metal_f0) * edge_schlick) *
                                   (Vector3f(1.0f) - specular_tint) / (edge_cosine * edge_schlick * (1.0f - edge_cosine));
                // 2*integral_0^1 c^2*(1-c)^6 dc = 1/126. Extreme artistic F82
                // inputs can undershoot zero; clamp Fresnel and its mean to physical bounds.
                const Vector3f metal_average =
                    Reflectance(metal_f0 + (Vector3f(1.0f) - metal_f0) / 21.0f - edge_coefficient / 126.0f);
                metal_comp = Vector3f(1.0f) + metal_average * missing;
                metal_e =
                    glm::max(Vector3f(0.0f), metal_f0 * (base_albedo.reflector - base_albedo.grazing) +
                                                 Vector3f(base_albedo.grazing) -
                                                 edge_coefficient * base.EdgeTintAlbedo(v)) *
                    metal_comp * std::min(controls.specular_weight, 1.0f);
            }
            if (base.HasFilm()) {
                dielectric_factor = Vector3f(1) + base.FilmAverageFresnel() * missing;
                dielectric_energy = glm::mix(dielectric_energy, Reflectance(base.FilmAlbedo(v) * dielectric_factor),
                                             controls.thin_film_weight);
                if (has_metal) {
                    film_metal_comp = Vector3f(1) + base.FilmAverageFresnel(true) * missing;
                    metal_e = glm::mix(metal_e,
                                       base.FilmAlbedo(v, true) * film_metal_comp *
                                           std::min(controls.specular_weight, 1.0f),
                                       controls.thin_film_weight);
                }
            }
            diffuse_weight = opaque_dielectric_weight * (Vector3f(1) - dielectric_energy) * controls.base_weight *
                             (1.0f - controls.subsurface_weight);
            subsurface_weight =
                opaque_dielectric_weight * (Vector3f(1) - dielectric_energy) * controls.subsurface_weight;
        }

        // Approximate inter-reflection darkening under the coat (OpenPBR).
        if (has_coat && (has_opaque || has_metal) && controls.coat_darkening > 0.0f) {
            const auto& coat = Coat();
            const float coat_eta = controls.coat_ior / p.exterior_ior;
            const float kr = 1.0f - (1.0f - coat.AverageFresnel()) / (coat_eta * coat_eta);
            const float ks = coat_view.z > 0 ? coat.Fresnel(coat_view.z) : 0;
            const float rd = glm::mix(1.0f, controls.specular_roughness, base.Fresnel(v.z));
            const float rb = glm::mix(rd, controls.specular_roughness, controls.metalness);
            const float k = glm::mix(ks, kr, rb);
            const Vector3f opaque_estimate =
                glm::mix(controls.base_weight * color, subsurface_color, controls.subsurface_weight);
            const Vector3f base_estimate =
                glm::mix(opaque_estimate, metal_f0 * std::min(controls.specular_weight, 1.0f), controls.metalness);
            const Vector3f d = (1.0f - k) / glm::max(Vector3f(1.0f) - base_estimate * k, Vector3f(1e-6f));
            darkening = glm::mix(Vector3f(1.0f), d, p.coat_weight.value * controls.coat_darkening);
        }

        const Vector3f attenuation = BaseAttenuation(v);
        if (has_opaque && controls.base_weight > 0.0f && controls.subsurface_weight < 1.0f)
            probability[DiffuseLobe] = Brightness(attenuation * diffuse_weight *
                                                  SurfaceLobes::EONAlbedo(v.z, controls.diffuse_roughness, color));
        if (has_opaque || has_metal) {
            probability[BaseSpecularLobe] =
                Brightness(attenuation *
                           (opaque_dielectric_weight * specular_tint * dielectric_energy + controls.metalness * metal_e));
            // Keep support when clamping a negative F82 fit leaves a positive lobe.
            if (controls.metalness * controls.specular_weight > 0.0f)
                probability[BaseSpecularLobe] = std::max(
                    probability[BaseSpecularLobe], 1e-4f * controls.metalness * std::min(controls.specular_weight, 1.0f));
        }
        probability[CoatLobe] = (1.0f - fuzz_e) * coat_reflection_weight * coat_e;
        probability[FuzzLobe] = fuzz_e * Brightness(fuzz_color);
        if (glass_weight > 0.0f) {
            transmission_tint =
                p.transmission_depth == 0.0f ? Reflectance(p.transmission_color.Evaluate(uv)) : Vector3f(1.0f);
            if (p.geometry_thin_walled) {
                sheet.emplace(base, BaseIOR(p, uv), Reflectance(p.transmission_color.Evaluate(uv)));
                const auto weights = sheet->Weights(v.z);
                probability[TransmissionLobe] =
                    glass_weight * Brightness(specular_tint * weights.reflection + weights.transmission);
            } else {
                const double base_eta = double(BaseIOR(p, uv, interior_nd));
                glass.emplace(base, front_face ? base_eta : 1.0 / base_eta, !front_face);
                const float glass_fresnel = glass->Fresnel(v.z);
                probability[TransmissionLobe] =
                    glass_weight * (glass_fresnel + (1.0f - glass_fresnel) * Brightness(transmission_tint) /
                                                        (glass->Eta() * glass->Eta()));
            }
            if (layered_glass)
                probability[TransmissionLobe] = glass_weight;
            probability[TransmissionLobe] *= 1.0f - fuzz_e;
        }
        if (has_subsurface) {
            probability[SubsurfaceLobe] = Brightness(attenuation * subsurface_weight * subsurface_color);
            // A finite black (purely absorbing) volume still has ballistic
            // transmission. Its semi-infinite albedo is not a valid support test.
            if (controls.subsurface_volume)
                probability[SubsurfaceLobe] =
                    std::max(probability[SubsurfaceLobe], .05f * Brightness(attenuation * subsurface_weight));
        }
        float sum = 0.0f;
        for (float weight : probability)
            sum += weight;
        if (sum > 0.0f)
            for (float& weight : probability)
                weight /= sum;
    }

    Vector3f BaseAttenuation(const Vector3f& l) const
    {
        if (!has_coat)
            return Vector3f(1.0f - fuzz_e);
        const float eta = controls.coat_ior / p.exterior_ior;
        const float eta2 = eta * eta;
        const float lc = (to_coat * l).z;
        const float cv = std::sqrt(std::max(1e-8f, 1.0f - (1.0f - coat_view.z * coat_view.z) / eta2));
        const float cl = std::sqrt(std::max(1e-8f, 1.0f - (1.0f - lc * lc) / eta2));
        // coat_color is the DOUBLE-pass normal-incidence transmittance.
        const Vector3f absorption = glm::pow(coat_color, Vector3f(0.5f / cv + 0.5f / cl));
        return (1.0f - fuzz_e) * (1.0f - p.coat_weight.value * coat_e) * darkening *
               glm::mix(Vector3f(1.0f), absorption, p.coat_weight.value);
    }

    Vector3f BaseFresnel(float cosine) const
    {
        const auto& base = Base();
        Vector3f bare(0.0f);
        if (has_opaque)
            bare += opaque_dielectric_weight * specular_tint * (base.Fresnel(cosine) * dielectric_comp);
        if (has_metal) {
            const float schlick = Pow5(1.0f - cosine);
            const Vector3f fm = Reflectance(metal_f0 + (Vector3f(1.0f) - metal_f0) * schlick -
                                            edge_coefficient * cosine * schlick * (1.0f - cosine));
            bare += controls.metalness * std::min(controls.specular_weight, 1.0f) * fm * metal_comp;
        }
        if (!base.HasFilm())
            return bare;
        Vector3f covered(0.0f);
        if (has_opaque)
            covered += opaque_dielectric_weight * specular_tint * base.FilmFresnel(cosine) * dielectric_factor;
        if (has_metal)
            covered += controls.metalness * std::min(controls.specular_weight, 1.0f) * base.FilmMetalFresnel(cosine) *
                       film_metal_comp;
        return glm::mix(bare, covered, controls.thin_film_weight);
    }

    Vector3f Evaluate(const Vector3f& l, float& pdf) const
    {
        pdf = 0.0f;
        if (l.z == 0.0f)
            return Vector3f(0.0f);
        float glass_pdf = 0.0f;
        Vector3f glass_value(0.0f);
        if (glass_weight > 0.0f && !layered_glass) {
            if (p.geometry_thin_walled)
                glass_value = sheet->Evaluate(v, l, glass_pdf);
            else
                glass_value = glass->Evaluate(v, l, glass_pdf) * (l.z < 0.0f ? transmission_tint : Vector3f(1.0f));
        }
        pdf = probability[TransmissionLobe] * glass_pdf;
        Vector3f local_subsurface(0.0f);
        if (has_subsurface && !controls.subsurface_volume) {
            const float split = p.geometry_thin_walled
                                    ? 0.5f * (1.0f + (l.z < 0.0f ? 1.0f : -1.0f) * controls.subsurface_anisotropy)
                                    : (l.z > 0.0f ? 1.0f : 0.0f);
            const Vector3f folded(l.x, l.y, std::abs(l.z));
            local_subsurface = BaseAttenuation(l) * (subsurface_weight * split) *
                               SurfaceLobes::EON(v, folded, controls.diffuse_roughness, subsurface_color);
            pdf += probability[SubsurfaceLobe] * split * std::abs(l.z) * INV_PI;
        }
        if (l.z < 0.0f)
            return (1.0f - fuzz_e) * glass_weight * glass_value + local_subsurface;
        Vector3f substrate(0.0f);
        if (probability[DiffuseLobe] > 0.0f) {
            substrate += diffuse_weight * SurfaceLobes::EON(v, l, controls.diffuse_roughness, color);
            pdf += probability[DiffuseLobe] * l.z * INV_PI;
        }
        if (has_opaque || has_metal) {
            if (probability[BaseSpecularLobe] > 0.0f || has_metal || controls.specular_weight > 0.0f) {
                const float vh = glm::clamp(glm::dot(v, glm::normalize(v + l)), 0.0f, 1.0f);
                const auto& base = Base();
                substrate += BaseFresnel(vh) * base.Evaluate(v, l);
                pdf += probability[BaseSpecularLobe] * base.Pdf(v, l);
            }
        }
        Vector3f total = local_subsurface + (1.0f - fuzz_e) * specular_tint * (glass_weight * glass_value);
        if (has_opaque || has_metal)
            total += BaseAttenuation(l) * substrate;
        if (has_coat && coat_reflection_weight > 0.0f) {
            const auto& coat = Coat();
            const Vector3f coat_light = to_coat * l;
            if (coat_view.z > 0 && coat_light.z > 0) {
                const float coat_vh = glm::clamp(glm::dot(coat_view, glm::normalize(coat_view + coat_light)), 0.0f, 1.0f);
                pdf += probability[CoatLobe] * coat.Pdf(coat_view, coat_light);
                total += Vector3f((1.0f - fuzz_e) * coat_reflection_weight * coat_comp * coat.Fresnel(coat_vh) *
                                  coat.Evaluate(coat_view, coat_light) * coat_light.z / l.z);
            }
        }
        if (has_fuzz && fuzz_view.z > 0) {
            const float fuzz_pdf = fuzz->Pdf(to_fuzz * l);
            pdf += probability[FuzzLobe] * fuzz_pdf;
            total += fuzz_e * fuzz_color * (fuzz_pdf / l.z);
        }
        return total;
    }

    Vector3f DeltaValue(const Vector3f& l, float& mass) const
    {
        Vector3f value(0.0f);
        mass = 0.0f;
        if (l.z == 0)
            return value;
        const bool base_direction = glm::length2(l - Vector3f(-v.x, -v.y, v.z)) < 1e-12f;
        if (glass_weight > 0.0f && !layered_glass && p.geometry_thin_walled && sheet->IsDelta()) {
            const auto weights = sheet->Weights(v.z);
            const float pr = weights.ReflectionProbability();
            if (l.z < 0.0f) {
                if (glm::length2(l + v) >= 1e-12f)
                    return value;
                mass = probability[TransmissionLobe] * (1.0f - pr);
                return (1.0f - fuzz_e) * glass_weight * weights.transmission / std::abs(l.z);
            }
            if (base_direction) {
                mass += probability[TransmissionLobe] * pr;
                value += (1.0f - fuzz_e) * glass_weight * specular_tint * weights.reflection;
            }
        } else if (glass_weight > 0.0f && !layered_glass && !p.geometry_thin_walled && glass->IsDelta()) {
            const float f = glass->Fresnel(v.z);
            if (l.z < 0.0f) {
                if (glm::length2(l - glm::refract(-v, Vector3f(0, 0, 1), 1.0f / glass->Eta())) >= 1e-12f)
                    return value;
                mass = probability[TransmissionLobe] * (1.0f - f);
                return (1.0f - fuzz_e) * glass_weight * transmission_tint * (1.0f - f) /
                       (std::abs(l.z) * glass->Eta() * glass->Eta());
            }
            if (base_direction) {
                mass += probability[TransmissionLobe] * f;
                value += (1.0f - fuzz_e) * specular_tint * (glass_weight * f);
            }
        }
        // Coincident delta lobes must be summed in the same discrete measure.
        if ((has_opaque || has_metal) && Base().IsDelta() && base_direction) {
            value += BaseAttenuation(l) * BaseFresnel(v.z);
            mass += probability[BaseSpecularLobe];
        }
        if (has_coat) {
            const auto& coat = Coat();
            const Vector3f cl = to_coat * l;
            if (coat.IsDelta() && coat_view.z > 0 &&
                glm::length2(cl - Vector3f(-coat_view.x, -coat_view.y, coat_view.z)) < 1e-12f) {
                value += Vector3f((1.0f - fuzz_e) * coat_reflection_weight * coat.Fresnel(coat_view.z));
                mass += probability[CoatLobe];
            }
        }
        return value / l.z;
    }
};
}

namespace {
std::atomic<uint64_t> next_variant_cache_id{1};
}

OpenPBR::OpenPBR(const OpenPBRParameters& input)
    : variant_cache_id(next_variant_cache_id.fetch_add(1, std::memory_order_relaxed)),
      parameters(Validate(input)),
      base((HasCoatMixture(parameters) || parameters.HasVaryingBaseOptics())
               ? 0.0f
               : BaseRoughness(parameters.specular_roughness.value, parameters.coat_roughness.value,
                               parameters.coat_weight.value),
           parameters.specular_roughness_anisotropy.value, BaseIOR(parameters),
           !HasCoatMixture(parameters) && !parameters.HasVaryingBaseOptics() &&
               (bool(parameters.specular_roughness.texture) ||
                (parameters.coat_weight.value > 0.0f && bool(parameters.coat_roughness.texture))),
           BaseFilm(parameters)),
      coat((HasCoatMixture(parameters) || parameters.HasVaryingCoatOptics()) ? 0.0f : parameters.coat_roughness.value,
           parameters.coat_roughness_anisotropy.value, parameters.coat_ior.value / parameters.exterior_ior,
           !HasCoatMixture(parameters) && !parameters.HasVaryingCoatOptics() && bool(parameters.coat_roughness.texture))
{
    normal_texture = parameters.geometry_normal;
    interior_medium = CreateInteriorMedium();
    if (HasCoatMixture(parameters)) {
        auto p = parameters;
        p.coat_weight = 0.0f;
        coat_components[0] = std::make_shared<OpenPBR>(p);
        p.coat_weight = 1.0f;
        coat_components[1] = std::make_shared<OpenPBR>(p);
        return;
    }
    if (CanTransmit(parameters) && (parameters.coat_weight.value > 0.0f || HasFilm(parameters) ||
                                    parameters.transmission_dispersion_scale.value > 0))
        layered_transmission = std::make_shared<LayeredDielectric>(parameters, interior_medium);
}

Vector3f OpenPBR::Evaluate(const Ray& ray, const Hit_Payload& hit, const Vector3f& direction, float& pdf) const
{
    if (coat_components[0]) {
        const float coverage = glm::clamp(parameters.coat_weight.Evaluate(hit.uv), 0.0f, 1.0f);
        float a = 0, b = 0;
        const auto bare = coat_components[0]->Evaluate(ray, hit, direction, a);
        const auto covered = coat_components[1]->Evaluate(ray, hit, direction, b);
        pdf = glm::mix(a, b, coverage);
        return glm::mix(bare, covered, coverage);
    }
    pdf = 0.0f;
    const ShadingFrame frame(hit, GetSurfaceNormal(hit), parameters.geometry_tangent.get());
    const Vector3f view = -glm::normalize(ray.direction());
    const Vector3f v = frame.Local(view), l = frame.Local(direction);
    if (v.z <= 0.0f || l.z == 0.0f || !IsScatteringDirectionValid(hit, view, direction))
        return Vector3f(0.0f);
    if ((l.z > 0.0f) != GeometricReflection(hit, view, direction))
        return Vector3f(0.0f);
    const Vector3f value = ShadingPoint(parameters, base, coat, v, hit.uv, hit.front_face,
                                        CoatTransform(parameters, hit, frame), hit.interior_ior.y)
                               .Evaluate(l, pdf);
    const float opacity = Opacity(hit.uv);
    pdf *= opacity;
    return value * opacity;
}

Vector3f OpenPBR::EvaluateDelta(const Ray& ray, const Hit_Payload& hit, const Vector3f& direction, float& pdf) const
{
    pdf = 0;
    const ShadingFrame frame(hit, GetSurfaceNormal(hit), parameters.geometry_tangent.get());
    const auto view = -glm::normalize(ray.direction());
    const auto v = frame.Local(view), l = frame.Local(direction);
    if (v.z <= 0 || l.z == 0 || !IsScatteringDirectionValid(hit, view, direction))
        return Vector3f(0);
    if ((l.z > 0) != GeometricReflection(hit, view, direction))
        return Vector3f(0);
    const auto value = ShadingPoint(parameters, base, coat, v, hit.uv, hit.front_face,
                                    CoatTransform(parameters, hit, frame), hit.interior_ior.y)
                           .DeltaValue(l, pdf);
    const float opacity = Opacity(hit.uv);
    pdf *= opacity;
    return value * opacity;
}

BSDFSample OpenPBR::Sample(const Ray& ray, const Hit_Payload& hit, Sampler& sampler) const
{
    if (coat_components[0]) {
        const float coverage = glm::clamp(parameters.coat_weight.Evaluate(hit.uv), 0.0f, 1.0f);
        const int selected = coverage == 1 || (coverage > 0 && sampler.random_float() < coverage) ? 1 : 0;
        auto result = coat_components[selected]->Sample(ray, hit, sampler);
        if (result.pdf <= 0 || result.event == BSDFEvent::Null)
            return result;
        const float q = selected ? coverage : 1 - coverage;
        if (result.event == BSDFEvent::Nonlocal) {
            result.value *= q;
            result.pdf *= q;
        } else {
            float other_pdf = 0;
            const auto& other = *coat_components[1 - selected];
            const auto value = result.delta ? other.EvaluateDelta(ray, hit, result.direction, other_pdf)
                                            : other.Evaluate(ray, hit, result.direction, other_pdf);
            result.value = q * result.value + (1 - q) * value;
            result.pdf = q * result.pdf + (1 - q) * other_pdf;
        }
        return result;
    }
    BSDFSample result;
    const ShadingFrame frame(hit, GetSurfaceNormal(hit), parameters.geometry_tangent.get());
    const Vector3f view = -glm::normalize(ray.direction()), v = frame.Local(view);
    const float opacity = Opacity(hit.uv);
    if (opacity < 1.0f && sampler.random_float() >= opacity) {
        result.direction = -view;
        result.pdf = 1.0f - opacity;
        // Null crossings are handled without a cosine by the integrator.
        result.value = Vector3f(result.pdf);
        result.delta = true;
        result.event = BSDFEvent::Null;
        return result;
    }
    if (v.z <= 0.0f)
        return result;
    const ShadingPoint point(parameters, base, coat, v, hit.uv, hit.front_face, CoatTransform(parameters, hit, frame),
                             hit.interior_ior.y);
    float choice = sampler.random_float();
    int lobe = DiffuseLobe;
    while (lobe < LobeCount - 1 && choice >= point.probability[lobe])
        choice -= point.probability[lobe++];
    if (point.probability[lobe] <= 0.0f)
        return result;
    if (lobe == TransmissionLobe && point.layered_glass) {
        result = layered_transmission->Sample(parameters, *this, coat, ray, hit, sampler);
        if (result.event != BSDFEvent::Nonlocal)
            return result;
        result.value *= opacity * point.glass_weight * (1.0f - point.fuzz_e);
        result.pdf *= opacity * point.probability[TransmissionLobe];
        return result;
    }
    if (lobe == SubsurfaceLobe && point.controls.subsurface_volume) {
        result = Subsurface::Sample(hit, point.subsurface_color, point.controls.subsurface_mfp,
                                    point.controls.subsurface_anisotropy, sampler);
        if (result.event != BSDFEvent::Nonlocal)
            return result;
        result.value *= opacity * point.subsurface_weight * point.BaseAttenuation(v);
        result.pdf *= opacity * point.probability[SubsurfaceLobe];
        return result;
    }
    const Vector2f u = sampler.get_2d_sample();
    Vector3f l;
    if (lobe == DiffuseLobe)
        l = SurfaceLobes::CosineSample(u);
    else if (lobe == BaseSpecularLobe)
        l = point.Base().Sample(v, u);
    else if (lobe == CoatLobe)
        l = glm::transpose(point.to_coat) * point.Coat().Sample(point.coat_view, u);
    else if (lobe == FuzzLobe)
        l = glm::transpose(point.to_fuzz) * point.fuzz->Sample(u);
    else if (lobe == SubsurfaceLobe) {
        l = SurfaceLobes::CosineSample(u);
        if (parameters.geometry_thin_walled &&
            sampler.random_float() < 0.5f * (1.0f + point.controls.subsurface_anisotropy))
            l.z = -l.z;
    } else {
        if (parameters.geometry_thin_walled) {
            const auto sampled = point.sheet->Sample(v, u, sampler.random_float());
            if (sampled.pdf <= 0.0f)
                return result;
            l = sampled.direction;
            result.delta = sampled.delta;
        } else {
            const auto sampled = point.glass->Sample(v, u, sampler.random_float());
            if (sampled.pdf <= 0.0f)
                return result;
            l = sampled.direction;
            result.delta = sampled.delta;
        }
    }
    if (lobe < TransmissionLobe && l.z <= 0.0f)
        return BSDFSample{};
    result.direction = frame.World(l);
    if (l.z == 0.0f || !IsScatteringDirectionValid(hit, view, result.direction))
        return BSDFSample{};
    if ((l.z > 0.0f) != GeometricReflection(hit, view, result.direction))
        return BSDFSample{};
    result.delta = result.delta || (lobe == BaseSpecularLobe && point.Base().IsDelta()) ||
                   (lobe == CoatLobe && point.Coat().IsDelta());
    result.value = result.delta ? point.DeltaValue(l, result.pdf) : point.Evaluate(l, result.pdf);
    result.value *= opacity;
    result.pdf *= opacity;
    return result;
}

bool OpenPBR::SupportsTransmission() const
{
    return CanTransmit(parameters) || (parameters.geometry_thin_walled && parameters.subsurface_weight.value > 0.0f) ||
           parameters.geometry_opacity.value < 1.0f || bool(parameters.geometry_opacity.texture);
}

bool OpenPBR::OwnsInteriorMedium() const
{
    return !parameters.geometry_thin_walled && CanTransmit(parameters);
}

float OpenPBRParameters::SpecularWeight(const Vector2f& uv) const
{
    return std::max(0.0f, specular_weight.Evaluate(uv));
}

float OpenPBRParameters::SpecularIOR(const Vector2f& uv) const
{
    return std::max(1e-4f, specular_ior.Evaluate(uv));
}

float OpenPBRParameters::CoatIOR(const Vector2f& uv) const
{
    return std::max(1e-4f, coat_ior.Evaluate(uv));
}

Vector3f OpenPBRParameters::InteriorIOR(const Vector2f& uv) const
{
    const double nd = exterior_ior * SurfaceLobes::ModulatedIOR(SpecularIOR(uv) / exterior_ior, SpecularWeight(uv));
    const double scale = glm::clamp(transmission_dispersion_scale.Evaluate(uv), 0.0f, 1.0f);
    const double abbe = std::max(0.0f, transmission_dispersion_abbe_number.Evaluate(uv));
    if (scale > 0 && abbe == 0)
        throw std::invalid_argument("OpenPBR: mapped Abbe number must be positive when dispersion is enabled");
    Vector3f result;
    for (int channel = 0; channel < 3; ++channel)
        result[channel] = CauchyIOR(nd, scale, abbe, DispersionWavelengths[channel]);
    return result;
}

Vector3f OpenPBR::InteriorIOR(const Vector2f& uv) const
{
    return parameters.InteriorIOR(uv);
}

std::shared_ptr<Medium> OpenPBR::InteriorMedium(const Vector2f& uv) const
{
    if (!parameters.HasVaryingInterior())
        return interior_medium;
    return CreateInteriorMedium(uv);
}

std::shared_ptr<Material> OpenPBR::InMedium(float exterior_ior) const
{
    if (exterior_ior == parameters.exterior_ior)
        return nullptr;
    // Per-thread cache in front of the shared, locked table: paths inside a
    // medium query this on every hit, and the lock was contended.
    struct CachedVariant {
        uint64_t owner = 0;
        float exterior_ior = 0.0f;
        std::shared_ptr<Material> material;
    };
    static thread_local std::array<CachedVariant, 8> cache;
    static thread_local size_t next_slot = 0;
    for (const auto& entry : cache)
        if (entry.owner == variant_cache_id && entry.exterior_ior == exterior_ior)
            return entry.material;

    std::lock_guard<std::mutex> lock(medium_variants_mutex);
    auto remember = [&](std::shared_ptr<Material> material) {
        cache[next_slot++ % cache.size()] = {variant_cache_id, exterior_ior, material};
        return material;
    };
    auto found = medium_variants.find(exterior_ior);
    if (found != medium_variants.end())
        return remember(found->second);
    auto p = parameters;
    p.exterior_ior = exterior_ior;
    auto material = std::make_shared<OpenPBR>(p);
    // Bound retained tables; an in-flight shading point keeps its shared owner.
    if (medium_variants.size() >= 16)
        medium_variants.erase(medium_variants.begin());
    medium_variants.emplace(exterior_ior, material);
    return remember(material);
}

float OpenPBR::Opacity(const Vector2f& uv) const
{
    return glm::clamp(parameters.geometry_opacity.Evaluate(uv), 0.0f, 1.0f);
}

MaterialAov OpenPBR::Aov(const Hit_Payload& hit) const
{
    // Guide features for the denoiser only; a cheap, view-independent
    // approximation of the layered closure, not an energy-exact albedo.
    const auto& p = parameters;
    const Vector2f uv = hit.uv;
    auto unit = [](float x) { return glm::clamp(x, 0.0f, 1.0f); };
    auto color = [](const Vector3f& c) { return glm::clamp(c, Vector3f(0.0f), Vector3f(1.0f)); };

    const float metal = unit(p.base_metalness.Evaluate(uv));
    const float transmission = unit(p.transmission_weight.Evaluate(uv));
    const float subsurface = unit(p.subsurface_weight.Evaluate(uv));
    const float coat = unit(p.coat_weight.Evaluate(uv));
    const float fuzz = unit(p.fuzz_weight.Evaluate(uv));
    const float roughness = unit(p.specular_roughness.Evaluate(uv));
    const Vector3f base = color(p.base_color.Evaluate(uv));

    const Vector3f metal_color = color(base * p.specular_color.Evaluate(uv));
    const Vector3f transmission_color = color(p.transmission_color.Evaluate(uv));
    const Vector3f diffuse_color =
        glm::mix(color(unit(p.base_weight.Evaluate(uv)) * base), color(p.subsurface_color.Evaluate(uv)), subsurface);
    const Vector3f dielectric = glm::mix(diffuse_color, transmission_color, transmission);
    const Vector3f coat_tint = glm::mix(Vector3f(1.0f), color(p.coat_color.Evaluate(uv)), coat);

    MaterialAov aov;
    aov.albedo = glm::mix(glm::mix(dielectric, metal_color, metal) * coat_tint, color(p.fuzz_color.Evaluate(uv)), fuzz);
    if (IsEmit() && glm::compMax(aov.albedo) < 1e-3f) {
        const Vector3f emission = glm::max(Vector3f(0.0f), p.emission_color.Evaluate(uv));
        aov.albedo = glm::compMax(emission) > 0.0f ? emission / glm::compMax(emission) : Vector3f(1.0f);
    }

    // Smooth mirrors and dielectrics: guide with what is seen through them.
    // GGX alpha = roughness^2, so 0.1 corresponds to alpha = 0.01.
    const float specular_fraction = metal + (1.0f - metal) * transmission;
    if (roughness <= 0.1f && specular_fraction >= 0.5f && fuzz < 0.5f) {
        aov.specular = true;
        aov.tint = color((metal * metal_color + (1.0f - metal) * transmission * transmission_color) /
                         specular_fraction * coat_tint);
    }
    return aov;
}

Vector3f OpenPBR::Emit(const Vector2f& uv) const
{
    // Unattenuated emission also provides a conservative light-selection proxy.
    return Opacity(uv) * std::max(0.0f, parameters.emission_luminance.Evaluate(uv)) *
           glm::max(Vector3f(0.0f), parameters.emission_color.Evaluate(uv));
}

Vector3f OpenPBR::Emit(const Ray& ray, const Hit_Payload& hit, float u, float v) const
{
    if (coat_components[0]) {
        const float coverage = glm::clamp(parameters.coat_weight.Evaluate(Vector2f(u, v)), 0.0f, 1.0f);
        return glm::mix(coat_components[0]->Emit(ray, hit, u, v), coat_components[1]->Emit(ray, hit, u, v), coverage);
    }
    if (!hit.front_face && !parameters.geometry_thin_walled)
        return Vector3f(0.0f);
    const auto& p = parameters;
    if (p.coat_weight.value == 0.0f && p.fuzz_weight.value == 0.0f) {
        if (glm::dot(GetSurfaceNormal(hit), -glm::normalize(ray.direction())) <= 0.0f)
            return Vector3f(0.0f);
        return Emit(Vector2f(u, v));
    }
    const ShadingFrame frame(hit, GetSurfaceNormal(hit), p.geometry_tangent.get());
    const Vector3f view = frame.Local(-glm::normalize(ray.direction()));
    if (view.z <= 0.0f)
        return Vector3f(0.0f);
    const Vector3f coat_view = CoatTransform(p, hit, frame) * view;
    float fuzz_e = 0.0f;
    if (p.fuzz_weight.value > 0.0f) {
        const float fuzz_roughness = glm::clamp(p.fuzz_roughness.Evaluate(Vector2f(u, v)), 0.0f, 1.0f);
        const float fuzz_weight = glm::clamp(p.fuzz_weight.Evaluate(Vector2f(u, v)), 0.0f, 1.0f);
        const Vector3f fuzz_view = FuzzTransform(CoatTransform(p, hit, frame), p.coat_weight.value) * view;
        if (fuzz_view.z > 0 && fuzz_weight > 0.0f) {
            const SurfaceLobes::Fuzz fuzz(fuzz_view, fuzz_roughness);
            fuzz_e = fuzz_weight * fuzz.Albedo();
        }
    }
    if (p.coat_weight.value == 0.0f)
        return Emit(Vector2f(u, v)) * (1.0f - fuzz_e);
    ResolvedLobe local_coat_lobe;
    ResolveCoatInto(local_coat_lobe, p, Vector2f(u, v), coat);
    const auto& local_coat = local_coat_lobe.Get();
    const auto coat_albedo = coat_view.z > 0 ? local_coat.Albedo(coat_view) : SurfaceLobes::GGXAlbedo{1, 0, 0};
    const float coat_comp =
        1.0f + local_coat.AverageFresnel() * (1.0f - coat_albedo.reflector) / std::max(coat_albedo.reflector, 1e-6f);
    const float coat_e = glm::clamp(coat_albedo.dielectric * coat_comp, 0.0f, 1.0f);
    const float coat_eta = p.CoatIOR(Vector2f(u, v)) / p.exterior_ior;
    const float cos_t = std::sqrt(std::max(1e-8f, 1.0f - (1.0f - coat_view.z * coat_view.z) / (coat_eta * coat_eta)));
    // One outward pass, unlike the double-pass coat tint of base reflection.
    const Vector3f tint = glm::pow(Reflectance(p.coat_color.Evaluate(Vector2f(u, v))), Vector3f(0.5f / cos_t));
    return Emit(Vector2f(u, v)) * (1.0f - fuzz_e) *
           (1.0f - p.coat_weight.value * coat_e) * glm::mix(Vector3f(1.0f), tint, p.coat_weight.value);
}

std::shared_ptr<Medium> OpenPBR::CreateInteriorMedium(const Vector2f& uv) const
{
    if (parameters.geometry_thin_walled || !CanTransmit(parameters))
        return nullptr;
    if (parameters.transmission_depth == 0.0f)
        return std::make_shared<HomogeneousMedium>(Vector3f(0), Vector3f(0), std::make_shared<HenyeyGreensteinPhase>(0),
                                                   InteriorIOR(uv));
    const Vector3f color =
        glm::max(Reflectance(parameters.transmission_color.Evaluate(uv)), Vector3f(std::numeric_limits<float>::min()));
    const Vector3f scattering =
        Reflectance(parameters.transmission_scatter.Evaluate(uv)) / parameters.transmission_depth;
    Vector3f absorption = -glm::log(color) / parameters.transmission_depth - scattering;
    // OpenPBR shifts all absorption channels equally when any would be negative.
    // Clamping each channel independently would change the specified color ratios.
    absorption -= std::min(0.0f, glm::compMin(absorption));
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(absorption[i]) || !std::isfinite(scattering[i]))
            throw std::invalid_argument("OpenPBR: transmission_depth produces nonfinite volume coefficients");
    // The endpoints are Dirac phase functions; regularize to a finite HG lobe.
    const float g = glm::clamp(parameters.transmission_scatter_anisotropy.Evaluate(uv), -0.999f, 0.999f);
    return std::make_shared<HomogeneousMedium>(scattering, absorption, std::make_shared<HenyeyGreensteinPhase>(g),
                                               InteriorIOR(uv));
}
