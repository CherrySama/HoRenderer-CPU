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
    if (majorant > 0.0f) {
        BuildMajorantGrid(max_sigma_t);
    }
}

void HeterogeneousMedium::BuildMajorantGrid(float max_sigma_t)
{
    const AABB& bounds = density_field->Bounds();
    const Vector3d extent = Vector3d(bounds.max()) - Vector3d(bounds.min());
    if (extent.x <= 0.0 || extent.y <= 0.0 || extent.z <= 0.0) {
        return;
    }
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
                // Round cell bounds outward to float so double->float conversion never shrinks the box.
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
                if (cell_majorant < majorant * 0.99f) {
                    has_variation = true;
                }
            }
        }
    }
    // Constant density fields gain nothing from DDA; fall back to single-majorant tracking.
    if (!has_variation) {
        macro_majorants.clear();
        macro_res = Vector3i(0);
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

namespace {

// 3D DDA traversal across a coarse majorant grid on [t_start, t_end].
// `visit(t0, t1, cell_majorant)` returns false to stop traversal early (e.g. on scatter).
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
        if (t_cell_end > t && !visit(t, t_cell_end, majorants[idx])) {
            return;
        }
        t = t_cell_end;
        cell[axis] += step[axis];
        if (cell[axis] < 0 || cell[axis] >= res[axis]) {
            return;
        }
        t_next[axis] += t_delta[axis];
    }
}

} // namespace

MediumSample HeterogeneousMedium::Sample(const Ray& ray,
                                         float max_t,
                                         Sampler& sampler) const
{
    MediumSample sample;
    Vector2f interval;
    if (majorant == 0.0f || !IntersectDensityBounds(ray, max_t, interval)) {
        return sample;
    }

    // Exact piecewise-constant majorant tracking: carry remaining unit-rate
    // optical depth `tau` across cells so cell boundaries never waste RNG/log calls.
    auto draw_unit_tau = [&]() -> double {
        return -double(std::log(std::max(0x1p-24f, 1.0f - sampler.random_float())));
    };
    double tau = draw_unit_tau();
    auto track_segment = [&](double t0, double t1, float seg_majorant) -> bool {
        if (seg_majorant <= 0.0f) {
            return true;
        }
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
            const Vector3f sigma_t = density * sigma_t_base;
            // One scalar event distribution serves all three channels. Evaluate
            // its mean in double so a small nonzero null probability is retained.
            const double reference_sigma_t =
                (double(sigma_t.x) + double(sigma_t.y) + double(sigma_t.z)) / 3.0;
            const double m = std::max(double(seg_majorant), double(std::max({sigma_t.x, sigma_t.y, sigma_t.z})));
            const double acceptance_probability = reference_sigma_t / m;
            if (sampler.random_float() < acceptance_probability) {
                sample.scattered = true;
                sample.t = static_cast<float>(t);
                sample.position = ray.at(sample.t);
                // Divide each channel's scattering contribution by M * p(real).
                sample.weight *= Vector3f(double(density) * Vector3d(sigma_s_base) /
                                           reference_sigma_t);
                return false;
            }

            // p(null) = 1 - reference_sigma_t / M. The majorant cancels in
            // (1 - sigma_t[c] / M) / p(null); retain this weight on escape too.
            sample.weight *= Vector3f((Vector3d(m) - Vector3d(sigma_t)) /
                                       (m - reference_sigma_t));
            // Draw next step optical depth only after a null collision, keeping
            // each step aligned to one (u_step, u_accept) sample pair.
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

Vector3f HeterogeneousMedium::Transmittance(const Ray& ray,
                                            float max_t,
                                            Sampler& sampler) const
{
    Vector2f interval;
    if (majorant == 0.0f || !IntersectDensityBounds(ray, max_t, interval)) {
        return Vector3f(1.0f);
    }

    Vector3f transmittance(1.0f);
    auto draw_unit_tau = [&]() -> double {
        return -double(std::log(std::max(0x1p-24f, 1.0f - sampler.random_float())));
    };
    double tau = draw_unit_tau();
    auto track_segment = [&](double t0, double t1, float seg_majorant) -> bool {
        if (seg_majorant <= 0.0f) {
            return true;
        }
        double t = t0;
        const double inv_m = 1.0 / double(seg_majorant);
        while (true) {
            const double dt = tau * inv_m;
            if (t + dt >= t1) {
                tau -= (t1 - t) * double(seg_majorant);
                return true;
            }
            t += dt;

            const Vector3f sigma_t = GetSigmaT(ray.at(static_cast<float>(t)));
            const float m = std::max(seg_majorant, std::max({sigma_t.x, sigma_t.y, sigma_t.z}));
            transmittance *= Vector3f(1.0f) - sigma_t / m;
            const float max_comp = std::max({transmittance.x, transmittance.y, transmittance.z});
            if (max_comp == 0.0f) {
                return false;
            }
            if (max_comp < 1e-3f) {
                constexpr float q = 0.1f;
                if (sampler.random_float() >= q) {
                    transmittance = Vector3f(0.0f);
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
