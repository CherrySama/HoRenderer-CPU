/*
    Created by Yinghao He on 2026-10-25
*/
#include "Subsurface.hpp"
#include "Hittable.hpp"
#include "Medium.hpp"
#include "Sampler.hpp"
#include "SurfaceLobes.hpp"

namespace Subsurface {
SampledSpectrum SingleScatteringAlbedo(const SampledSpectrum& color, float anisotropy)
{
    SampledSpectrum result;
    const double g = std::clamp(double(anisotropy), -0.999, 0.999);
    for (int i = 0; i < NSpectrumSamples; ++i) {
        const double c = std::clamp(double(color[i]), 0.0, 1.0);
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
} // namespace

BSDFSample Sample(const Hit_Payload& entry,
                  const SampledSpectrum& color,
                  const SampledSpectrum& mean_free_path,
                  float anisotropy,
                  Sampler& sampler)
{
    if (!entry.hit_object || !entry.front_face)
        return {};
    const float g = glm::clamp(anisotropy, -0.999f, 0.999f);
    const SampledSpectrum alpha = SingleScatteringAlbedo(color, g);
    const SampledSpectrum clamped_mfp = Max(mean_free_path, SampledSpectrum(1e-6f));
    const SampledSpectrum extinction = 1.0f / clamped_mfp;
    auto phase = std::make_shared<HenyeyGreensteinPhase>(g);
    const HomogeneousMedium medium(alpha * extinction, (SampledSpectrum(1.0f) - alpha) * extinction, phase);
    const Vector3f inward = CosineDirection(-entry.geometric_normal, sampler);
    const float min_mfp = entry.lambda.SecondaryTerminated() ? clamped_mfp[0] : clamped_mfp.MinComponentValue();
    const float offset = std::min(Epsilon, min_mfp * 1e-3f);
    Ray ray(Ray::OffsetRayOrigin(entry.p, Vector3f(offset), entry.geometric_normal, inward), inward);
    SampledSpectrum weight(1.0f);
    for (int bounce = 0;; ++bounce) {
        Hit_Payload exit;
        if (!entry.hit_object->isHit(ray, Vector2f(0.0f, Infinity), exit) || exit.front_face)
            return {};
        const auto event = medium.Sample(ray, exit.t, entry.lambda, sampler);
        weight *= event.weight;
        const float maximum = weight.ActiveMax(entry.lambda);
        if (!(maximum > 0.0f) || !weight.IsFinite())
            return {};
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
        if (!(pdf > 0.0f))
            return {};
        weight *= phase->Evaluate(-ray.direction(), direction) / pdf;
        ray = Ray(event.position, glm::normalize(direction));
        if (bounce >= 8) {
            const float survival = std::min(0.95f, weight.ActiveMax(entry.lambda));
            if (!(survival > 0.0f) || sampler.random_float() >= survival)
                return {};
            weight /= survival;
        }
    }
}
} // namespace Subsurface
