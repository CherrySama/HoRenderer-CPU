/*
    Created by Yinghao He on 2025-06-22
*/
#include "OpenPBR.hpp"
#include "Hittable.hpp"
#include "Sampler.hpp"
#include "Medium.hpp"
#include "Subsurface.hpp"
#include "LayeredDielectric.hpp"
#include <array>
#include <atomic>
#include <limits>
#include <optional>

namespace {

float Pow5(float x)
{
    return x * x * x * x * x;
}

SampledSpectrum Reflectance(const SampledSpectrum& x)
{
    return Clamp(x, 0.0f, 1.0f);
}

Vector3f ReflectanceRGB(const Vector3f& x)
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
    return p.transmission_weight.value > 0.0f && (p.base_metalness.value < 1.0f || bool(p.base_metalness.texture));
}

bool HasFilm(const OpenPBRParameters& p)
{
    return p.thin_film_weight.value > 0.0f && p.thin_film_thickness.value > 0.0f;
}

bool HasCoatMixture(const OpenPBRParameters& p)
{
    return p.coat_weight.value > 0.0f && (p.coat_weight.texture || p.coat_weight.value < 1.0f);
}

struct SurfaceControls {
    float base_weight, metalness, diffuse_roughness, transmission_weight;
    float coat_darkening, fuzz_weight, fuzz_roughness;
    float specular_roughness, subsurface_weight, thin_film_weight;
    float specular_weight, coat_ior;
    SampledSpectrum subsurface_mfp;
    float subsurface_anisotropy;
    bool subsurface_volume;

    SurfaceControls(const OpenPBRParameters& p, const Vector2f& uv, const SampledWavelengths& lambda)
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
          specular_weight(p.SpecularWeight(uv)),
          coat_ior(p.CoatIOR(uv)),
          subsurface_mfp(std::max(0.0f, p.subsurface_radius.Evaluate(uv)) *
                         p.subsurface_radius_scale.EvaluateAlbedo(uv, lambda)),
          subsurface_anisotropy(glm::clamp(p.subsurface_scatter_anisotropy.Evaluate(uv), -1.0f, 1.0f)),
          subsurface_volume(!p.geometry_thin_walled && subsurface_mfp.ActiveMax(lambda) > 0.0f)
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
    if (!std::isfinite(p.exterior_ior) || p.exterior_ior <= 0)
        throw std::invalid_argument("OpenPBR: IOR must be finite and positive");
    for (const auto* color :
         {&p.base_color, &p.specular_color, &p.coat_color, &p.fuzz_color, &p.transmission_color, &p.subsurface_color})
        for (int c = 0; c < 3; ++c)
            unit(color->value[c], "color");

    for (float wl : {LambdaMin, 587.6f, LambdaMax}) {
        const float eta = p.InteriorIOR(Vector2f(0.0f), wl);
        if (!std::isfinite(eta) || eta <= 0.0f)
            throw std::invalid_argument("OpenPBR: dispersion yields a nonpositive or nonfinite refractive index");
    }

    Spectra::Init();
    p.base_color.Precompute(false);
    p.specular_color.Precompute(false);
    p.coat_color.Precompute(false);
    p.fuzz_color.Precompute(false);
    p.transmission_color.Precompute(false);
    p.subsurface_color.Precompute(false);
    p.subsurface_radius_scale.Precompute(false);
    p.transmission_scatter.Precompute(false);
    p.emission_color.Precompute(true);
    return p;
}

float BaseRoughness(float r, float c, float coat_weight)
{
    const float broadened = std::pow(std::min(1.0f, r * r * r * r + 2.0f * c * c * c * c), 0.25f);
    return glm::mix(r, broadened, coat_weight);
}

float BaseIOR(const OpenPBRParameters& p, const Vector2f& uv = Vector2f(0), float exterior_ior_override = 0.0f)
{
    const float ext = exterior_ior_override > 0.0f ? exterior_ior_override : p.exterior_ior;
    const float specular_ior = p.SpecularIOR(uv), coat_ior = p.CoatIOR(uv);
    const float ratio = specular_ior / coat_ior;
    const float eta = glm::mix(specular_ior / ext, std::max(ratio, 1.0f / ratio), p.coat_weight.value);
    return SurfaceLobes::ModulatedIOR(eta, p.SpecularWeight(uv));
}

struct ResolvedLobe {
    std::optional<SurfaceLobes::GGXReflection> owned;
    const SurfaceLobes::GGXReflection* ptr = nullptr;
    const SurfaceLobes::GGXReflection& Get() const { return *ptr; }
    explicit operator bool() const { return ptr != nullptr; }
};

