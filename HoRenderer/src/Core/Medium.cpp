/*
    Created by Yinghao He on 2025-06-06
*/
#include "Medium.hpp"
#include "Ray.hpp"
#include "Sampler.hpp"


namespace {

bool IsFiniteNonNegative(const Vector3f& value)
{
    return std::isfinite(value.x) && std::isfinite(value.y) &&
           std::isfinite(value.z) && value.x >= 0.0f &&
           value.y >= 0.0f && value.z >= 0.0f;
}

} // namespace

Vector3f HomogeneousMedium::GetSigmaA(const Vector3f &p) const {
    return sigma_a;
}

Vector3f HomogeneousMedium::GetSigmaS(const Vector3f &p) const {
    return sigma_s;
}

Vector3f HomogeneousMedium::GetSigmaT(const Vector3f &p) const {
    return sigma_t;
}

std::shared_ptr<PhaseFunction> HomogeneousMedium::GetPhaseFunction() const {
    return phase_function;
}

bool HomogeneousMedium::IsHomogeneous() const {
    return true;
}

MediumSample HomogeneousMedium::Sample(const Ray& ray, float max_t, Sampler& sampler) const {
    MediumSample sample;
    const float max_sigma_t = std::max({sigma_t.x, sigma_t.y, sigma_t.z});
    if (max_sigma_t <= 0.0f) {
        return sample;
    }

    if (sigma_s == Vector3f(0.0f)) {
        sample.t = max_t;
        sample.position = ray.at(max_t);
        sample.weight = Transmittance(ray, max_t, sampler);
        return sample;
    }

    const int channel = std::min(static_cast<int>(sampler.random_float() * 3.0f), 2);
    const float sampled_sigma_t = sigma_t[channel];
    const float sampled_t = sampled_sigma_t > 0.0f
        ? -std::log(1.0f - sampler.random_float()) / sampled_sigma_t
        : Infinity;
    sample.scattered = sampled_t < max_t;
    sample.t = sample.scattered ? sampled_t : max_t;
    sample.position = ray.at(sample.t);

    const float distance = std::min(sample.t, std::numeric_limits<float>::max());
    const Vector3f transmittance(std::exp(-sigma_t.x * distance),
                                 std::exp(-sigma_t.y * distance),
                                 std::exp(-sigma_t.z * distance));
    const Vector3f density = sample.scattered
        ? sigma_t * transmittance
        : transmittance;
    const float sampling_probability = (density.x + density.y + density.z) / 3.0f;
    if (sampling_probability <= 0.0f || !std::isfinite(sampling_probability)) {
        sample.weight = Vector3f(0.0f);
        return sample;
    }

    sample.weight = sample.scattered
        ? transmittance * sigma_s / sampling_probability
        : transmittance / sampling_probability;
    return sample;
}

Vector3f HomogeneousMedium::Transmittance(const Ray& ray,
                                          float max_t,
                                          Sampler&) const {
    // A zero-extinction channel transmits even over an infinite segment.
    return Vector3f(sigma_t.x == 0.0f ? 1.0f : std::exp(-sigma_t.x * max_t),
                    sigma_t.y == 0.0f ? 1.0f : std::exp(-sigma_t.y * max_t),
                    sigma_t.z == 0.0f ? 1.0f : std::exp(-sigma_t.z * max_t));
}

HeterogeneousMedium::HeterogeneousMedium(std::shared_ptr<DensityField> density_field,
                                         const Vector3f& sigma_s_base,
                                         const Vector3f& sigma_a_base,
                                         std::shared_ptr<PhaseFunction> phase)
    : density_field(std::move(density_field)),
      sigma_s_base(sigma_s_base),
      sigma_a_base(sigma_a_base),
      sigma_t_base(sigma_s_base + sigma_a_base),
      phase_function(std::move(phase)),
      majorant(0.0f)
{
    if (!this->density_field) {
        throw std::invalid_argument("HeterogeneousMedium requires a density field");
    }
    if (!phase_function) {
        throw std::invalid_argument("HeterogeneousMedium requires a phase function");
    }
    if (!IsFiniteNonNegative(sigma_s_base) || !IsFiniteNonNegative(sigma_a_base) ||
        !IsFiniteNonNegative(sigma_t_base)) {
        throw std::invalid_argument("Medium coefficients must be finite and non-negative");
    }

    const float max_density = this->density_field->MaxDensity();
    if (!std::isfinite(max_density) || max_density < 0.0f) {
        throw std::invalid_argument("Density majorant must be finite and non-negative");
    }
    const float max_sigma_t = std::max({sigma_t_base.x, sigma_t_base.y, sigma_t_base.z});
    majorant = max_density * max_sigma_t;
    if (!std::isfinite(majorant) ||
        (max_density > 0.0f && max_sigma_t > 0.0f && majorant == 0.0f)) {
        throw std::invalid_argument("Extinction majorant is outside the representable range");
    }
}

