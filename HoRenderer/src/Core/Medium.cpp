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

HomogeneousMedium::HomogeneousMedium(const Vector3f& s_rgb,
                                     const Vector3f& a_rgb,
                                     std::shared_ptr<PhaseFunction> phase,
                                     float ior_nd,
                                     float dispersion_scale,
                                     float abbe_number)
    : sigma_s_spec(s_rgb),
      sigma_a_spec(a_rgb),
      sigma_s_rgb(glm::max(s_rgb, Vector3f(0.0f))),
      sigma_t_rgb(glm::max(s_rgb, Vector3f(0.0f)) + glm::max(a_rgb, Vector3f(0.0f))),
      use_fixed_sampled(false),
      phase_function(std::move(phase)),
      ior_nd(ior_nd),
      dispersion_scale(dispersion_scale),
      abbe_number(abbe_number)
{
}

HomogeneousMedium::HomogeneousMedium(const SampledSpectrum& s_sampled,
                                     const SampledSpectrum& a_sampled,
                                     std::shared_ptr<PhaseFunction> phase)
    : fixed_sigma_s(ClampZero(s_sampled)),
      fixed_sigma_a(ClampZero(a_sampled)),
      use_fixed_sampled(true),
      phase_function(std::move(phase))
{
}

SampledSpectrum HomogeneousMedium::GetSigmaA(const Vector3f&, const SampledWavelengths& lambda) const
{
    return use_fixed_sampled ? fixed_sigma_a : ClampZero(sigma_a_spec.Sample(lambda));
}

SampledSpectrum HomogeneousMedium::GetSigmaS(const Vector3f&, const SampledWavelengths& lambda) const
{
    return use_fixed_sampled ? fixed_sigma_s : ClampZero(sigma_s_spec.Sample(lambda));
}

SampledSpectrum HomogeneousMedium::GetSigmaT(const Vector3f& p, const SampledWavelengths& lambda) const
{
    return GetSigmaS(p, lambda) + GetSigmaA(p, lambda);
}

const PhaseFunction* HomogeneousMedium::GetPhaseFunction() const
{
    return phase_function.get();
}

Vector3f HomogeneousMedium::GetAlbedoRGB(const Vector3f&) const
{
    return glm::clamp(sigma_s_rgb / glm::max(sigma_t_rgb, Vector3f(1e-8f)), Vector3f(0.0f), Vector3f(1.0f));
}

Vector3f HomogeneousMedium::DeterministicTintRGB(float distance) const
{
    const float d = std::max(0.0f, std::min(distance, std::numeric_limits<float>::max()));
    return Vector3f(sigma_t_rgb.x == 0.0f ? 1.0f : std::exp(-sigma_t_rgb.x * d),
                    sigma_t_rgb.y == 0.0f ? 1.0f : std::exp(-sigma_t_rgb.y * d),
                    sigma_t_rgb.z == 0.0f ? 1.0f : std::exp(-sigma_t_rgb.z * d));
}

float HomogeneousMedium::RefractiveIndex(float wavelength_nm) const
{
    return CauchyIOR(ior_nd, dispersion_scale, abbe_number, wavelength_nm);
}

bool HomogeneousMedium::TryGetHomogeneousCoeffs(const SampledWavelengths& lambda,
                                                SampledSpectrum& out_sigma_s,
                                                SampledSpectrum& out_sigma_t) const
{
    if (use_fixed_sampled) {
        out_sigma_s = fixed_sigma_s;
        out_sigma_t = fixed_sigma_s + fixed_sigma_a;
    } else {
        out_sigma_s = ClampZero(sigma_s_spec.Sample(lambda));
        out_sigma_t = out_sigma_s + ClampZero(sigma_a_spec.Sample(lambda));
    }
    return true;
}