void ResolveBaseInto(ResolvedLobe& out,
                     const OpenPBRParameters& p,
                     const Vector2f& uv,
                     const SurfaceLobes::GGXRoughnessTable& table,
                     float exterior_ior,
                     const SurfaceLobes::GGXReflection* ext_cached = nullptr)
{
    if (!p.HasVaryingBaseOptics() && exterior_ior == p.exterior_ior) {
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
    if (ext_cached) {
        out.ptr = ext_cached;
        return;
    }
    const float r = BaseRoughness(glm::clamp(p.specular_roughness.Evaluate(uv), 0.0f, 1.0f),
                                  glm::clamp(p.coat_roughness.Evaluate(uv), 0.0f, 1.0f), p.coat_weight.value);
    out.owned.emplace(r, glm::clamp(p.specular_roughness_anisotropy.Evaluate(uv), 0.0f, 1.0f),
                      BaseIOR(p, uv, exterior_ior), false);
    out.ptr = &*out.owned;
}

void ResolveCoatInto(ResolvedLobe& out,
                     const OpenPBRParameters& p,
                     const Vector2f& uv,
                     const SurfaceLobes::GGXRoughnessTable& table,
                     float exterior_ior,
                     const SurfaceLobes::GGXReflection* ext_cached = nullptr)
{
    if (!p.HasVaryingCoatOptics() && exterior_ior == p.exterior_ior) {
        if (const auto* constant = table.Constant()) {
            out.ptr = constant;
            return;
        }
        const float r = glm::clamp(p.coat_roughness.Evaluate(uv), 0.0f, 1.0f);
        out.owned.emplace(table.At(r));
        out.ptr = &*out.owned;
        return;
    }
    if (ext_cached) {
        out.ptr = ext_cached;
        return;
    }
    const float r = glm::clamp(p.coat_roughness.Evaluate(uv), 0.0f, 1.0f);
    out.owned.emplace(r, glm::clamp(p.coat_roughness_anisotropy.Evaluate(uv), 0.0f, 1.0f),
                      p.CoatIOR(uv) / exterior_ior, false);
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

struct ShadingPoint {
    const OpenPBRParameters& p;
    SampledWavelengths lambda;
    const SurfaceControls controls;
    ResolvedLobe base_lobe;
    ResolvedLobe coat_lobe;
    Vector3f v;
    SampledSpectrum color{0.0f}, metal_f0{0.0f}, metal_comp{1.0f}, fuzz_color{0.0f}, coat_color{1.0f}, darkening{1.0f};
    glm::mat3 to_coat;
    Vector3f coat_view;
    glm::mat3 to_fuzz{1};
    Vector3f fuzz_view{0};
    std::optional<SurfaceLobes::Fuzz> fuzz;
    std::optional<SurfaceLobes::CompensatedDielectric> glass;
    std::optional<SurfaceLobes::ThinDielectric> sheet;
    SampledSpectrum transmission_tint{1.0f};
    SampledSpectrum specular_tint{1.0f}, edge_coefficient{0.0f};
    float opaque_dielectric_weight = 0.0f, glass_weight = 0.0f;
    float dielectric_comp = 1.0f, coat_comp = 1.0f, coat_e = 0.0f, fuzz_e = 0.0f;
    SampledSpectrum diffuse_weight{0.0f}, subsurface_weight{0.0f}, dielectric_factor{1.0f};
    SampledSpectrum film_metal_comp{1.0f};
    SampledSpectrum subsurface_color{0.0f};
    bool has_coat = false, has_fuzz = false, has_metal = false, has_opaque = false, has_subsurface = false;
    bool has_film = false, layered_glass = false, dispersive = false;
    double film_exterior = 1.0, film_ior = 1.4, film_substrate = 1.5, film_thickness = 0.0;
    float exterior_ior = 1.0f;
    float coat_reflection_weight = 0.0f;
    std::array<float, LobeCount> probability{};

    const SurfaceLobes::GGXReflection& Base() const { return base_lobe.Get(); }
    const SurfaceLobes::GGXReflection& Coat() const { return coat_lobe.Get(); }

    ShadingPoint(const OpenPBRParameters& p,
                 const SurfaceLobes::GGXRoughnessTable& base_table,
                 const SurfaceLobes::GGXRoughnessTable& coat_table,
                 const Vector3f& v,
                 const Vector2f& uv,
                 bool front_face,
                 const SampledWavelengths& in_lambda,
                 const glm::mat3& to_coat = glm::mat3(1),
                 float frozen_interior_ior = 0.0f,
                 float in_exterior_ior = 0.0f,
                 const SurfaceLobes::GGXReflection* ext_base_cached = nullptr,
                 const SurfaceLobes::GGXReflection* ext_coat_cached = nullptr)
        : p(p),
          lambda(in_lambda),
          controls(p, uv, lambda),
          v(v),
          to_coat(to_coat),
          coat_view(to_coat * v),
          exterior_ior(in_exterior_ior > 0.0f ? in_exterior_ior : p.exterior_ior)
    {
        opaque_dielectric_weight = (1.0f - controls.metalness) * (1.0f - controls.transmission_weight);
        glass_weight = (1.0f - controls.metalness) * controls.transmission_weight;
        has_coat = p.coat_weight.value > 0.0f;
        has_fuzz = controls.fuzz_weight > 0.0f;
        has_metal = controls.metalness > 0.0f;
        has_opaque = opaque_dielectric_weight > 0.0f;
        has_subsurface = has_opaque && controls.subsurface_weight > 0.0f;
        film_thickness = p.thin_film_weight.value > 0.0f ? std::max(0.0f, p.thin_film_thickness.Evaluate(uv)) : 0.0f;
        has_film = controls.thin_film_weight > 0.0f && film_thickness > 0.0f;
        dispersive = glass_weight > 0.0f && p.transmission_dispersion_scale.Evaluate(uv) > 0.0f;
        if (dispersive)
            lambda.TerminateSecondary();
        layered_glass = (has_coat || HasFilm(p)) && glass_weight > 0.0f;
        coat_reflection_weight = p.coat_weight.value * (layered_glass ? 1.0f - glass_weight : 1.0f);

        ResolveBaseInto(base_lobe, p, uv, base_table, exterior_ior, ext_base_cached);
        const auto& base = Base();

        if (has_coat)
            ResolveCoatInto(coat_lobe, p, uv, coat_table, exterior_ior, ext_coat_cached);

        if (has_fuzz) {
            to_fuzz = FuzzTransform(to_coat, p.coat_weight.value);
            fuzz_view = to_fuzz * v;
            fuzz.emplace(fuzz_view, controls.fuzz_roughness);
            fuzz_color = p.fuzz_color.EvaluateAlbedo(uv, lambda);
            fuzz_e = fuzz_view.z > 0.0f ? controls.fuzz_weight * fuzz->Albedo() : 0.0f;
        }

        specular_tint = (!front_face && !p.geometry_thin_walled) ? SampledSpectrum(1.0f)
                                                                 : p.specular_color.EvaluateAlbedo(uv, lambda);

        if (has_opaque || has_metal) {
            color = p.base_color.EvaluateAlbedo(uv, lambda);
            if (has_subsurface)
                subsurface_color = p.subsurface_color.EvaluateAlbedo(uv, lambda);
        }

        if (has_film) {
            film_exterior = glm::mix(exterior_ior, controls.coat_ior, p.coat_weight.value);
            film_substrate =
                film_exterior * SurfaceLobes::ModulatedIOR(p.SpecularIOR(uv) / film_exterior, controls.specular_weight);
            film_ior = std::max(1e-4f, p.thin_film_ior.Evaluate(uv));
        }

        if (has_coat) {
            coat_color = p.coat_color.EvaluateAlbedo(uv, lambda);
            const auto& coat = Coat();
            const auto coat_albedo = coat_view.z > 0.0f ? coat.Albedo(coat_view) : SurfaceLobes::GGXAlbedo{1, 0, 0};
            coat_comp =
                1.0f + coat.AverageFresnel() * (1.0f - coat_albedo.reflector) / std::max(coat_albedo.reflector, 1e-6f);
            coat_e = glm::clamp(coat_albedo.dielectric * coat_comp, 0.0f, 1.0f);
        }

        SampledSpectrum dielectric_energy(0.0f);
        SampledSpectrum metal_e(0.0f);
        if (has_opaque || has_metal) {
            const auto base_albedo = base.Albedo(v);
            const float missing = (1.0f - base_albedo.reflector) / std::max(base_albedo.reflector, 1e-6f);
            dielectric_comp = 1.0f + base.AverageFresnel() * missing;
            const float dielectric_e = glm::clamp(base_albedo.dielectric * dielectric_comp, 0.0f, 1.0f);
            dielectric_factor = SampledSpectrum(dielectric_comp);
            dielectric_energy = SampledSpectrum(dielectric_e);
            if (has_metal) {
                metal_f0 = controls.base_weight * color;
                constexpr float edge_cosine = 1.0f / 7.0f;
                const float edge_schlick = Pow5(1.0f - edge_cosine);
                edge_coefficient = (metal_f0 + (SampledSpectrum(1.0f) - metal_f0) * edge_schlick) *
                                   (SampledSpectrum(1.0f) - specular_tint) /
                                   (edge_cosine * edge_schlick * (1.0f - edge_cosine));
                const SampledSpectrum metal_average =
                    Reflectance(metal_f0 + (SampledSpectrum(1.0f) - metal_f0) / 21.0f - edge_coefficient / 126.0f);
                metal_comp = SampledSpectrum(1.0f) + metal_average * missing;
                metal_e = ClampZero(metal_f0 * (base_albedo.reflector - base_albedo.grazing) +
                                    SampledSpectrum(base_albedo.grazing) -
                                    edge_coefficient * base.EdgeTintAlbedo(v)) *
                          metal_comp * std::min(controls.specular_weight, 1.0f);
            }
            if (has_film) {
                const SampledSpectrum f_d_v = SurfaceLobes::EvaluateThinFilmDielectric(
                    v.z, lambda, film_thickness, film_exterior, film_ior, film_substrate);
                const SampledSpectrum f_d_avg =
                    0.5f * (SurfaceLobes::EvaluateThinFilmDielectric(0.5, lambda, film_thickness, film_exterior,
                                                                     film_ior, film_substrate) +
                            SurfaceLobes::EvaluateThinFilmDielectric(0.8660254, lambda, film_thickness, film_exterior,
                                                                     film_ior, film_substrate));
                dielectric_factor = SampledSpectrum(1.0f) + f_d_avg * missing;
                dielectric_energy = Lerp(dielectric_energy,
                                         Reflectance(f_d_v * base_albedo.reflector * dielectric_factor),
                                         controls.thin_film_weight);
                if (has_metal) {
                    const SampledSpectrum f_m_v = SurfaceLobes::EvaluateThinFilmConductor(
                        v.z, lambda, film_thickness, film_exterior, film_ior, metal_f0, specular_tint);
                    const SampledSpectrum f_m_avg =
                        0.5f * (SurfaceLobes::EvaluateThinFilmConductor(0.5, lambda, film_thickness, film_exterior,
                                                                        film_ior, metal_f0, specular_tint) +
                                SurfaceLobes::EvaluateThinFilmConductor(0.8660254, lambda, film_thickness,
                                                                        film_exterior, film_ior, metal_f0,
                                                                        specular_tint));
                    film_metal_comp = SampledSpectrum(1.0f) + f_m_avg * missing;
                    metal_e = Lerp(metal_e,
                                   f_m_v * (base_albedo.reflector * std::min(controls.specular_weight, 1.0f)) *
                                       film_metal_comp,
                                   controls.thin_film_weight);
                }
            }
            diffuse_weight = opaque_dielectric_weight * (SampledSpectrum(1.0f) - dielectric_energy) *
                             controls.base_weight * (1.0f - controls.subsurface_weight);
            subsurface_weight =
                opaque_dielectric_weight * (SampledSpectrum(1.0f) - dielectric_energy) * controls.subsurface_weight;
        }

        if (has_coat && (has_opaque || has_metal) && controls.coat_darkening > 0.0f) {
            const auto& coat = Coat();
            const float coat_eta = controls.coat_ior / exterior_ior;
            const float kr = 1.0f - (1.0f - coat.AverageFresnel()) / (coat_eta * coat_eta);
            const float ks = coat_view.z > 0.0f ? coat.Fresnel(coat_view.z) : 0.0f;
            const float rd = glm::mix(1.0f, controls.specular_roughness, base.Fresnel(v.z));
            const float rb = glm::mix(rd, controls.specular_roughness, controls.metalness);
            const float k = glm::mix(ks, kr, rb);
            const SampledSpectrum opaque_estimate =
                Lerp(controls.base_weight * color, subsurface_color, controls.subsurface_weight);
            const SampledSpectrum base_estimate =
                Lerp(opaque_estimate, metal_f0 * std::min(controls.specular_weight, 1.0f), controls.metalness);
            const SampledSpectrum d = (1.0f - k) / Max(SampledSpectrum(1.0f) - base_estimate * k, SampledSpectrum(1e-6f));
            darkening = Lerp(SampledSpectrum(1.0f), d, p.coat_weight.value * controls.coat_darkening);
        }

        const SampledSpectrum attenuation = BaseAttenuation(v);
        if (has_opaque && controls.base_weight > 0.0f && controls.subsurface_weight < 1.0f)
            probability[DiffuseLobe] =
                (attenuation * diffuse_weight * SurfaceLobes::EONAlbedo(v.z, controls.diffuse_roughness, color))
                    .ActiveMax(lambda);
        if (has_opaque || has_metal) {
            probability[BaseSpecularLobe] =
                (attenuation *
                 (opaque_dielectric_weight * specular_tint * dielectric_energy + controls.metalness * metal_e))
                    .ActiveMax(lambda);
            if (controls.metalness * controls.specular_weight > 0.0f)
                probability[BaseSpecularLobe] = std::max(
                    probability[BaseSpecularLobe], 1e-4f * controls.metalness * std::min(controls.specular_weight, 1.0f));
        }
        probability[CoatLobe] = (1.0f - fuzz_e) * coat_reflection_weight * coat_e;
        probability[FuzzLobe] = fuzz_e * fuzz_color.ActiveMax(lambda);
        if (glass_weight > 0.0f) {
            transmission_tint = p.transmission_depth == 0.0f ? p.transmission_color.EvaluateAlbedo(uv, lambda)
                                                             : SampledSpectrum(1.0f);
            if (p.geometry_thin_walled) {
                const float thin_ior = dispersive ? p.InteriorIOR(uv, lambda.Hero(), exterior_ior)
                                                  : BaseIOR(p, uv, exterior_ior) * exterior_ior;
                sheet.emplace(base, thin_ior / exterior_ior, p.transmission_color.EvaluateAlbedo(uv, lambda), lambda);
                const auto weights = sheet->Weights(v.z);
                probability[TransmissionLobe] =
                    glass_weight * (specular_tint * weights.reflection + weights.transmission).ActiveMax(lambda);
            } else {
                const float active_ior = frozen_interior_ior > 0.0f
                    ? frozen_interior_ior
                    : (dispersive ? p.InteriorIOR(uv, lambda.Hero(), exterior_ior) : 0.0f);
                const double base_eta = active_ior > 0.0f ? double(active_ior) / exterior_ior
                                                          : double(BaseIOR(p, uv, exterior_ior));
                glass.emplace(base, front_face ? base_eta : 1.0 / base_eta, !front_face);
                const float glass_fresnel = glass->Fresnel(v.z);
                probability[TransmissionLobe] =
                    glass_weight * (glass_fresnel + (1.0f - glass_fresnel) * transmission_tint.ActiveMax(lambda) /
                                                        (glass->Eta() * glass->Eta()));
            }
            if (layered_glass)
                probability[TransmissionLobe] = glass_weight;
            probability[TransmissionLobe] *= 1.0f - fuzz_e;
        }
        if (has_subsurface) {
            probability[SubsurfaceLobe] = (attenuation * subsurface_weight * subsurface_color).ActiveMax(lambda);
            if (controls.subsurface_volume)
                probability[SubsurfaceLobe] =
                    std::max(probability[SubsurfaceLobe], 0.05f * (attenuation * subsurface_weight).ActiveMax(lambda));
        }
        float sum = 0.0f;
        for (float weight : probability)
            sum += weight;
        if (sum > 0.0f)
            for (float& weight : probability)
                weight /= sum;
    }

    SampledSpectrum BaseAttenuation(const Vector3f& l) const
    {
        if (!has_coat)
            return SampledSpectrum(1.0f - fuzz_e);
        const float eta = controls.coat_ior / exterior_ior;
        const float eta2 = eta * eta;
        const float lc = (to_coat * l).z;
        const float cv = std::sqrt(std::max(1e-8f, 1.0f - (1.0f - coat_view.z * coat_view.z) / eta2));
        const float cl = std::sqrt(std::max(1e-8f, 1.0f - (1.0f - lc * lc) / eta2));
        const SampledSpectrum absorption = Pow(coat_color, 0.5f / cv + 0.5f / cl);
        return (1.0f - fuzz_e) * (1.0f - p.coat_weight.value * coat_e) * darkening *
               Lerp(SampledSpectrum(1.0f), absorption, p.coat_weight.value);
    }

    SampledSpectrum BaseFresnel(float cosine) const
    {
        const auto& base = Base();
        SampledSpectrum bare(0.0f);
        if (has_opaque)
            bare += opaque_dielectric_weight * specular_tint * (base.Fresnel(cosine) * dielectric_comp);
        if (has_metal) {
            const float schlick = Pow5(1.0f - cosine);
            const SampledSpectrum fm = Reflectance(metal_f0 + (SampledSpectrum(1.0f) - metal_f0) * schlick -
                                                   edge_coefficient * (cosine * schlick * (1.0f - cosine)));
            bare += controls.metalness * std::min(controls.specular_weight, 1.0f) * fm * metal_comp;
        }
        if (!has_film)
            return bare;
        SampledSpectrum covered(0.0f);
        if (has_opaque) {
            const SampledSpectrum f_d = SurfaceLobes::EvaluateThinFilmDielectric(
                cosine, lambda, film_thickness, film_exterior, film_ior, film_substrate);
            covered += opaque_dielectric_weight * specular_tint * f_d * dielectric_factor;
        }
        if (has_metal) {
            const SampledSpectrum f_m = SurfaceLobes::EvaluateThinFilmConductor(
                cosine, lambda, film_thickness, film_exterior, film_ior, metal_f0, specular_tint);
            covered += controls.metalness * std::min(controls.specular_weight, 1.0f) * f_m * film_metal_comp;
        }
        return Lerp(bare, covered, controls.thin_film_weight);
    }

    SampledSpectrum Evaluate(const Vector3f& l, float& pdf) const
    {
        pdf = 0.0f;
        if (l.z == 0.0f)
            return SampledSpectrum(0.0f);
        float glass_pdf = 0.0f;
        SampledSpectrum glass_value(0.0f);
        if (glass_weight > 0.0f && !layered_glass) {
            if (p.geometry_thin_walled)
                glass_value = sheet->Evaluate(v, l, glass_pdf);
            else
                glass_value = glass->Evaluate(v, l, glass_pdf) * (l.z < 0.0f ? transmission_tint : SampledSpectrum(1.0f));
        }
        pdf = probability[TransmissionLobe] * glass_pdf;
        SampledSpectrum local_subsurface(0.0f);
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
        SampledSpectrum substrate(0.0f);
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
        SampledSpectrum total = local_subsurface + (1.0f - fuzz_e) * specular_tint * (glass_weight * glass_value);
        if (has_opaque || has_metal)
            total += BaseAttenuation(l) * substrate;
        if (has_coat && coat_reflection_weight > 0.0f) {
            const auto& coat = Coat();
            const Vector3f coat_light = to_coat * l;
            if (coat_view.z > 0.0f && coat_light.z > 0.0f) {
                const float coat_vh = glm::clamp(glm::dot(coat_view, glm::normalize(coat_view + coat_light)), 0.0f, 1.0f);
                pdf += probability[CoatLobe] * coat.Pdf(coat_view, coat_light);
                total += SampledSpectrum((1.0f - fuzz_e) * coat_reflection_weight * coat_comp * coat.Fresnel(coat_vh) *
                                         coat.Evaluate(coat_view, coat_light) * coat_light.z / l.z);
            }
        }
        if (has_fuzz && fuzz_view.z > 0.0f) {
            const float fuzz_pdf = fuzz->Pdf(to_fuzz * l);
            pdf += probability[FuzzLobe] * fuzz_pdf;
            total += fuzz_e * fuzz_color * (fuzz_pdf / l.z);
        }
        return total;
    }

    bool IsSimpleOpaqueDielectric() const
    {
        return !has_coat && !has_fuzz && !has_metal && !has_film && glass_weight == 0.0f && !has_subsurface;
    }

    SampledSpectrum EvaluateOpaqueDielectricAtWavelengths(const Vector3f& l,
                                                          const Vector2f& uv,
                                                          bool front_face,
                                                          const SampledWavelengths& photon_lambda) const
    {
        if (l.z <= 0.0f)
            return SampledSpectrum(0.0f);
        SampledSpectrum substrate(0.0f);
        if (controls.base_weight > 0.0f) {
            const SampledSpectrum ph_color = p.base_color.EvaluateAlbedo(uv, photon_lambda);
            substrate += diffuse_weight * SurfaceLobes::EON(v, l, controls.diffuse_roughness, ph_color);
        }
        if (has_opaque && controls.specular_weight > 0.0f) {
            const float vh = glm::clamp(glm::dot(v, glm::normalize(v + l)), 0.0f, 1.0f);
            const auto& base = Base();
            const SampledSpectrum ph_spec_tint = (!front_face && !p.geometry_thin_walled)
                ? SampledSpectrum(1.0f)
                : p.specular_color.EvaluateAlbedo(uv, photon_lambda);
            substrate += (opaque_dielectric_weight * ph_spec_tint * (base.Fresnel(vh) * dielectric_comp)) *
                         base.Evaluate(v, l);
        }
        return substrate;
    }

    SampledSpectrum DeltaValue(const Vector3f& l, float& mass) const
    {
        SampledSpectrum value(0.0f);
        mass = 0.0f;
        if (l.z == 0.0f)
            return value;
        const bool base_direction = glm::length2(l - Vector3f(-v.x, -v.y, v.z)) < 1e-12f;
        if (glass_weight > 0.0f && !layered_glass && p.geometry_thin_walled && sheet->IsDelta()) {
            const auto weights = sheet->Weights(v.z);
            const float pr = weights.ReflectionProbability(lambda);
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
                return (1.0f - fuzz_e) * glass_weight * transmission_tint *
                       ((1.0f - f) / (std::abs(l.z) * glass->Eta() * glass->Eta()));
            }
            if (base_direction) {
                mass += probability[TransmissionLobe] * f;
                value += (1.0f - fuzz_e) * specular_tint * (glass_weight * f);
            }
        }
        if ((has_opaque || has_metal) && Base().IsDelta() && base_direction) {
            value += BaseAttenuation(l) * BaseFresnel(v.z);
            mass += probability[BaseSpecularLobe];
        }
        if (has_coat) {
            const auto& coat = Coat();
            const Vector3f cl = to_coat * l;
            if (coat.IsDelta() && coat_view.z > 0.0f &&
                glm::length2(cl - Vector3f(-coat_view.x, -coat_view.y, coat_view.z)) < 1e-12f) {
                value += SampledSpectrum((1.0f - fuzz_e) * coat_reflection_weight * coat.Fresnel(coat_view.z));
                mass += probability[CoatLobe];
            }
        }
        return value / l.z;
    }
};

struct OpenPBRVertexState {
    const OpenPBR* mat = nullptr;
    const OpenPBRParameters* params = nullptr;
    const SurfaceLobes::GGXRoughnessTable* base_table = nullptr;
    const SurfaceLobes::GGXRoughnessTable* coat_table = nullptr;
    const LayeredDielectric* layered_transmission = nullptr;
    Ray ray;
    Hit_Payload hit;
    ShadingFrame frame;
    Vector3f view{0.0f};
    Vector3f v{0.0f};
    float opacity = 1.0f;
    bool is_coat_mixture = false;
    std::optional<ShadingPoint> point;

    OpenPBRVertexState(const OpenPBR* mat,
                       const OpenPBRParameters& params,
                       const SurfaceLobes::GGXRoughnessTable& base_table,
                       const SurfaceLobes::GGXRoughnessTable& coat_table,
                       const SurfaceLobes::GGXReflection* ext_base_cached,
                       const SurfaceLobes::GGXReflection* ext_coat_cached,
                       const LayeredDielectric* layered_transmission,
                       bool is_coat_mixture,
                       const Ray& ray,
                       const Hit_Payload& hit,
                       TransportContext& ctx)
        : mat(mat),
          params(&params),
          base_table(&base_table),
          coat_table(&coat_table),
          layered_transmission(layered_transmission),
          ray(ray),
          hit(hit),
          frame(hit, mat->GetSurfaceNormal(hit), params.geometry_tangent.get()),
          view(-glm::normalize(ray.direction())),
          v(frame.Local(view)),
          opacity(mat->Opacity(hit.uv)),
          is_coat_mixture(is_coat_mixture)
    {
        if (ctx.lambda)
            this->hit.lambda = *ctx.lambda;
        const float ext_ior = ctx.exterior_ior > 0.0f ? ctx.exterior_ior : hit.exterior_ior;
        if (ext_ior > 0.0f)
            this->hit.exterior_ior = ext_ior;
        if (!is_coat_mixture && v.z > 0.0f) {
            point.emplace(params, base_table, coat_table, v, hit.uv, hit.front_face, this->hit.lambda,
                          CoatTransform(params, hit, frame), hit.interior_ior, this->hit.exterior_ior,
                          ext_base_cached, ext_coat_cached);
            if (point->dispersive && ctx.lambda) {
                ctx.lambda->TerminateSecondary();
                this->hit.lambda = *ctx.lambda;
            }
        }
    }

    SampledSpectrum Evaluate(const Vector3f& direction, float& pdf) const
    {
        if (is_coat_mixture)
            return mat->Evaluate(ray, hit, direction, pdf);
        pdf = 0.0f;
        if (!point)
            return SampledSpectrum(0.0f);
        const Vector3f l = frame.Local(direction);
        if (l.z == 0.0f || !mat->IsScatteringDirectionValid(hit, view, direction))
            return SampledSpectrum(0.0f);
        if ((l.z > 0.0f) != GeometricReflection(hit, view, direction))
            return SampledSpectrum(0.0f);
        const SampledSpectrum value = point->Evaluate(l, pdf);
        pdf *= opacity;
        return value * opacity;
    }

    SampledSpectrum EvaluateAtWavelengths(const Vector3f& direction,
                                          const SampledWavelengths& photon_lambda,
                                          float& pdf) const
    {
        if (!is_coat_mixture && point && point->IsSimpleOpaqueDielectric()) {
            pdf = 0.0f;
            const Vector3f l = frame.Local(direction);
            if (l.z <= 0.0f || !mat->IsScatteringDirectionValid(hit, view, direction))
                return SampledSpectrum(0.0f);
            if (!GeometricReflection(hit, view, direction))
                return SampledSpectrum(0.0f);
            return point->EvaluateOpaqueDielectricAtWavelengths(l, hit.uv, hit.front_face, photon_lambda) * opacity;
        }
        Hit_Payload eval_hit = hit;
        eval_hit.lambda = photon_lambda;
        return mat->Evaluate(ray, eval_hit, direction, pdf);
    }

    BSDFSample Sample(Sampler& sampler) const
    {
        if (is_coat_mixture)
            return mat->Sample(ray, hit, sampler);
        BSDFSample result;
        if (opacity < 1.0f && sampler.random_float() >= opacity) {
            result.direction = -view;
            result.pdf = 1.0f - opacity;
            result.value = SampledSpectrum(result.pdf);
            result.delta = true;
            result.event = BSDFEvent::Null;
            return result;
        }
        if (!point)
            return result;

        const ShadingPoint& pt = *point;
        result.wavelength_dependent = pt.dispersive;

        float choice = sampler.random_float();
        int lobe = DiffuseLobe;
        while (lobe < LobeCount - 1 && choice >= pt.probability[lobe])
            choice -= pt.probability[lobe++];
        if (pt.probability[lobe] <= 0.0f)
            return BSDFSample{};

        if (lobe == TransmissionLobe && pt.layered_glass) {
            result = layered_transmission->Sample(*params, *mat, *coat_table, ray, hit, sampler);
            if (result.event != BSDFEvent::Nonlocal)
                return BSDFSample{};
            result.value *= opacity * pt.glass_weight * (1.0f - pt.fuzz_e);
            result.pdf *= opacity * pt.probability[TransmissionLobe];
            return result;
        }
        if (lobe == SubsurfaceLobe && pt.controls.subsurface_volume) {
            result = Subsurface::Sample(hit, pt.subsurface_color, pt.controls.subsurface_mfp,
                                        pt.controls.subsurface_anisotropy, sampler);
            if (result.event != BSDFEvent::Nonlocal)
                return BSDFSample{};
            result.value *= opacity * pt.subsurface_weight * pt.BaseAttenuation(v);
            result.pdf *= opacity * pt.probability[SubsurfaceLobe];
            return result;
        }

        const Vector2f u = sampler.get_2d_sample();
        Vector3f l;
        if (lobe == DiffuseLobe)
            l = SurfaceLobes::CosineSample(u);
        else if (lobe == BaseSpecularLobe)
            l = pt.Base().Sample(v, u);
        else if (lobe == CoatLobe)
            l = glm::transpose(pt.to_coat) * pt.Coat().Sample(pt.coat_view, u);
        else if (lobe == FuzzLobe)
            l = glm::transpose(pt.to_fuzz) * pt.fuzz->Sample(u);
        else if (lobe == SubsurfaceLobe) {
            l = SurfaceLobes::CosineSample(u);
            if (params->geometry_thin_walled &&
                sampler.random_float() < 0.5f * (1.0f + pt.controls.subsurface_anisotropy))
                l.z = -l.z;
        } else {
            if (params->geometry_thin_walled) {
                const auto sampled = pt.sheet->Sample(v, u, sampler.random_float());
                if (sampled.pdf <= 0.0f)
                    return BSDFSample{};
                l = sampled.direction;
                result.delta = sampled.delta;
            } else {
                const auto sampled = pt.glass->Sample(v, u, sampler.random_float());
                if (sampled.pdf <= 0.0f)
                    return BSDFSample{};
                l = sampled.direction;
                result.delta = sampled.delta;
            }
        }
        if (lobe < TransmissionLobe && l.z <= 0.0f)
            return BSDFSample{};
        result.direction = frame.World(l);
        if (l.z == 0.0f || !mat->IsScatteringDirectionValid(hit, view, result.direction))
            return BSDFSample{};
        if ((l.z > 0.0f) != GeometricReflection(hit, view, result.direction))
            return BSDFSample{};
        result.delta = result.delta || (lobe == BaseSpecularLobe && pt.Base().IsDelta()) ||
                       (lobe == CoatLobe && pt.Coat().IsDelta());
        result.value = result.delta ? pt.DeltaValue(l, result.pdf) : pt.Evaluate(l, result.pdf);
        result.value *= opacity;
        result.pdf *= opacity;
        return result;
    }
};

const VertexBSDF::Ops kOpenPBRVertexOps{
    [](void* p) { static_cast<OpenPBRVertexState*>(p)->~OpenPBRVertexState(); },
    [](void* dst, void* src) { new (dst) OpenPBRVertexState(std::move(*static_cast<OpenPBRVertexState*>(src))); },
    [](const void* p, const Vector3f& d, float& pdf) {
        return static_cast<const OpenPBRVertexState*>(p)->Evaluate(d, pdf);
    },
    [](const void* p, const Vector3f& d, const SampledWavelengths& wl, float& pdf) {
        return static_cast<const OpenPBRVertexState*>(p)->EvaluateAtWavelengths(d, wl, pdf);
    },
    [](const void* p, Sampler& s) { return static_cast<const OpenPBRVertexState*>(p)->Sample(s); },
};

} // namespace