float HeterogeneousMedium::LookupDensity(const Vector3f& p) const
{
    const float density = density_field->Density(p);
    if (!std::isfinite(density)) {
        return 0.0f;
    }
    return glm::clamp(density, 0.0f, density_field->MaxDensity());
}

bool HeterogeneousMedium::IntersectDensityBounds(const Ray& ray,
                                                 float max_t,
                                                 Vector2f& interval) const
{
    interval = Vector2f(0.0f, max_t);
    return density_field->Bounds().isHit(ray, interval);
}

Vector3f HeterogeneousMedium::GetSigmaA(const Vector3f& p) const
{
    return LookupDensity(p) * sigma_a_base;
}

Vector3f HeterogeneousMedium::GetSigmaS(const Vector3f& p) const
{
    return LookupDensity(p) * sigma_s_base;
}

Vector3f HeterogeneousMedium::GetSigmaT(const Vector3f& p) const
{
    return LookupDensity(p) * sigma_t_base;
}

std::shared_ptr<PhaseFunction> HeterogeneousMedium::GetPhaseFunction() const
{
    return phase_function;
}

MediumSample HeterogeneousMedium::Sample(const Ray& ray,
                                         float max_t,
                                         Sampler& sampler) const
{
    MediumSample sample;
    Vector2f interval;
    if (majorant == 0.0f || !IntersectDensityBounds(ray, max_t, interval)) {
        return sample;
    }

    double t = interval.x;
    while (true) {
        const float u = sampler.random_float();
        t += -std::log1p(-double(u)) / majorant;
        if (t >= interval.y) {
            return sample;
        }

        const float density = LookupDensity(ray.at(static_cast<float>(t)));
        const Vector3f sigma_t = density * sigma_t_base;
        // One scalar event distribution serves all three channels. Evaluate
        // its mean in double so a small nonzero null probability is retained.
        const double reference_sigma_t =
            (double(sigma_t.x) + double(sigma_t.y) + double(sigma_t.z)) / 3.0;
        const double acceptance_probability = reference_sigma_t / majorant;
        if (sampler.random_float() < acceptance_probability) {
            sample.scattered = true;
            sample.t = static_cast<float>(t);
            sample.position = ray.at(sample.t);
            // Divide each channel's scattering contribution by M * p(real).
            sample.weight *= Vector3f(double(density) * Vector3d(sigma_s_base) /
                                       reference_sigma_t);
            return sample;
        }

        // p(null) = 1 - reference_sigma_t / M. The majorant cancels in
        // (1 - sigma_t[c] / M) / p(null); retain this weight on escape too.
        sample.weight *= Vector3f((Vector3d(majorant) - Vector3d(sigma_t)) /
                                   (double(majorant) - reference_sigma_t));
    }
}

Vector3f HeterogeneousMedium::Transmittance(const Ray& ray,
                                            float max_t,
                                            Sampler& sampler) const
{
    Vector2f interval;
    if (majorant == 0.0f || !IntersectDensityBounds(ray, max_t, interval)) {
        return Vector3f(1.0f);
    }

    Vector3f transmittance(1.0f);
    double t = interval.x;
    while (true) {
        const float u = sampler.random_float();
        t += -std::log1p(-double(u)) / majorant;
        if (t >= interval.y) {
            return transmittance;
        }

        const Vector3f sigma_t = GetSigmaT(ray.at(static_cast<float>(t)));
        transmittance *= Vector3f(1.0f) - sigma_t / majorant;
    }
}