MediumSample HomogeneousMedium::SampleCached(const Ray& ray,
                                             float max_t,
                                             const SampledWavelengths& lambda,
                                             Sampler& sampler,
                                             const SampledSpectrum& ss,
                                             const SampledSpectrum& st) const
{
    MediumSample sample;
    const float max_sigma_t = st.ActiveMax(lambda);
    if (max_sigma_t <= 0.0f) {
        return sample;
    }

    if (ss.IsZero()) {
        sample.t = max_t;
        sample.position = ray.at(max_t);
        SampledSpectrum tr;
        for (int i = 0; i < NSpectrumSamples; ++i)
            tr[i] = st[i] == 0.0f ? 1.0f : std::exp(-st[i] * max_t);
        sample.weight = tr;
        return sample;
    }

    const int channel = lambda.SecondaryTerminated()
                            ? 0
                            : std::min(static_cast<int>(sampler.random_float() * float(NSpectrumSamples)),
                                       NSpectrumSamples - 1);
    const float sampled_sigma_t = st[channel];
    const float sampled_t = sampled_sigma_t > 0.0f
                                ? -std::log(std::max(0x1p-24f, 1.0f - sampler.random_float())) / sampled_sigma_t
                                : Infinity;
    sample.scattered = sampled_t < max_t;
    sample.t = sample.scattered ? sampled_t : max_t;
    sample.position = ray.at(sample.t);

    const float distance = std::min(sample.t, std::numeric_limits<float>::max());
    SampledSpectrum transmittance;
    for (int i = 0; i < NSpectrumSamples; ++i)
        transmittance[i] = st[i] == 0.0f ? 1.0f : std::exp(-st[i] * distance);

    const SampledSpectrum density = sample.scattered ? (st * transmittance) : transmittance;
    const float sampling_probability = density.ActiveAverage(lambda);
    if (!(sampling_probability > 0.0f) || !std::isfinite(sampling_probability)) {
        sample.weight = SampledSpectrum(0.0f);
        return sample;
    }

    sample.pdf = sampling_probability;
    sample.weight = sample.scattered
                        ? (transmittance * ss / sampling_probability)
                        : (transmittance / sampling_probability);
    return sample;
}

MediumSample HomogeneousMedium::Sample(const Ray& ray,
                                       float max_t,
                                       const SampledWavelengths& lambda,
                                       Sampler& sampler) const
{
    SampledSpectrum ss, st;
    TryGetHomogeneousCoeffs(lambda, ss, st);
    return SampleCached(ray, max_t, lambda, sampler, ss, st);
}

SampledSpectrum HomogeneousMedium::Transmittance(const Ray& ray,
                                                 float max_t,
                                                 const SampledWavelengths& lambda,
                                                 Sampler&) const
{
    const SampledSpectrum st = GetSigmaT(ray.origin(), lambda);
    SampledSpectrum tr;
    for (int i = 0; i < NSpectrumSamples; ++i)
        tr[i] = st[i] == 0.0f ? 1.0f : std::exp(-st[i] * max_t);
    return tr;
}

HeterogeneousMedium::HeterogeneousMedium(std::shared_ptr<DensityField> density_field,
                                         const Vector3f& sigma_s_base,
                                         const Vector3f& sigma_a_base,
                                         std::shared_ptr<PhaseFunction> phase)
    : density_field(std::move(density_field)),
      sigma_s_spec(sigma_s_base),
      sigma_a_spec(sigma_a_base),
      phase_function(std::move(phase))
{
    if (!this->density_field)
        throw std::invalid_argument("HeterogeneousMedium requires a density field");
    if (!phase_function)
        throw std::invalid_argument("HeterogeneousMedium requires a phase function");
    const Vector3f sigma_t_rgb = sigma_s_base + sigma_a_base;
    if (!IsFiniteNonNegative(sigma_s_base) || !IsFiniteNonNegative(sigma_a_base) ||
        !IsFiniteNonNegative(sigma_t_rgb))
        throw std::invalid_argument("Medium coefficients must be finite and non-negative");

    albedo_rgb = glm::clamp(sigma_s_base / glm::max(sigma_t_rgb, Vector3f(1e-8f)), Vector3f(0.0f), Vector3f(1.0f));

    const float max_density = this->density_field->MaxDensity();
    if (!std::isfinite(max_density) || max_density < 0.0f)
        throw std::invalid_argument("Density majorant must be finite and non-negative");

    float max_sigma_t = sigma_s_spec.MaxValue() + sigma_a_spec.MaxValue();
    for (int i = 0; i <= 470; ++i) {
        const float wl = LambdaMin + static_cast<float>(i);
        max_sigma_t = std::max(max_sigma_t, sigma_s_spec(wl) + sigma_a_spec(wl));
    }
    max_sigma_t_base = max_sigma_t;
    majorant = max_density * max_sigma_t;
    if (!std::isfinite(majorant) || (max_density > 0.0f && max_sigma_t > 0.0f && majorant == 0.0f))
        throw std::invalid_argument("Extinction majorant is outside the representable range");
    if (majorant > 0.0f)
        BuildMajorantGrid(max_sigma_t);
}