OpenPBR::OpenPBR(const OpenPBRParameters& input)
    : parameters(Validate(input)),
      base((HasCoatMixture(parameters) || parameters.HasVaryingBaseOptics())
               ? 0.0f
               : BaseRoughness(parameters.specular_roughness.value, parameters.coat_roughness.value,
                               parameters.coat_weight.value),
           parameters.specular_roughness_anisotropy.value, BaseIOR(parameters),
           !HasCoatMixture(parameters) && !parameters.HasVaryingBaseOptics() &&
               (bool(parameters.specular_roughness.texture) ||
                (parameters.coat_weight.value > 0.0f && bool(parameters.coat_roughness.texture)))),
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
    if (CanTransmit(parameters) && (parameters.coat_weight.value > 0.0f || HasFilm(parameters)))
        layered_transmission = std::make_shared<LayeredDielectric>(parameters, interior_medium);
}

const SurfaceLobes::GGXReflection* OpenPBR::CachedExteriorBase(float exterior_ior) const
{
    if (exterior_ior <= 0.0f || exterior_ior == parameters.exterior_ior || !base.Constant())
        return nullptr;
    const float r = BaseRoughness(parameters.specular_roughness.value, parameters.coat_roughness.value,
                                  parameters.coat_weight.value);
    if (r == 0.0f)
        return nullptr;
    if (const auto* ptr = cached_ext_base.load(std::memory_order_acquire))
        return cached_ext_base_ior == exterior_ior ? ptr : nullptr;
    std::lock_guard<std::mutex> lock(ext_lobe_mutex);
    if (const auto* ptr = cached_ext_base.load(std::memory_order_relaxed))
        return cached_ext_base_ior == exterior_ior ? ptr : nullptr;
    owned_ext_base = std::make_unique<SurfaceLobes::GGXReflection>(
        r, parameters.specular_roughness_anisotropy.value, BaseIOR(parameters, Vector2f(0.0f), exterior_ior), true);
    cached_ext_base_ior = exterior_ior;
    const auto* ptr = owned_ext_base.get();
    cached_ext_base.store(ptr, std::memory_order_release);
    return ptr;
}

