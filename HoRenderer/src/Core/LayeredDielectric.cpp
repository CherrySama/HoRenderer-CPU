/*
    Created by Yinghao He on 2026-10-25
*/
#include "LayeredDielectric.hpp"
#include "OpenPBR.hpp"
#include "Hittable.hpp"
#include "Medium.hpp"
#include "Sampler.hpp"

namespace {

SurfaceLobes::SheetSample SampleBoundary(const SurfaceLobes::GGXReflection& distribution,
                                         double eta,
                                         bool inside,
                                         const Vector3f& view,
                                         Sampler& sampler,
                                         float film_weight,
                                         const SurfaceLobes::ThinFilmInterfaceParams* film,
                                         const SampledWavelengths& lambda)
{
    const Vector2f u = sampler.get_2d_sample();
    const float branch = sampler.random_float();
    if (film && film->thickness_um > 0.0 &&
        (film_weight == 1.0f || (film_weight > 0.0f && sampler.random_float() < film_weight))) {
        return SurfaceLobes::SampleFilmInterface(distribution, eta, inside, *film, lambda, view, u, branch);
    }
    const SurfaceLobes::CompensatedDielectric boundary(distribution, eta, inside);
    const auto event = boundary.Sample(view, u, branch);
    return {event.direction, SampledSpectrum(event.value), event.pdf, event.delta};
}

bool Continue(SampledSpectrum& weight, const SampledWavelengths& lambda, int bounce, Sampler& sampler)
{
    const float maximum = weight.ActiveMax(lambda);
    if (!(maximum > 0.0f) || !weight.IsFinite())
        return false;
    if (bounce < 8)
        return true;
    const float survival = std::min(0.95f, maximum);
    if (sampler.random_float() >= survival)
        return false;
    weight /= survival;
    return true;
}

bool Boundary(const OpenPBRParameters& p,
              const Material& material,
              const SurfaceLobes::GGXRoughnessTable& bare,
              const SurfaceLobes::GGXRoughnessTable& covered,
              const SurfaceLobes::GGXRoughnessTable& coat,
              const Hit_Payload& hit,
              Vector3f& direction,
              SampledSpectrum& weight,
              bool& exterior,
              Sampler& sampler)
{
    Hit_Payload base_hit = hit;
    base_hit.normal = material.GetSurfaceNormal(hit);
    Hit_Payload coat_hit = hit;
    coat_hit.normal =
        p.geometry_coat_normal ? Material::MappedNormal(hit, p.geometry_coat_normal.get()) : base_hit.normal;
    const ShadingFrame frame(base_hit, base_hit.front_face ? base_hit.normal : -base_hit.normal,
                             p.geometry_tangent.get());
    const ShadingFrame coat_frame(coat_hit, coat_hit.front_face ? coat_hit.normal : -coat_hit.normal,
                                  p.geometry_coat_tangent ? p.geometry_coat_tangent.get() : p.geometry_tangent.get());
    Vector3f d = frame.Local(direction);
    const bool from_air = hit.front_face;
    if ((d.z < 0.0f) != from_air)
        return false;

    const float r = glm::clamp(p.specular_roughness.Evaluate(hit.uv), 0.0f, 1.0f);
    const float film_weight = glm::clamp(p.thin_film_weight.Evaluate(hit.uv), 0.0f, 1.0f);
    const float film_thickness = p.thin_film_weight.value > 0.0f ? std::max(0.0f, p.thin_film_thickness.Evaluate(hit.uv)) : 0.0f;
    const float film_ior = film_thickness > 0.0f ? std::max(1e-4f, p.thin_film_ior.Evaluate(hit.uv)) : 1.0f;
    const float transport_ior =
        hit.interior_ior > 0.0f ? hit.interior_ior : p.InteriorIOR(hit.uv, hit.lambda.Hero());
    const float coat_ior = p.CoatIOR(hit.uv);

    auto resolve_base = [&](const SurfaceLobes::GGXRoughnessTable& table, float outside) {
        if (!p.HasVaryingBaseOptics() && outside == p.exterior_ior)
            return table.At(r);
        const float d_line_ior = p.InteriorIOR(hit.uv, 587.6f, outside);
        return SurfaceLobes::GGXReflection(r, glm::clamp(p.specular_roughness_anisotropy.Evaluate(hit.uv), 0.0f, 1.0f),
                                           d_line_ior / outside, false);
    };

    const float ext_ior = hit.exterior_ior > 0.0f ? hit.exterior_ior : p.exterior_ior;
    if (sampler.random_float() >= p.coat_weight.value) {
        const auto distribution = resolve_base(bare, ext_ior);
        const double eta = from_air ? double(transport_ior) / ext_ior : double(ext_ior) / transport_ior;
        const SurfaceLobes::ThinFilmInterfaceParams film_params{ext_ior, film_ior, transport_ior, film_thickness};
        const auto event = SampleBoundary(distribution, eta, !from_air, from_air ? -d : d, sampler,
                                          film_weight, film_thickness > 0.0f ? &film_params : nullptr, hit.lambda);
        if (!(event.pdf > 0.0f))
            return false;
        weight *= event.value * (std::abs(event.direction.z) / event.pdf);
        if (from_air && event.direction.z > 0.0f)
            weight *= p.specular_color.EvaluateAlbedo(hit.uv, hit.lambda);
        d = from_air ? event.direction : -event.direction;
        exterior = d.z > 0.0f;
        direction = glm::normalize(frame.World(d));
    } else {
        const auto base_distribution = resolve_base(covered, coat_ior);
        const float coat_r = glm::clamp(p.coat_roughness.Evaluate(hit.uv), 0.0f, 1.0f);
        const auto coat_distribution =
            (p.HasVaryingCoatOptics() || ext_ior != p.exterior_ior)
                ? SurfaceLobes::GGXReflection(coat_r,
                                              glm::clamp(p.coat_roughness_anisotropy.Evaluate(hit.uv), 0.0f, 1.0f),
                                              coat_ior / ext_ior, false)
                : coat.At(coat_r);
        const SampledSpectrum tint = p.coat_color.EvaluateAlbedo(hit.uv, hit.lambda);
        const SurfaceLobes::ThinFilmInterfaceParams film_params{coat_ior, film_ior, transport_ior, film_thickness};
        int region = from_air ? 0 : 2;
        int interface = from_air ? 0 : 1;
        for (int bounce = 0;; ++bounce) {
            const bool above = region == interface;
            const ShadingFrame& local_frame = interface == 0 ? coat_frame : frame;
            d = local_frame.Local(direction);
            if ((d.z < 0.0f) != above)
                return false;
            const double ratio = interface == 0 ? double(coat_ior) / ext_ior : double(transport_ior) / coat_ior;
            const auto event = SampleBoundary(
                interface == 0 ? coat_distribution : base_distribution,
                above ? ratio : 1.0 / ratio,
                !above,
                above ? -d : d,
                sampler,
                film_weight,
                (interface == 1 && film_thickness > 0.0f) ? &film_params : nullptr,
                hit.lambda);
            if (!(event.pdf > 0.0f))
                return false;
            weight *= event.value * (std::abs(event.direction.z) / event.pdf);
            if (interface == 1 && above && event.direction.z > 0.0f)
                weight *= p.specular_color.EvaluateAlbedo(hit.uv, hit.lambda);
            d = above ? event.direction : -event.direction;
            direction = glm::normalize(local_frame.World(d));
            if (event.direction.z < 0.0f)
                region = above ? interface + 1 : interface;
            if (region != 1) {
                exterior = region == 0;
                break;
            }
            const float coat_cosine = coat_frame.Local(direction).z;
            weight *= Pow(tint, 0.5f / std::max(std::abs(coat_cosine), 1e-7f));
            if (!Continue(weight, hit.lambda, bounce, sampler))
                return false;
            interface = coat_cosine < 0.0f ? 1 : 0;
        }
    }
    const Vector3f outward = hit.front_face ? hit.geometric_normal : -hit.geometric_normal;
    return (glm::dot(direction, outward) > 0.0f) == exterior;
}
} // namespace