void HeterogeneousMedium::BuildMajorantGrid(float max_sigma_t)
{
    const AABB& bounds = density_field->Bounds();
    const Vector3d extent = Vector3d(bounds.max()) - Vector3d(bounds.min());
    if (extent.x <= 0.0 || extent.y <= 0.0 || extent.z <= 0.0)
        return;

    constexpr int Resolution = 24;
    macro_res = Vector3i(Resolution);
    macro_min = Vector3d(bounds.min());
    macro_cell_size = extent / double(Resolution);
    macro_inv_cell_size = double(Resolution) / extent;
    macro_majorants.resize(size_t(Resolution) * Resolution * Resolution);

    bool has_variation = false;
    for (int z = 0; z < Resolution; ++z) {
        for (int y = 0; y < Resolution; ++y) {
            for (int x = 0; x < Resolution; ++x) {
                const Vector3d cmin = macro_min + Vector3d(x, y, z) * macro_cell_size;
                const Vector3d cmax = macro_min + Vector3d(x + 1, y + 1, z + 1) * macro_cell_size;
                const Vector3f fmin(std::nextafter(float(cmin.x), -Infinity),
                                    std::nextafter(float(cmin.y), -Infinity),
                                    std::nextafter(float(cmin.z), -Infinity));
                const Vector3f fmax(std::nextafter(float(cmax.x), Infinity),
                                    std::nextafter(float(cmax.y), Infinity),
                                    std::nextafter(float(cmax.z), Infinity));
                const float local_density = std::clamp(density_field->MaxDensityInBox(AABB(fmin, fmax)),
                                                       0.0f, density_field->MaxDensity());
                const float cell_majorant = std::min(majorant, local_density * max_sigma_t);
                const size_t idx = size_t(x) + size_t(Resolution) * (size_t(y) + size_t(Resolution) * size_t(z));
                macro_majorants[idx] = cell_majorant;
                if (cell_majorant < majorant * 0.99f)
                    has_variation = true;
            }
        }
    }
    if (!has_variation) {
        macro_majorants.clear();
        macro_res = Vector3i(0);
    }
}

float HeterogeneousMedium::LookupDensity(const Vector3f& p) const
{
    const float density = density_field->Density(p);
    if (!std::isfinite(density))
        return 0.0f;
    return glm::clamp(density, 0.0f, density_field->MaxDensity());
}

bool HeterogeneousMedium::IntersectDensityBounds(const Ray& ray, float max_t, Vector2f& interval) const
{
    interval = Vector2f(0.0f, max_t);
    return density_field->Bounds().isHit(ray, interval);
}

SampledSpectrum HeterogeneousMedium::GetSigmaA(const Vector3f& p, const SampledWavelengths& lambda) const
{
    return LookupDensity(p) * ClampZero(sigma_a_spec.Sample(lambda));
}

SampledSpectrum HeterogeneousMedium::GetSigmaS(const Vector3f& p, const SampledWavelengths& lambda) const
{
    return LookupDensity(p) * ClampZero(sigma_s_spec.Sample(lambda));
}

SampledSpectrum HeterogeneousMedium::GetSigmaT(const Vector3f& p, const SampledWavelengths& lambda) const
{
    return LookupDensity(p) * (ClampZero(sigma_s_spec.Sample(lambda)) + ClampZero(sigma_a_spec.Sample(lambda)));
}