const SurfaceLobes::GGXReflection* OpenPBR::CachedExteriorCoat(float exterior_ior) const
{
    if (exterior_ior <= 0.0f || exterior_ior == parameters.exterior_ior || parameters.coat_weight.value <= 0.0f ||
        !coat.Constant() || parameters.coat_roughness.value == 0.0f)
        return nullptr;
    if (const auto* ptr = cached_ext_coat.load(std::memory_order_acquire))
        return cached_ext_coat_ior == exterior_ior ? ptr : nullptr;
    std::lock_guard<std::mutex> lock(ext_lobe_mutex);
    if (const auto* ptr = cached_ext_coat.load(std::memory_order_relaxed))
        return cached_ext_coat_ior == exterior_ior ? ptr : nullptr;
    owned_ext_coat = std::make_unique<SurfaceLobes::GGXReflection>(
        parameters.coat_roughness.value, parameters.coat_roughness_anisotropy.value,
        parameters.coat_ior.value / exterior_ior, true);
    cached_ext_coat_ior = exterior_ior;
    const auto* ptr = owned_ext_coat.get();
    cached_ext_coat.store(ptr, std::memory_order_release);
    return ptr;
}

VertexBSDF OpenPBR::GetBSDF(const Ray& ray, const Hit_Payload& hit, TransportContext& ctx) const
{
    const float ext_ior = ctx.exterior_ior > 0.0f ? ctx.exterior_ior : hit.exterior_ior;
    VertexBSDF bsdf;
    bsdf.Emplace<OpenPBRVertexState>(&kOpenPBRVertexOps, this, parameters, base, coat,
                                     CachedExteriorBase(ext_ior), CachedExteriorCoat(ext_ior),
                                     layered_transmission.get(), bool(coat_components[0]), ray, hit, ctx);
    return bsdf;
}