LayeredDielectric::LayeredDielectric(const OpenPBRParameters& p, std::shared_ptr<Medium> medium)
    : bare(p.HasVaryingBaseOptics() ? 0.0f : p.specular_roughness.value,
           p.specular_roughness_anisotropy.value,
           p.InteriorIOR() / p.exterior_ior,
           !p.HasVaryingBaseOptics() && bool(p.specular_roughness.texture)),
      covered(p.HasVaryingBaseOptics() ? 0.0f : p.specular_roughness.value,
              p.specular_roughness_anisotropy.value,
              p.InteriorIOR() / p.coat_ior.value,
              !p.HasVaryingBaseOptics() && bool(p.specular_roughness.texture)),
      medium(std::move(medium))
{
    for (float wl : {LambdaMin, 587.6f, LambdaMax}) {
        const float eta = p.InteriorIOR(Vector2f(0.0f), wl);
        if (!std::isfinite(eta) || eta <= 0.0f)
            throw std::invalid_argument("OpenPBR: dispersion yields a nonpositive or nonfinite refractive index");
    }
}

BSDFSample LayeredDielectric::Sample(const OpenPBRParameters& p,
                                     const Material& material,
                                     const SurfaceLobes::GGXRoughnessTable& coat,
                                     const Ray& incident,
                                     const Hit_Payload& entry,
                                     Sampler& sampler) const
{
    if (!p.geometry_thin_walled && !entry.scene_transport && !entry.hit_object)
        return {};

    Hit_Payload hit = entry;
    const bool dispersive = p.transmission_dispersion_scale.Evaluate(entry.uv) > 0.0f;
    if (dispersive)
        hit.lambda.TerminateSecondary();
    if (hit.interior_ior <= 0.0f)
        hit.interior_ior = p.InteriorIOR(entry.uv, hit.lambda.Hero());
    if (p.geometry_thin_walled)
        hit.front_face = true;

    SampledSpectrum weight(1.0f);
    Vector3f direction = glm::normalize(incident.direction());
    const SampledSpectrum surface_tint = p.transmission_color.EvaluateAlbedo(entry.uv, hit.lambda);

    for (int bounce = 0;; ++bounce) {
        bool exterior = false;
        const bool from_air = hit.front_face;
        if (!Boundary(p, material, bare, covered, coat, hit, direction, weight, exterior, sampler))
            return {};
        if (entry.scene_transport && !p.geometry_thin_walled) {
            BSDFSample result;
            result.event = BSDFEvent::Nonlocal;
            result.position = entry.p;
            result.geometric_normal = entry.geometric_normal;
            result.direction = direction;
            result.value = weight;
            if (from_air != exterior && p.transmission_depth == 0.0f)
                result.value *= surface_tint;
            result.pdf = 1.0f;
            result.medium_transition = from_air != exterior;
            result.wavelength_dependent = dispersive;
            return result;
        }
        if (p.geometry_thin_walled) {
            if (exterior) {
                BSDFSample result;
                result.event = BSDFEvent::Nonlocal;
                result.position = entry.p;
                result.geometric_normal = entry.geometric_normal;
                result.direction = direction;
                result.value = weight;
                result.pdf = 1.0f;
                result.wavelength_dependent = dispersive;
                return result;
            }
            const Vector3f outward = hit.front_face ? hit.geometric_normal : -hit.geometric_normal;
            weight *= Pow(surface_tint, 1.0f / std::max(std::abs(glm::dot(direction, outward)), 1e-7f));
            hit.front_face = false;
            hit.geometric_normal = outward;
            hit.normal = outward;
        } else {
            if (from_air != exterior && p.transmission_depth == 0.0f)
                weight *= surface_tint;
            if (exterior) {
                BSDFSample result;
                result.event = BSDFEvent::Nonlocal;
                result.position = hit.p;
                result.geometric_normal = hit.geometric_normal;
                result.direction = direction;
                result.value = weight;
                result.pdf = 1.0f;
                result.medium_transition = !entry.front_face;
                result.wavelength_dependent = dispersive;
                return result;
            }
            Ray ray = Ray::SpawnRay(hit.p, direction, hit.geometric_normal);
            for (int scatter = 0;; ++scatter) {
                if (!entry.hit_object->isHit(ray, Vector2f(0.0f, Infinity), hit) || hit.front_face)
                    return {};
                hit.lambda = entry.lambda;
                if (dispersive)
                    hit.lambda.TerminateSecondary();
                MediumSample event;
                if (medium)
                    event = medium->Sample(ray, hit.t, hit.lambda, sampler);
                weight *= event.weight;
                if (!event.scattered) {
                    direction = ray.direction();
                    break;
                }
                const PhaseFunction* phase = medium->GetPhaseFunction();
                float pdf;
                phase->Sample(-ray.direction(), sampler.get_2d_sample(), direction, pdf);
                if (!(pdf > 0.0f))
                    return {};
                weight *= phase->Evaluate(-ray.direction(), direction) / pdf;
                if (!Continue(weight, hit.lambda, scatter, sampler))
                    return {};
                ray = Ray(event.position, glm::normalize(direction));
            }
        }
        if (!Continue(weight, hit.lambda, bounce, sampler))
            return {};
    }
}
