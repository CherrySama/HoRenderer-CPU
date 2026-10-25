/*
    Created by Yinghao He on 2025-06-22
*/
#include "Subsurface.hpp"
#include "Hittable.hpp"
#include "Medium.hpp"
#include "Sampler.hpp"
#include "SurfaceLobes.hpp"

namespace Subsurface {
Vector3f SingleScatteringAlbedo(const Vector3f& color, float anisotropy)
{
    Vector3f result;
    const double g = std::clamp(double(anisotropy), -0.999, 0.999);
    for (int i = 0; i < 3; ++i) {
        const double c = std::clamp(double(color[i]), 0.0, 1.0);
        // Solve .139*s^2 - (1.139 + 1.17*C)*s + (1-C) = 0.
        // Rationalization avoids cancellation near white, and preserves endpoints.
        const double b = 1.139 + 1.17 * c;
        const double s = 2.0 * (1.0 - c) / (b + std::sqrt(b * b - 0.556 * (1.0 - c)));
        result[i] = float(std::clamp((1.0 - s * s) / (1.0 - g * s * s), 0.0, 1.0));
    }
    return result;
}

namespace {
Vector3f CosineDirection(const Vector3f& normal, Sampler& sampler)
{
    const Vector3f x = glm::normalize(glm::cross(
        std::abs(normal.z) < 0.999f ? Vector3f(0, 0, 1) : Vector3f(0, 1, 0), normal));
    const Vector3f y = glm::cross(normal, x);
    const Vector3f local = SurfaceLobes::CosineSample(sampler.get_2d_sample());
    return x * local.x + y * local.y + normal * local.z;
}
}

BSDFSample Sample(const Hit_Payload& entry, const Vector3f& color,
                  const Vector3f& mean_free_path, float anisotropy, Sampler& sampler)
{
    if (!entry.hit_object || !entry.front_face) return {};
    const float g = glm::clamp(anisotropy, -0.999f, 0.999f);
    // Match the fit's index-matched diffuse boundary instead of mixing it with
    // an unrelated Fresnel/TIR boundary. Primary specular is handled by OpenPBR.
    const Vector3f alpha = SingleScatteringAlbedo(color, g);
    const Vector3f extinction = 1.0f / glm::max(mean_free_path, Vector3f(1e-6f));
    auto phase = std::make_shared<HenyeyGreensteinPhase>(g);
    const HomogeneousMedium medium(alpha * extinction, (Vector3f(1.0f) - alpha) * extinction, phase);
    const Vector3f inward = CosineDirection(-entry.geometric_normal, sampler);
    const float offset = std::min(Epsilon, glm::compMin(glm::max(mean_free_path, Vector3f(1e-6f))) * 1e-3f);
    Ray ray(Ray::OffsetRayOrigin(entry.p, Vector3f(offset), entry.geometric_normal, inward), inward);
    Vector3f weight(1.0f);
    for (int bounce = 0; ; ++bounce) {
        Hit_Payload exit;
        if (!entry.hit_object->isHit(ray, Vector2f(0.0f, Infinity), exit) || exit.front_face)
            return {}; // Open/inconsistently wound objects cannot bound this walk.
        const auto event = medium.Sample(ray, exit.t, sampler);
        weight *= event.weight;
        const float maximum = glm::compMax(weight);
        if (!(maximum > 0.0f) || !std::isfinite(maximum)) return {};
        if (!event.scattered) {
            BSDFSample result;
            result.event = BSDFEvent::Nonlocal;
            result.position = exit.p;
            result.geometric_normal = -exit.geometric_normal;
            result.direction = CosineDirection(result.geometric_normal, sampler);
            result.value = weight;
            result.pdf = 1.0f;
            return result;
        }
        Vector3f direction;
        float pdf;
        phase->Sample(-ray.direction(), sampler.get_2d_sample(), direction, pdf);
        if (!(pdf > 0.0f)) return {};
        weight *= phase->Evaluate(-ray.direction(), direction) / pdf;
        ray = Ray(event.position, glm::normalize(direction));
        // No fixed scattering-count truncation: long paths are terminated with
        // probability compensation, including conservative white media.
        if (bounce >= 8) {
            const float survival = std::min(0.95f, glm::compMax(weight));
            if (!(survival > 0.0f) || sampler.random_float() >= survival) return {};
            weight /= survival;
        }
    }
}
}