SampledSpectrum OpenPBR::Evaluate(const Ray& ray, const Hit_Payload& hit, const Vector3f& direction, float& pdf) const
{
    if (coat_components[0]) {
        const float coverage = glm::clamp(parameters.coat_weight.Evaluate(hit.uv), 0.0f, 1.0f);
        float a = 0.0f, b = 0.0f;
        const auto bare = coat_components[0]->Evaluate(ray, hit, direction, a);
        const auto covered = coat_components[1]->Evaluate(ray, hit, direction, b);
        pdf = glm::mix(a, b, coverage);
        return Lerp(bare, covered, coverage);
    }
    pdf = 0.0f;
    const ShadingFrame frame(hit, GetSurfaceNormal(hit), parameters.geometry_tangent.get());
    const Vector3f view = -glm::normalize(ray.direction());
    const Vector3f v = frame.Local(view), l = frame.Local(direction);
    if (v.z <= 0.0f || l.z == 0.0f || !IsScatteringDirectionValid(hit, view, direction))
        return SampledSpectrum(0.0f);
    if ((l.z > 0.0f) != GeometricReflection(hit, view, direction))
        return SampledSpectrum(0.0f);
    const SampledSpectrum value = ShadingPoint(parameters, base, coat, v, hit.uv, hit.front_face, hit.lambda,
                                               CoatTransform(parameters, hit, frame), hit.interior_ior, hit.exterior_ior,
                                               CachedExteriorBase(hit.exterior_ior), CachedExteriorCoat(hit.exterior_ior))
                                      .Evaluate(l, pdf);
    const float opacity = Opacity(hit.uv);
    pdf *= opacity;
    return value * opacity;
}

