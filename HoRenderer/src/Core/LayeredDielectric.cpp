/*
    Created by Yinghao He on 2026-10-25
*/
#include "LayeredDielectric.hpp"
#include "OpenPBR.hpp"
#include "Hittable.hpp"
#include "Medium.hpp"
#include "Sampler.hpp"
#include "FilmFresnel.hpp"

namespace {
std::shared_ptr<const ThinFilm::Fresnel> InterfaceFilm(const OpenPBRParameters& p, float exterior, int channel,
                                                       const Vector2f& uv = Vector2f(0), bool point = false,
                                                       float frozen_ior = 0)
{
    if (p.HasVaryingBaseOptics() && !point)
        return nullptr;
    const float thickness = point ? std::max(0.0f, p.thin_film_thickness.Evaluate(uv)) : p.thin_film_thickness.value;
    if (p.thin_film_weight.value == 0 || thickness == 0)
        return nullptr;
    if (point)
        return ThinFilm::Fresnel::ForPoint(exterior, frozen_ior > 0 ? frozen_ior : p.InteriorIOR(uv)[channel],
                                           std::max(1e-4f, p.thin_film_ior.Evaluate(uv)), thickness,
                                           glm::clamp(p.base_weight.Evaluate(uv), 0.0f, 1.0f) *
                                               glm::clamp(p.base_color.Evaluate(uv), Vector3f(0), Vector3f(1)),
                                           glm::clamp(p.specular_color.Evaluate(uv), Vector3f(0), Vector3f(1)));
    return std::make_shared<ThinFilm::Fresnel>(exterior, p.InteriorIOR()[channel], p.thin_film_ior.value,
                                               p.thin_film_thickness.value, 1, p.base_color.value * p.base_weight.value,
                                               p.specular_color.value);
}

SurfaceLobes::SheetSample SampleBoundary(const SurfaceLobes::GGXReflection& distribution, double eta, bool inside,
                                         const Vector3f& view, Sampler& sampler, float film_weight)
{
    const Vector2f u = sampler.get_2d_sample();
    const float branch = sampler.random_float();
    if (distribution.HasFilm() && (film_weight == 1 || (film_weight > 0 && sampler.random_float() < film_weight)))
        return SurfaceLobes::SampleFilmInterface(distribution, eta, inside, view, u, branch);
    const SurfaceLobes::CompensatedDielectric boundary(distribution, eta, inside);
    const auto event = boundary.Sample(view, u, branch);
    return {event.direction, Vector3f(event.value), event.pdf, event.delta};
}

bool Continue(Vector3f& weight, int bounce, Sampler& sampler)
{
    const float maximum = glm::compMax(weight);
    if (!(maximum > 0.0f) || !std::isfinite(maximum))
        return false;
    if (bounce < 8)
        return true;
    const float survival = std::min(0.95f, maximum);
    if (sampler.random_float() >= survival)
        return false;
    weight /= survival;
    return true;
}

// Returns the outgoing direction and whether it is in the exterior (air).
// Every interface contributes f*cos/pdf, including the radiance eta^2 factor;
// the IOR factors telescope across the full coating/base path.
bool Boundary(const OpenPBRParameters& p, const Material& material, const SurfaceLobes::GGXRoughnessTable& bare,
              const SurfaceLobes::GGXRoughnessTable& covered, const SurfaceLobes::GGXRoughnessTable& coat,
              const Hit_Payload& hit, Vector3f& direction, Vector3f& weight, bool& exterior, Sampler& sampler,
              int channel)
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
    const float transport_ior =
        hit.interior_ior[channel] > 0 ? hit.interior_ior[channel] : p.InteriorIOR(hit.uv)[channel];
    const float coat_ior = p.CoatIOR(hit.uv);
    auto resolve_base = [&](const SurfaceLobes::GGXRoughnessTable& table, float outside) {
        if (!p.HasVaryingBaseOptics())
            return table.At(r);
        return SurfaceLobes::GGXReflection(r, glm::clamp(p.specular_roughness_anisotropy.Evaluate(hit.uv), 0.0f, 1.0f),
                                           transport_ior / outside,
                                           InterfaceFilm(p, outside, channel, hit.uv, true, transport_ior), false);
    };
    if (sampler.random_float() >= p.coat_weight.value) {
        const auto distribution = resolve_base(bare, p.exterior_ior);
        const double eta = from_air ? transport_ior / p.exterior_ior : double(p.exterior_ior) / transport_ior;
        const auto event = SampleBoundary(distribution, eta, !from_air, from_air ? -d : d, sampler, film_weight);
        if (!(event.pdf > 0.0f))
            return false;
        weight *= event.value * std::abs(event.direction.z) / event.pdf;
        if (from_air && event.direction.z > 0.0f)
            weight *= glm::clamp(p.specular_color.Evaluate(hit.uv), Vector3f(0), Vector3f(1));
        d = from_air ? event.direction : -event.direction;
        exterior = d.z > 0.0f;
        direction = glm::normalize(frame.World(d));
    } else {
        const auto base_distribution = resolve_base(covered, coat_ior);
        const float coat_r = glm::clamp(p.coat_roughness.Evaluate(hit.uv), 0.0f, 1.0f);
        const auto coat_distribution =
            p.HasVaryingCoatOptics()
                ? SurfaceLobes::GGXReflection(coat_r,
                                              glm::clamp(p.coat_roughness_anisotropy.Evaluate(hit.uv), 0.0f, 1.0f),
                                              coat_ior / p.exterior_ior, nullptr, false)
                : coat.At(coat_r);
        const Vector3f tint = glm::clamp(p.coat_color.Evaluate(hit.uv), Vector3f(0), Vector3f(1));
        int region = from_air ? 0 : 2;
        int interface = from_air ? 0 : 1;
        for (int bounce = 0;; ++bounce) {
            const bool above = region == interface;
            const ShadingFrame& local_frame = interface == 0 ? coat_frame : frame;
            d = local_frame.Local(direction);
            if ((d.z < 0) != above)
                return false;
            const double ratio = interface == 0 ? coat_ior / p.exterior_ior : double(transport_ior) / coat_ior;
            const auto event =
                SampleBoundary(interface == 0 ? coat_distribution : base_distribution, above ? ratio : 1.0 / ratio,
                               !above, above ? -d : d, sampler, film_weight);
            if (!(event.pdf > 0.0f))
                return false;
            weight *= event.value * std::abs(event.direction.z) / event.pdf;
            if (interface == 1 && above && event.direction.z > 0.0f)
                weight *= glm::clamp(p.specular_color.Evaluate(hit.uv), Vector3f(0), Vector3f(1));
            d = above ? event.direction : -event.direction;
            direction = glm::normalize(local_frame.World(d));
            if (event.direction.z < 0.0f)
                region = above ? interface + 1 : interface;
            if (region != 1) {
                exterior = region == 0;
                break;
            }
            // coat_color is two passes at normal incidence, hence one half here.
            const float coat_cosine = coat_frame.Local(direction).z;
            weight *= glm::pow(tint, Vector3f(0.5f / std::max(std::abs(coat_cosine), 1e-7f)));
            if (!Continue(weight, bounce, sampler))
                return false;
            interface = coat_cosine < 0.0f ? 1 : 0;
        }
    }
    const Vector3f outward = hit.front_face ? hit.geometric_normal : -hit.geometric_normal;
    return (glm::dot(direction, outward) > 0.0f) == exterior;
}
}