const PhaseFunction* HeterogeneousMedium::GetPhaseFunction() const
{
    return phase_function.get();
}

Vector3f HeterogeneousMedium::GetAlbedoRGB(const Vector3f&) const
{
    return albedo_rgb;
}

namespace {

template <typename Visit>
void TraverseMacroGrid(const Ray& ray,
                       double t_start,
                       double t_end,
                       const Vector3i& res,
                       const Vector3d& grid_min,
                       const Vector3d& cell_size,
                       const Vector3d& inv_cell_size,
                       const std::vector<float>& majorants,
                       Visit&& visit)
{
    const Vector3d orig(ray.origin());
    const Vector3d dir(ray.direction());
    const Vector3d p0 = orig + t_start * dir;
    Vector3i cell(std::clamp(int(std::floor((p0.x - grid_min.x) * inv_cell_size.x)), 0, res.x - 1),
                  std::clamp(int(std::floor((p0.y - grid_min.y) * inv_cell_size.y)), 0, res.y - 1),
                  std::clamp(int(std::floor((p0.z - grid_min.z) * inv_cell_size.z)), 0, res.z - 1));

    Vector3i step;
    Vector3d t_next, t_delta;
    for (int a = 0; a < 3; ++a) {
        step[a] = dir[a] >= 0.0 ? 1 : -1;
        if (dir[a] != 0.0) {
            const double boundary = grid_min[a] + double(cell[a] + (step[a] > 0 ? 1 : 0)) * cell_size[a];
            t_next[a] = (boundary - orig[a]) / dir[a];
            t_delta[a] = std::abs(cell_size[a] / dir[a]);
        } else {
            t_next[a] = std::numeric_limits<double>::infinity();
            t_delta[a] = std::numeric_limits<double>::infinity();
        }
    }

    double t = t_start;
    while (t < t_end) {
        int axis = 0;
        if (t_next.y < t_next.x) axis = 1;
        if (t_next.z < t_next[axis]) axis = 2;

        const double t_cell_end = std::max(t, std::min(t_next[axis], t_end));
        const size_t idx = size_t(cell.x) + size_t(res.x) * (size_t(cell.y) + size_t(res.y) * size_t(cell.z));
        if (t_cell_end > t && !visit(t, t_cell_end, majorants[idx]))
            return;
        t = t_cell_end;
        cell[axis] += step[axis];
        if (cell[axis] < 0 || cell[axis] >= res[axis])
            return;
        t_next[axis] += t_delta[axis];
    }
}

} // namespace

MediumSample HeterogeneousMedium::Sample(const Ray& ray,
                                         float max_t,
                                         const SampledWavelengths& lambda,
                                         Sampler& sampler) const
{
    MediumSample sample;
    Vector2f interval;
    if (majorant == 0.0f || !IntersectDensityBounds(ray, max_t, interval))
        return sample;

    // Evaluate base spectra once per segment outside the Woodcock/DDA loop.
    const SampledSpectrum ss_base = ClampZero(sigma_s_spec.Sample(lambda));
    const SampledSpectrum st_base = ss_base + ClampZero(sigma_a_spec.Sample(lambda));
    const float ray_max_st = st_base.ActiveMax(lambda);
    if (ray_max_st <= 0.0f)
        return sample;
    const float majorant_scale = max_sigma_t_base > 0.0f ? std::min(1.0f, ray_max_st / max_sigma_t_base) : 1.0f;
    const bool single_hero = lambda.SecondaryTerminated();

    auto draw_unit_tau = [&]() -> double {
        return -double(std::log(std::max(0x1p-24f, 1.0f - sampler.random_float())));
    };
    double tau = draw_unit_tau();
    auto track_segment = [&](double t0, double t1, float cell_majorant) -> bool {
        const float seg_majorant = cell_majorant * majorant_scale;
        if (seg_majorant <= 0.0f)
            return true;
        double t = t0;
        const double inv_m = 1.0 / double(seg_majorant);
        while (true) {
            const double dt = tau * inv_m;
            if (t + dt >= t1) {
                tau -= (t1 - t) * double(seg_majorant);
                return true;
            }
            t += dt;

            const float density = LookupDensity(ray.at(static_cast<float>(t)));
            const SampledSpectrum sigma_t = density * st_base;
            const double reference_sigma_t = single_hero
                ? double(sigma_t[0])
                : 0.25 * (double(sigma_t[0]) + double(sigma_t[1]) + double(sigma_t[2]) + double(sigma_t[3]));
            const double m = std::max(double(seg_majorant), double(sigma_t.ActiveMax(lambda)));
            const double acceptance_probability = reference_sigma_t / m;
            if (sampler.random_float() < acceptance_probability) {
                sample.scattered = true;
                sample.t = static_cast<float>(t);
                sample.position = ray.at(sample.t);
                SampledSpectrum scatter_w;
                for (int i = 0; i < NSpectrumSamples; ++i)
                    scatter_w[i] = static_cast<float>(double(density) * double(ss_base[i]) / reference_sigma_t);
                sample.weight *= scatter_w;
                return false;
            }

            const double denom = m - reference_sigma_t;
            SampledSpectrum null_w;
            for (int i = 0; i < NSpectrumSamples; ++i)
                null_w[i] = static_cast<float>((m - double(sigma_t[i])) / denom);
            sample.weight *= null_w;
            tau = draw_unit_tau();
        }
    };

    if (!macro_majorants.empty()) {
        TraverseMacroGrid(ray, interval.x, interval.y, macro_res, macro_min,
                          macro_cell_size, macro_inv_cell_size, macro_majorants, track_segment);
    } else {
        track_segment(interval.x, interval.y, majorant);
    }
    return sample;
}

