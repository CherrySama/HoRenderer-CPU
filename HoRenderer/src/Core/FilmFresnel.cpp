/*
    Created by Yinghao He on 2025-06-22
*/
#include "FilmFresnel.hpp"
#include "ThinFilm.hpp"
#include "SurfaceLobes.hpp"
#include <mutex>
#include <functional>
#include <atomic>

namespace ThinFilm {
namespace {
#include "FilmColorimetry.inl"

uint64_t NextCacheId()
{
    static std::atomic<uint64_t> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

double Incoherent(double c, double n0, double n1, std::complex<double> n2)
{
    const double t = n0 * n0 * (1 - c * c), q0 = n0 * c, q1 = std::sqrt(std::max(0.0, n1 * n1 - t));
    const auto q2 = std::sqrt(n2 * n2 - t);
    double result = 0;
    for (int p = 0; p < 2; ++p) {
        const std::complex<double> a = q0 / (p ? n0 * n0 : 1), b = q1 / (p ? n1 * n1 : 1),
                                   d = q2 / (p ? n2 * n2 : std::complex<double>(1));
        const double r0 = std::norm((a - b) / (a + b)), r1 = std::norm((b - d) / (b + d));
        const double denominator = 1 - r0 * r1;
        result += .5 * (denominator > 1e-14 ? r0 + (1 - r0) * (1 - r0) * r1 / denominator : 1);
    }
    return std::clamp(result, 0.0, 1.0);
}

Vector3f Integrate(double c, double d, double n0, double n1, const std::array<std::complex<double>, 3>& n2)
{
    Vector3d sum(0);
    // Midpoint quadrature resolves the maximum phase advance in each interval.
    // The tabulated observer/illuminant response is linearly interpolated.
    const double opd = 2 * d * std::sqrt(std::max(0.0, n1 * n1 - n0 * n0 * (1 - c * c)));
    // At many hundreds of visible-light cycles, the finite-band RGB observer
    // averages interference to the incoherent Airy series. This also avoids
    // spectral undersampling or unbounded work for arbitrarily thick films.
    if (opd > 100) {
        for (int channel = 0; channel < 3; ++channel)
            sum[channel] = Incoherent(c, n0, n1, n2[channel]);
        return Vector3f(sum);
    }
    const bool neutral = n2[0] == n2[1] && n2[1] == n2[2];
    const int stride = 1;
    for (int j = 0; j < 94; j += stride) {
        const int next = std::min(j + stride, 94);
        const double lo = .360 + .005 * j, hi = .360 + .005 * next;
        const int count = std::max(2, int(std::ceil(16 * opd * (1 / lo - 1 / hi))));
        for (int k = 0; k < count; ++k) {
            const double t = (k + .5) / count, wavelength = glm::mix(lo, hi, t);
            double r = Evaluate(c, wavelength, d, n0, n1, n2[0]).reflection;
            for (int channel = 0; channel < 3; ++channel) {
                if (!neutral && channel > 0)
                    r = Evaluate(c, wavelength, d, n0, n1, n2[channel]).reflection;
                sum[channel] += r * ((1 - t) * FilmRGBResponse[j][channel] + t * FilmRGBResponse[next][channel]) *
                                (hi - lo) / count;
            }
        }
    }
    return glm::clamp(Vector3f(sum), Vector3f(0), Vector3f(1));
}

// F82-tint does not uniquely determine n,k. Fit a passive effective conductor
// along the constant-F0 curve; match its angular shape in least squares.
std::complex<double> FitConductor(double f0, double tint)
{
    f0 = std::clamp(f0, 1e-6, 1.0 - 1e-6);
    const double root = std::sqrt(f0), lo = (1 - root) / (1 + root), hi = 1 / lo;
    double best = Infinity;
    std::complex<double> result(1, 0);
    const double edge = std::pow(6.0 / 7, 5);
    const double coefficient = (f0 + (1 - f0) * edge) * (1 - tint) / (edge * (1.0 / 7) * (6.0 / 7));
    for (int i = 0; i <= 128; ++i) {
        const double n = lo * std::pow(hi / lo, i / 128.0);
        const double k = std::sqrt(std::max(0.0, (f0 * (n + 1) * (n + 1) - (n - 1) * (n - 1)) / (1 - f0)));
        double error = 0;
        for (int j = 0; j < 12; ++j) {
            const double c = (j + .5) / 12, schlick = std::pow(1 - c, 5);
            const double target = std::clamp(f0 + (1 - f0) * schlick - coefficient * c * schlick * (1 - c), 0.0, 1.0);
            const double diff = Evaluate(c, .55, 0, 1, 1, {n, k}).reflection - target;
            error += diff * diff;
        }
        if (error < best) {
            best = error;
            result = {n, k};
        }
    }
    return result;
}
}

Fresnel::Fresnel(double n0, double n2, double n1, double thickness, double weight, const Vector3f& f0,
                 const Vector3f& tint, bool compact)
    : cache_id(NextCacheId()), incident_ior(n0), substrate_ior(n2)
{
    std::array<std::complex<double>, 3> dielectric, conductor;
    for (int c = 0; c < 3; ++c) {
        dielectric[c] = {n2, 0};
        conductor[c] = n0 * FitConductor(f0[c], tint[c]);
    }
    const double lower = std::min(n0, n2), ratio = lower / n0;
    using Values = std::array<Vector3f, 2>;
    auto evaluate = [&](double u) -> Values {
        const double cosine = u * u;
        // Shared optical invariant for both sides enforces reciprocal R even
        // after angular interpolation. The lower-index side defines the knots.
        const double c = std::sqrt(std::max(0.0, 1 - ratio * ratio * (1 - cosine * cosine)));
        const Vector3f dielectric_value = glm::mix(Vector3f(SurfaceLobes::DielectricFresnel(c, n2 / n0)),
                                                   Integrate(c, thickness, n0, n1, dielectric), float(weight));
        const float schlick = std::pow(1 - float(cosine), 5), edge = std::pow(6.0f / 7, 5);
        const Vector3f coefficient =
            (f0 + (Vector3f(1) - f0) * edge) * (Vector3f(1) - tint) / (edge * (1.0f / 7) * (6.0f / 7));
        const Vector3f bare =
            glm::clamp(f0 + (Vector3f(1) - f0) * schlick - coefficient * float(cosine) * schlick * float(1 - cosine),
                       Vector3f(0), Vector3f(1));
        return {dielectric_value, glm::mix(bare, Integrate(cosine, thickness, n0, n1, conductor), float(weight))};
    };
    // Low-index films have narrow frustrated-TIR transitions. Uniform angular
    // tables miss these even at 1024 bins. Seed the critical angles explicitly,
    // then bound interpolation error using quarter/midpoint evaluations.
    std::vector<double> seeds;
    const int bins = compact ? 32 : 1024;
    for (int i = 0; i <= bins; ++i)
        seeds.push_back(double(i) / bins);
    for (double incident : {lower, n0})
        if (n1 < incident)
            seeds.push_back(std::pow(1 - (n1 / incident) * (n1 / incident), .25));
    std::sort(seeds.begin(), seeds.end());
    seeds.erase(std::unique(seeds.begin(), seeds.end()), seeds.end());
    auto append = [&](double u, const Values& value) {
        knots.push_back(float(u));
        outside.push_back(value[0]);
        metal.push_back(value[1]);
    };
    std::function<void(double, const Values&, double, const Values&, int)> refine;
    refine = [&](double a, const Values& va, double b, const Values& vb, int depth) {
        const double mid = (a + b) * .5;
        const Values vm = evaluate(mid);
        float error = 0;
        for (double t : {.25, .5, .75}) {
            const Values v = t == .5 ? vm : evaluate(a + (b - a) * t);
            for (int k = 0; k < 2; ++k)
                error = std::max(error, glm::compMax(glm::abs(v[k] - glm::mix(va[k], vb[k], float(t)))));
        }
        if (error > 2e-4f && depth < 18 && float(mid) > float(a) && float(mid) < float(b)) {
            refine(a, va, mid, vm, depth + 1);
            refine(mid, vm, b, vb, depth + 1);
        } else
            append(b, vb);
    };
    Values previous = evaluate(0);
    append(0, previous);
    for (size_t i = 1; i < seeds.size(); ++i) {
        const Values next = evaluate(seeds[i]);
        refine(seeds[i - 1], previous, seeds[i], next, 0);
        previous = next;
    }
    for (int i = 0; i < 4096; ++i) {
        const float c = (i + .5f) / 4096;
        average_dielectric += 2 * c / 4096 * Dielectric(c);
        average_metal += 2 * c / 4096 * Metal(c);
    }
}

std::shared_ptr<const Fresnel> Fresnel::ForPoint(double n0, double n2, double n1, double thickness, const Vector3f& f0,
                                                 const Vector3f& tint)
{
    const std::array<double, 10> key{n0, n2, n1, thickness, f0.x, f0.y, f0.z, tint.x, tint.y, tint.z};
    for (double value : key)
        if (!std::isfinite(value))
            throw std::invalid_argument("ThinFilm: nonfinite optical map value");
    static std::mutex mutex;
    static std::map<std::array<double, 10>, std::shared_ptr<const Fresnel>> cache;
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto found = cache.find(key);
        if (found != cache.end())
            return found->second;
    }
    auto profile = std::make_shared<Fresnel>(n0, n2, n1, thickness, 1, f0, tint, true);
    std::lock_guard<std::mutex> lock(mutex);
    auto found = cache.find(key);
    if (found != cache.end())
        return found->second;
    if (cache.size() >= 4096)
        cache.erase(cache.begin());
    cache.emplace(key, profile);
    return profile;
}

Vector3f Fresnel::Lookup(const std::vector<Vector3f>& curve, float c) const
{
    const float x = std::sqrt(glm::clamp(c, 0.0f, 1.0f));
    const auto upper = std::upper_bound(knots.begin(), knots.end(), x);
    if (upper == knots.end())
        return curve.back();
    const size_t i = std::max(size_t(1), size_t(upper - knots.begin())) - 1;
    return glm::mix(curve[i], curve[i + 1], (x - knots[i]) / (knots[i + 1] - knots[i]));
}

Vector3f Fresnel::Dielectric(float c, bool from_inside) const
{
    const double n = from_inside ? substrate_ior : incident_ior;
    const double ratio = n / std::min(incident_ior, substrate_ior);
    const double sine2 = ratio * ratio * std::max(0.0, 1 - double(c) * c);
    if (sine2 >= 1 && incident_ior != substrate_ior)
        return Vector3f(1);
    return Lookup(outside, float(std::sqrt(std::max(0.0, 1 - sine2))));
}
Vector3f Fresnel::Metal(float c) const
{
    return Lookup(metal, c);
}
}