LayeredDielectric::LayeredDielectric(const OpenPBRParameters& p, std::shared_ptr<Medium> medium)
    : medium(std::move(medium))
{
    const int count = p.transmission_dispersion_scale.value > 0 ? 3 : 1;
    bare.reserve(count);
    covered.reserve(count);
    for (int i = 0; i < count; ++i) {
        const float eta = p.InteriorIOR()[i];
        if (!std::isfinite(eta) || eta <= 0)
            throw std::invalid_argument("OpenPBR: dispersion yields a nonpositive or nonfinite refractive index");
        const bool varying = p.HasVaryingBaseOptics();
        bare.emplace_back(varying ? 0 : p.specular_roughness.value, p.specular_roughness_anisotropy.value,
                          eta / p.exterior_ior, !varying && bool(p.specular_roughness.texture),
                          InterfaceFilm(p, p.exterior_ior, i));
        covered.emplace_back(varying ? 0 : p.specular_roughness.value, p.specular_roughness_anisotropy.value,
                             eta / p.coat_ior.value, !varying && bool(p.specular_roughness.texture),
                             InterfaceFilm(p, p.coat_ior.value, i));
    }
}

BSDFSample LayeredDielectric::Sample(const OpenPBRParameters& p, const Material& material,
                                     const SurfaceLobes::GGXRoughnessTable& coat, const Ray& incident,
                                     const Hit_Payload& entry, Sampler& sampler) const
{
    if (!p.geometry_thin_walled && !entry.scene_transport && !entry.hit_object)
        return {};
    Vector3f weight(1.0f), direction = glm::normalize(incident.direction());
    const int channel =
        bare.size() == 1
            ? 0
            : (entry.transport_channel >= 0 ? entry.transport_channel : std::min(int(sampler.random_float() * 3), 2));
    if (bare.size() > 1 && entry.transport_channel < 0) {
        weight = Vector3f(0);
        weight[channel] = 3;
    }
    Hit_Payload hit = entry;
    if (glm::compMax(entry.interior_ior) <= 0)
        hit.interior_ior = p.InteriorIOR(entry.uv);
    // A thin sheet is entered from its exterior on either side. The payload's
    // face-forward normal already points towards the incident ray.
    if (p.geometry_thin_walled)
        hit.front_face = true;
    const Vector3f surface_tint = glm::clamp(p.transmission_color.Evaluate(entry.uv), Vector3f(0), Vector3f(1));
    for (int bounce = 0;; ++bounce) {
        bool exterior = false;
        const bool from_air = hit.front_face;
        if (!Boundary(p, material, bare[channel], covered[channel], coat, hit, direction, weight, exterior, sampler,
                      channel))
            return {};
        if (entry.scene_transport && !p.geometry_thin_walled) {
            // Only the zero-thickness coating is integrated here. Return the
            // real base/exterior segment to the scene, including internal lights
            // and objects; the integrator manages its medium and nesting stack.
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
            result.transport_channel = bare.size() > 1 ? channel : entry.transport_channel;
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
                result.transport_channel = bare.size() > 1 ? channel : entry.transport_channel;
                return result;
            }
            // Traverse the zero-thickness base to its opposite face, including
            // its one-pass absorption. Reverse the outward normal at that face.
            const Vector3f outward = hit.front_face ? hit.geometric_normal : -hit.geometric_normal;
            weight *= glm::pow(surface_tint, Vector3f(1.0f / std::max(std::abs(glm::dot(direction, outward)), 1e-7f)));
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
                return result;
            }
            Ray ray = Ray::SpawnRay(hit.p, direction, hit.geometric_normal);
            for (int scatter = 0;; ++scatter) {
                if (!entry.hit_object->isHit(ray, Vector2f(0, Infinity), hit) || hit.front_face)
                    return {};
                MediumSample event;
                if (medium)
                    event = medium->Sample(ray, hit.t, sampler);
                weight *= event.weight;
                if (!event.scattered) {
                    direction = ray.direction();
                    break;
                }
                const auto phase = medium->GetPhaseFunction();
                float pdf;
                phase->Sample(-ray.direction(), sampler.get_2d_sample(), direction, pdf);
                if (!(pdf > 0))
                    return {};
                weight *= phase->Evaluate(-ray.direction(), direction) / pdf;
                if (!Continue(weight, scatter, sampler))
                    return {};
                ray = Ray(event.position, glm::normalize(direction));
            }
        }
        if (!Continue(weight, bounce, sampler))
            return {};
    }
}