SampledSpectrum HeterogeneousMedium::Transmittance(const Ray& ray,
                                                   float max_t,
                                                   const SampledWavelengths& lambda,
                                                   Sampler& sampler) const
{
    Vector2f interval;
    if (majorant == 0.0f || !IntersectDensityBounds(ray, max_t, interval))
        return SampledSpectrum(1.0f);

    const SampledSpectrum st_base = ClampZero(sigma_s_spec.Sample(lambda)) + ClampZero(sigma_a_spec.Sample(lambda));
    const float ray_max_st = st_base.ActiveMax(lambda);
    if (ray_max_st <= 0.0f)
        return SampledSpectrum(1.0f);
    const float majorant_scale = max_sigma_t_base > 0.0f ? std::min(1.0f, ray_max_st / max_sigma_t_base) : 1.0f;

    SampledSpectrum transmittance(1.0f);
    auto draw_unit_tau = [&]() -> double {
        return -double(std::log(std::max(0x1p-24f, 1.0f - sampler.random_float())));
    };
    double tau = draw_unit_tau();
    auto track_segment = [&](double t0, double t1, float cell_majorant) -> bool {
        const float seg_majorant = cell_majorant * majorant_scale;
        if (seg_majorant <= 0.0f)
            return true;
        double t = t0;
        const double inv_m = 1.0 / double(seg_majorant);
        while (true) {
            const double dt = tau * inv_m;
            if (t + dt >= t1) {
                tau -= (t1 - t) * double(seg_majorant);
                return true;
            }
            t += dt;

            const float density = LookupDensity(ray.at(static_cast<float>(t)));
            const SampledSpectrum sigma_t = density * st_base;
            const float m = std::max(seg_majorant, sigma_t.ActiveMax(lambda));
            transmittance *= SampledSpectrum(1.0f) - sigma_t / m;
            const float max_comp = transmittance.ActiveMax(lambda);
            if (max_comp == 0.0f)
                return false;
            if (max_comp < 1e-3f) {
                constexpr float q = 0.1f;
                if (sampler.random_float() >= q) {
                    transmittance = SampledSpectrum(0.0f);
                    return false;
                }
                transmittance /= q;
            }
            tau = draw_unit_tau();
        }
    };

    if (!macro_majorants.empty()) {
        TraverseMacroGrid(ray, interval.x, interval.y, macro_res, macro_min,
                          macro_cell_size, macro_inv_cell_size, macro_majorants, track_segment);
    } else {
        track_segment(interval.x, interval.y, majorant);
    }
    return transmittance;
}