SampledSpectrum OpenPBR::EvaluateDelta(const Ray& ray, const Hit_Payload& hit, const Vector3f& direction, float& pdf) const
{
    pdf = 0.0f;
    const ShadingFrame frame(hit, GetSurfaceNormal(hit), parameters.geometry_tangent.get());
    const auto view = -glm::normalize(ray.direction());
    const auto v = frame.Local(view), l = frame.Local(direction);
    if (v.z <= 0.0f || l.z == 0.0f || !IsScatteringDirectionValid(hit, view, direction))
        return SampledSpectrum(0.0f);
    if ((l.z > 0.0f) != GeometricReflection(hit, view, direction))
        return SampledSpectrum(0.0f);
    const auto value = ShadingPoint(parameters, base, coat, v, hit.uv, hit.front_face, hit.lambda,
                                    CoatTransform(parameters, hit, frame), hit.interior_ior, hit.exterior_ior,
                                    CachedExteriorBase(hit.exterior_ior), CachedExteriorCoat(hit.exterior_ior))
                           .DeltaValue(l, pdf);
    const float opacity = Opacity(hit.uv);
    pdf *= opacity;
    return value * opacity;
}

BSDFSample OpenPBR::Sample(const Ray& ray, const Hit_Payload& hit, Sampler& sampler) const
{
    if (coat_components[0]) {
        const float coverage = glm::clamp(parameters.coat_weight.Evaluate(hit.uv), 0.0f, 1.0f);
        const int selected = coverage == 1.0f || (coverage > 0.0f && sampler.random_float() < coverage) ? 1 : 0;
        auto result = coat_components[selected]->Sample(ray, hit, sampler);
        if (result.pdf <= 0.0f || result.event == BSDFEvent::Null)
            return result;
        const float q = selected ? coverage : 1.0f - coverage;
        if (result.event == BSDFEvent::Nonlocal) {
            result.value *= q;
            result.pdf *= q;
        } else {
            float other_pdf = 0.0f;
            const auto& other = *coat_components[1 - selected];
            Hit_Payload eval_hit = hit;
            if (result.wavelength_dependent)
                eval_hit.lambda.TerminateSecondary();
            const auto value = result.delta ? other.EvaluateDelta(ray, eval_hit, result.direction, other_pdf)
                                            : other.Evaluate(ray, eval_hit, result.direction, other_pdf);
            result.value = q * result.value + (1.0f - q) * value;
            result.pdf = q * result.pdf + (1.0f - q) * other_pdf;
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
        result.value = SampledSpectrum(result.pdf);
        result.delta = true;
        result.event = BSDFEvent::Null;
        return result;
    }
    if (v.z <= 0.0f)
        return result;

    const ShadingPoint point(parameters, base, coat, v, hit.uv, hit.front_face, hit.lambda,
                             CoatTransform(parameters, hit, frame), hit.interior_ior, hit.exterior_ior,
                             CachedExteriorBase(hit.exterior_ior), CachedExteriorCoat(hit.exterior_ior));
    result.wavelength_dependent = point.dispersive;

    float choice = sampler.random_float();
    int lobe = DiffuseLobe;
    while (lobe < LobeCount - 1 && choice >= point.probability[lobe])
        choice -= point.probability[lobe++];
    if (point.probability[lobe] <= 0.0f)
        return BSDFSample{};

    if (lobe == TransmissionLobe && point.layered_glass) {
        result = layered_transmission->Sample(parameters, *this, coat, ray, hit, sampler);
        if (result.event != BSDFEvent::Nonlocal)
            return BSDFSample{};
        result.value *= opacity * point.glass_weight * (1.0f - point.fuzz_e);
        result.pdf *= opacity * point.probability[TransmissionLobe];
        return result;
    }
    if (lobe == SubsurfaceLobe && point.controls.subsurface_volume) {
        result = Subsurface::Sample(hit, point.subsurface_color, point.controls.subsurface_mfp,
                                    point.controls.subsurface_anisotropy, sampler);
        if (result.event != BSDFEvent::Nonlocal)
            return BSDFSample{};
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
                return BSDFSample{};
            l = sampled.direction;
            result.delta = sampled.delta;
        } else {
            const auto sampled = point.glass->Sample(v, u, sampler.random_float());
            if (sampled.pdf <= 0.0f)
                return BSDFSample{};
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

bool OpenPBR::IsDispersive(const Vector2f& uv) const
{
    if (!CanTransmit(parameters) || parameters.transmission_dispersion_scale.value <= 0.0f)
        return false;
    const float metal = glm::clamp(parameters.base_metalness.Evaluate(uv), 0.0f, 1.0f);
    const float trans = glm::clamp(parameters.transmission_weight.Evaluate(uv), 0.0f, 1.0f);
    return (1.0f - metal) * trans > 0.0f && parameters.transmission_dispersion_scale.Evaluate(uv) > 0.0f;
}

bool OpenPBR::IsPureSpecular(const Vector2f& uv) const
{
    const auto& p = parameters;
    if (glm::clamp(p.fuzz_weight.Evaluate(uv), 0.0f, 1.0f) > 0.0f)
        return false;
    if (glm::clamp(p.coat_weight.Evaluate(uv), 0.0f, 1.0f) > 0.0f &&
        glm::clamp(p.coat_roughness.Evaluate(uv), 0.0f, 1.0f) > 0.0f)
        return false;
    if (glm::clamp(p.specular_roughness.Evaluate(uv), 0.0f, 1.0f) > 0.0f)
        return false;
    const float metal = glm::clamp(p.base_metalness.Evaluate(uv), 0.0f, 1.0f);
    const float trans = glm::clamp(p.transmission_weight.Evaluate(uv), 0.0f, 1.0f);
    const float opaque_dielectric = (1.0f - metal) * (1.0f - trans);
    return opaque_dielectric <= 1e-5f;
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

float OpenPBRParameters::InteriorIOR(const Vector2f& uv, float wavelength_nm, float exterior_ior_override) const
{
    const double ext = exterior_ior_override > 0.0f ? exterior_ior_override : exterior_ior;
    const double nd = ext * SurfaceLobes::ModulatedIOR(SpecularIOR(uv) / ext, SpecularWeight(uv));
    const double scale = glm::clamp(transmission_dispersion_scale.Evaluate(uv), 0.0f, 1.0f);
    const double abbe = std::max(0.0f, transmission_dispersion_abbe_number.Evaluate(uv));
    if (scale > 0.0 && abbe == 0.0)
        throw std::invalid_argument("OpenPBR: mapped Abbe number must be positive when dispersion is enabled");
    return CauchyIOR(nd, scale, abbe, wavelength_nm);
}

float OpenPBR::InteriorIOR(const Vector2f& uv, float wavelength_nm) const
{
    return parameters.InteriorIOR(uv, wavelength_nm);
}

std::shared_ptr<Medium> OpenPBR::InteriorMedium(const Vector2f& uv) const
{
    if (!parameters.HasVaryingInterior())
        return interior_medium;
    return CreateInteriorMedium(uv);
}

float OpenPBR::Opacity(const Vector2f& uv) const
{
    return glm::clamp(parameters.geometry_opacity.Evaluate(uv), 0.0f, 1.0f);
}

MaterialAov OpenPBR::Aov(const Hit_Payload& hit) const
{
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
    const Vector3f base_rgb = color(p.base_color.Evaluate(uv));

    const Vector3f metal_color = color(base_rgb * p.specular_color.Evaluate(uv));
    const Vector3f transmission_color = color(p.transmission_color.Evaluate(uv));
    const Vector3f diffuse_color =
        glm::mix(color(unit(p.base_weight.Evaluate(uv)) * base_rgb), color(p.subsurface_color.Evaluate(uv)), subsurface);
    const Vector3f dielectric = glm::mix(diffuse_color, transmission_color, transmission);
    const Vector3f coat_tint = glm::mix(Vector3f(1.0f), color(p.coat_color.Evaluate(uv)), coat);

    MaterialAov aov;
    aov.albedo = glm::mix(glm::mix(dielectric, metal_color, metal) * coat_tint, color(p.fuzz_color.Evaluate(uv)), fuzz);
    if (IsEmit() && glm::compMax(aov.albedo) < 1e-3f) {
        const Vector3f emission = glm::max(Vector3f(0.0f), p.emission_color.Evaluate(uv));
        aov.albedo = glm::compMax(emission) > 0.0f ? emission / glm::compMax(emission) : Vector3f(1.0f);
    }

    const float specular_fraction = metal + (1.0f - metal) * transmission;
    if (roughness <= 0.1f && specular_fraction >= 0.5f && fuzz < 0.5f) {
        aov.specular = true;
        aov.tint = color((metal * metal_color + (1.0f - metal) * transmission * transmission_color) /
                         specular_fraction * coat_tint);
    }
    return aov;
}

Vector3f OpenPBR::EmitRGB(const Vector2f& uv) const
{
    return Opacity(uv) * std::max(0.0f, parameters.emission_luminance.Evaluate(uv)) *
           glm::max(Vector3f(0.0f), parameters.emission_color.Evaluate(uv));
}

SampledSpectrum OpenPBR::Emit(const Vector2f& uv, const SampledWavelengths& lambda) const
{
    return Opacity(uv) * std::max(0.0f, parameters.emission_luminance.Evaluate(uv)) *
           parameters.emission_color.EvaluateIlluminant(uv, lambda);
}

SampledSpectrum OpenPBR::Emit(const Ray& ray, const Hit_Payload& hit, float u, float v) const
{
    if (coat_components[0]) {
        const float coverage = glm::clamp(parameters.coat_weight.Evaluate(Vector2f(u, v)), 0.0f, 1.0f);
        return Lerp(coat_components[0]->Emit(ray, hit, u, v), coat_components[1]->Emit(ray, hit, u, v), coverage);
    }
    if (!hit.front_face && !parameters.geometry_thin_walled)
        return SampledSpectrum(0.0f);
    const auto& p = parameters;
    const Vector2f uv(u, v);
    if (p.coat_weight.value == 0.0f && p.fuzz_weight.value == 0.0f) {
        if (glm::dot(GetSurfaceNormal(hit), -glm::normalize(ray.direction())) <= 0.0f)
            return SampledSpectrum(0.0f);
        return Emit(uv, hit.lambda);
    }
    const ShadingFrame frame(hit, GetSurfaceNormal(hit), p.geometry_tangent.get());
    const Vector3f view = frame.Local(-glm::normalize(ray.direction()));
    if (view.z <= 0.0f)
        return SampledSpectrum(0.0f);
    const Vector3f coat_view = CoatTransform(p, hit, frame) * view;
    float fuzz_e = 0.0f;
    if (p.fuzz_weight.value > 0.0f) {
        const float fuzz_roughness = glm::clamp(p.fuzz_roughness.Evaluate(uv), 0.0f, 1.0f);
        const float fuzz_weight = glm::clamp(p.fuzz_weight.Evaluate(uv), 0.0f, 1.0f);
        const Vector3f fuzz_view = FuzzTransform(CoatTransform(p, hit, frame), p.coat_weight.value) * view;
        if (fuzz_view.z > 0.0f && fuzz_weight > 0.0f) {
            const SurfaceLobes::Fuzz fuzz(fuzz_view, fuzz_roughness);
            fuzz_e = fuzz_weight * fuzz.Albedo();
        }
    }
    if (p.coat_weight.value == 0.0f)
        return Emit(uv, hit.lambda) * (1.0f - fuzz_e);
    const float ext_ior = hit.exterior_ior > 0.0f ? hit.exterior_ior : p.exterior_ior;
    ResolvedLobe local_coat_lobe;
    ResolveCoatInto(local_coat_lobe, p, uv, coat, ext_ior);
    const auto& local_coat = local_coat_lobe.Get();
    const auto coat_albedo = coat_view.z > 0.0f ? local_coat.Albedo(coat_view) : SurfaceLobes::GGXAlbedo{1, 0, 0};
    const float coat_comp =
        1.0f + local_coat.AverageFresnel() * (1.0f - coat_albedo.reflector) / std::max(coat_albedo.reflector, 1e-6f);
    const float coat_e = glm::clamp(coat_albedo.dielectric * coat_comp, 0.0f, 1.0f);
    const float coat_eta = p.CoatIOR(uv) / ext_ior;
    const float cos_t = std::sqrt(std::max(1e-8f, 1.0f - (1.0f - coat_view.z * coat_view.z) / (coat_eta * coat_eta)));
    const SampledSpectrum tint = Pow(p.coat_color.EvaluateAlbedo(uv, hit.lambda), 0.5f / cos_t);
    return Emit(uv, hit.lambda) * ((1.0f - fuzz_e) * (1.0f - p.coat_weight.value * coat_e)) *
           Lerp(SampledSpectrum(1.0f), tint, p.coat_weight.value);
}

std::shared_ptr<Medium> OpenPBR::CreateInteriorMedium(const Vector2f& uv) const
{
    if (parameters.geometry_thin_walled || !CanTransmit(parameters))
        return nullptr;
    const float nd = parameters.exterior_ior *
                     SurfaceLobes::ModulatedIOR(parameters.SpecularIOR(uv) / parameters.exterior_ior,
                                                parameters.SpecularWeight(uv));
    const float disp_scale = glm::clamp(parameters.transmission_dispersion_scale.Evaluate(uv), 0.0f, 1.0f);
    const float abbe = std::max(0.0f, parameters.transmission_dispersion_abbe_number.Evaluate(uv));
    if (disp_scale > 0.0f && abbe == 0.0f)
        throw std::invalid_argument("OpenPBR: mapped Abbe number must be positive when dispersion is enabled");

    if (parameters.transmission_depth == 0.0f)
        return std::make_shared<HomogeneousMedium>(Vector3f(0.0f), Vector3f(0.0f),
                                                   std::make_shared<HenyeyGreensteinPhase>(0.0f),
                                                   nd, disp_scale, abbe);

    const Vector3f color =
        glm::max(ReflectanceRGB(parameters.transmission_color.Evaluate(uv)), Vector3f(std::numeric_limits<float>::min()));
    const Vector3f scattering =
        ReflectanceRGB(parameters.transmission_scatter.Evaluate(uv)) / parameters.transmission_depth;
    Vector3f absorption = -glm::log(color) / parameters.transmission_depth - scattering;
    absorption -= std::min(0.0f, glm::compMin(absorption));
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(absorption[i]) || !std::isfinite(scattering[i]))
            throw std::invalid_argument("OpenPBR: transmission_depth produces nonfinite volume coefficients");
    const float g = glm::clamp(parameters.transmission_scatter_anisotropy.Evaluate(uv), -0.999f, 0.999f);
    return std::make_shared<HomogeneousMedium>(scattering, absorption, std::make_shared<HenyeyGreensteinPhase>(g),
                                               nd, disp_scale, abbe);
}
