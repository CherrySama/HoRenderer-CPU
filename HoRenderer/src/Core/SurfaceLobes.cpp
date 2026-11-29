/*
    Created by Yinghao He on 2025-06-22
*/
// EON and LTC fuzz adapted from MaterialX (Apache-2.0); see
// third_party/MaterialX-NOTICE.md. GGX quadrature and sampling are local code.
#include "SurfaceLobes.hpp"
#include "FilmFresnel.hpp"
#include <bit>
#include <mutex>

namespace SurfaceLobes {
namespace {
float Square(float x)
{
    return x * x;
}
float Pow5(float x)
{
    return x * x * x * x * x;
}
Vector2f GGXAlpha(float roughness, float anisotropy)
{
    const float aspect = 1.0f - anisotropy;
    const float ax = roughness * roughness * std::sqrt(2.0f / (1.0f + aspect * aspect));
    return glm::max(Vector2f(ax, aspect * ax), Vector2f(1e-4f));
}
// All GGX angular tables share the same cosine/azimuth grid and interpolation.
// Scalar/vector storage remains usable for double-precision quadrature above it.
template <typename T>
T InterpolateAngularTable(const std::vector<T>& values, const Vector3f& view, int cosine_bins, int azimuth_bins)
{
    const float cosine = std::sqrt(glm::clamp(view.z, 0.0f, 1.0f)) * cosine_bins;
    const float azimuth = std::atan2(std::abs(view.y), std::abs(view.x)) * (2.0f / PI) * azimuth_bins;
    const int row = std::min(int(cosine), cosine_bins - 1);
    const int column = std::min(int(azimuth), azimuth_bins - 1);
    auto at = [&](int x, int y) { return values[x * (azimuth_bins + 1) + y]; };
    return glm::mix(glm::mix(at(row, column), at(row, column + 1), azimuth - column),
                    glm::mix(at(row + 1, column), at(row + 1, column + 1), azimuth - column), cosine - row);
}

constexpr float Fujii1 = 0.5f - 2.0f / (3.0f * PI);
constexpr float Fujii2 = 2.0f / 3.0f - 28.0f / (15.0f * PI);

float AverageDielectricFresnel(float ior)
{
    static std::mutex mutex;
    static std::map<float, float> cache;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = cache.find(ior);
        if (found != cache.end())
            return found->second;
    }
    float result = 0;
    constexpr int Samples = 4096;
    for (int j = 0; j < Samples; ++j) {
        const float c = (j + .5f) / Samples;
        result += 2 * c * DielectricFresnel(c, ior) / Samples;
    }
    std::lock_guard<std::mutex> lock(mutex);
    if (cache.size() >= 4096)
        cache.erase(cache.begin());
    return cache.emplace(ior, result).first->second;
}

float FujiiAlbedo(float cosine, float roughness)
{
    const float c = glm::clamp(cosine, 0.0f, 1.0f);
    const float s = std::sqrt(std::max(0.0f, 1.0f - c * c));
    // (1 - sin(theta)^3) / cos(theta), rearranged for grazing stability.
    const float ratio = c * (1.0f + s + s * s) / (1.0f + s);
    const float g = s * (std::acos(c) - s * c) + 2.0f * (s * ratio - s) / 3.0f;
    return (1.0f + roughness * g * INV_PI) / (1.0f + Fujii1 * roughness);
}
}

float DielectricFresnel(double cosine, double relative_ior)
{
    if (relative_ior == 1.0f)
        return 0.0f;
    const double c = std::clamp(cosine, 0.0, 1.0);
    const double sin_t2 = (1.0 - c * c) / (relative_ior * relative_ior);
    if (sin_t2 >= 1.0f)
        return 1.0f;
    const double ct = std::sqrt(1.0 - sin_t2);
    const double rs = (c - relative_ior * ct) / (c + relative_ior * ct);
    const double rp = (relative_ior * c - ct) / (relative_ior * c + ct);
    return 0.5f * (rs * rs + rp * rp);
}

float ModulatedIOR(double eta, double weight)
{
    const double root = std::clamp(std::sqrt(weight) * (eta - 1) / (eta + 1), -0.999999, 0.999999);
    return float((1 + root) / (1 - root));
}

Vector3f CosineSample(const Vector2f& u)
{
    const float r = std::sqrt(u.x);
    const float phi = 2.0f * PI * u.y;
    return Vector3f(r * std::cos(phi), r * std::sin(phi), std::sqrt(std::max(0.0f, 1.0f - u.x)));
}

GGXReflection::GGXReflection(float roughness, float anisotropy, float relative_ior,
                             std::shared_ptr<const ThinFilm::Fresnel> film, bool preintegrate)
    : ior(relative_ior), average_fresnel(0.0f), delta(roughness == 0.0f), film(std::move(film))
{
    // Exactly zero roughness is discrete; nonzero widths have a numerical floor.
    alpha = GGXAlpha(roughness, anisotropy);
    dynamic = !preintegrate;
    average_fresnel = AverageDielectricFresnel(ior);
    if (delta || dynamic)
        return;
    constexpr int Samples = 4096;

    // Constant material controls allow accurate, deterministic quadrature once
    // at construction, rather than a fitted isotropic albedo at every hit.
    // Azimuth symmetry reduces the anisotropic table to the first quadrant.
    albedo.resize((CosineBins + 1) * (AzimuthBins + 1));
    edge_albedo.resize(albedo.size());
    interface_loss.resize(albedo.size());
    if (this->film) {
        film_albedo.resize(albedo.size());
        film_metal_albedo.resize(albedo.size());
        for (auto& loss : film_loss)
            loss.resize(albedo.size());
    }
    const bool isotropic = alpha.x == alpha.y;
    for (int m = 0; m <= CosineBins; ++m) {
        const float mu = std::max(1e-5f, Square(float(m) / CosineBins));
        const float sine = std::sqrt(std::max(0.0f, 1.0f - mu * mu));
        for (int p = 0; p <= AzimuthBins; ++p) {
            if (isotropic && p > 0) {
                albedo[m * (AzimuthBins + 1) + p] = albedo[m * (AzimuthBins + 1)];
                edge_albedo[m * (AzimuthBins + 1) + p] = edge_albedo[m * (AzimuthBins + 1)];
                interface_loss[m * (AzimuthBins + 1) + p] = interface_loss[m * (AzimuthBins + 1)];
                if (this->film) {
                    film_albedo[m * (AzimuthBins + 1) + p] = film_albedo[m * (AzimuthBins + 1)];
                    film_metal_albedo[m * (AzimuthBins + 1) + p] = film_metal_albedo[m * (AzimuthBins + 1)];
                    for (auto& loss : film_loss)
                        loss[m * (AzimuthBins + 1) + p] = loss[m * (AzimuthBins + 1)];
                }
                continue;
            }
            const float phi = 0.5f * PI * p / AzimuthBins;
            const Vector3f v(sine * std::cos(phi), sine * std::sin(phi), mu);
            Vector3d sum(0.0);
            double edge_sum = 0.0;
            Vector2d interface_sum(0.0);
            Vector3d film_sum(0), metal_sum(0);
            std::array<Vector3d, 2> film_interface_sum{Vector3d(0), Vector3d(0)};
            for (int j = 0; j < Samples; ++j) {
                const Vector2f u((j + 0.5f) / Samples, float(std::fmod((j + 0.5) * 0.6180339887498948482, 1.0)));
                const Vector3f h = SampleNormal(v, u);
                const Vector3f l = glm::reflect(-v, h);
                const float vh = glm::clamp(glm::dot(v, h), 0.0f, 1.0f);
                const float lambda_v = Lambda(v);
                for (int side = 0; side < 2; ++side) {
                    const double eta = side ? 1.0 / double(ior) : double(ior);
                    if (this->film) {
                        const Vector3f f = FilmFresnel(vh, side);
                        if (l.z > 0)
                            film_interface_sum[side] += Vector3d(f * MaskingWeight(v, l));
                        const Vector3f t = glm::refract(-v, h, float(1 / eta));
                        if (t.z < 0)
                            film_interface_sum[side] += Vector3d((Vector3f(1) - f) * MaskingWeight(v, t));
                    }
                    if (eta == 1.0) {
                        interface_sum[side] += 1.0;
                        continue;
                    }
                    const float f = DielectricFresnel(vh, eta);
                    if (l.z > 0.0f)
                        interface_sum[side] += f * (1.0f + lambda_v) / (1.0f + lambda_v + Lambda(l));
                    const Vector3f t = glm::refract(-v, h, float(1.0 / eta));
                    if (t.z < 0.0f)
                        interface_sum[side] += (1.0f - f) * (1.0f + lambda_v) / (1.0f + lambda_v + Lambda(t));
                }
                // VNDF can reflect below the surface. These samples are absorption,
                // not resampled/renormalized, both here and in path sampling.
                if (l.z <= 0.0f)
                    continue;
                const float weight = (1.0f + Lambda(v)) / (1.0f + Lambda(v) + Lambda(l));
                sum += Vector3d(weight, weight * Pow5(1.0f - vh), weight * Fresnel(vh));
                edge_sum += weight * vh * Pow5(1.0f - vh) * (1.0f - vh);
                if (this->film) {
                    film_sum += Vector3d(weight * FilmFresnel(vh));
                    metal_sum += Vector3d(weight * FilmMetalFresnel(vh));
                }
            }
            albedo[m * (AzimuthBins + 1) + p] =
                glm::clamp(Vector3f(sum / double(Samples)), Vector3f(0.0f), Vector3f(1.0f));
            edge_albedo[m * (AzimuthBins + 1) + p] = float(edge_sum / Samples);
            interface_loss[m * (AzimuthBins + 1) + p] =
                glm::clamp(Vector2f(1.0) - Vector2f(interface_sum / double(Samples)), Vector2f(0.0f), Vector2f(1.0f));
            if (this->film) {
                const int index = m * (AzimuthBins + 1) + p;
                film_albedo[index] = Vector3f(film_sum / double(Samples));
                film_metal_albedo[index] = Vector3f(metal_sum / double(Samples));
                for (int side = 0; side < 2; ++side)
                    film_loss[side][index] = glm::clamp(
                        Vector3f(1) - Vector3f(film_interface_sum[side] / double(Samples)), Vector3f(0), Vector3f(1));
            }
        }
    }
    // Integrate the interpolated loss table, not a different quadrature model.
    // The azimuth interpolation is piecewise linear, so trapezoidal integration
    // over its knots is exact. Midpoints resolve the cosine interpolation.
    for (int m = 0; m < Samples; ++m) {
        const float mu = (m + 0.5f) / Samples;
        const float sine = std::sqrt(1.0f - mu * mu);
        for (int p = 0; p <= AzimuthBins; ++p) {
            const float phi = 0.5f * PI * p / AzimuthBins;
            const Vector3f v(sine * std::cos(phi), sine * std::sin(phi), mu);
            const float weight = 2.0f * mu / Samples / AzimuthBins * ((p == 0 || p == AzimuthBins) ? 0.5f : 1.0f);
            interface_loss_average += weight * Vector2f(InterfaceLoss(v, false), InterfaceLoss(v, true));
            reflection_loss_average += weight * (1.0f - Albedo(v).reflector);
            if (this->film)
                for (int side = 0; side < 2; ++side)
                    film_loss_average[side] += weight * FilmInterfaceLoss(v, side);
        }
    }
}

GGXReflection::GGXReflection(float roughness, float anisotropy, float relative_ior, const GGXReflection& lo,
                             const GGXReflection& hi, float t)
    : lower(&lo), upper(&hi), blend(t), alpha(GGXAlpha(roughness, anisotropy)), ior(relative_ior),
      average_fresnel(lo.average_fresnel), delta(roughness == 0.0f),
      interface_loss_average(glm::mix(lo.interface_loss_average, hi.interface_loss_average, t)),
      reflection_loss_average(glm::mix(lo.reflection_loss_average, hi.reflection_loss_average, t)), film(lo.film)
{
    for (int side = 0; side < 2; ++side)
        film_loss_average[side] = glm::mix(lo.film_loss_average[side], hi.film_loss_average[side], t);
}

GGXRoughnessTable::GGXRoughnessTable(float roughness, float anisotropy, float ior, bool textured,
                                     std::shared_ptr<const ThinFilm::Fresnel> film)
    : constant_roughness(roughness), anisotropy(anisotropy), ior(ior)
{
    slices.reserve(textured ? RoughnessBins + 1 : 1);
    if (!textured)
        slices.emplace_back(roughness, anisotropy, ior, film);
    else
        for (int i = 0; i <= RoughnessBins; ++i) {
            // Keep the delta endpoint separate from the finite-width alpha floor.
            // Quadratic spacing resolves sharp changes near smooth/critical angles.
            const float root = 0.01f + 0.99f * float(i - 1) / (RoughnessBins - 1);
            slices.emplace_back(i == 0 ? 0.0f : root * root, anisotropy, ior, film);
        }
}

GGXReflection GGXRoughnessTable::At(float roughness) const&
{
    if (slices.size() == 1)
        return GGXReflection(constant_roughness, anisotropy, ior, slices.front(), slices.front(), 0.0f);
    const float r = glm::clamp(roughness, 0.0f, 1.0f);
    if (r == 0.0f)
        return GGXReflection(r, anisotropy, ior, slices[0], slices[0], 0.0f);
    const float index = glm::clamp(1.0f + (std::sqrt(std::max(r, 0.0001f)) - 0.01f) * (RoughnessBins - 1) / 0.99f, 1.0f,
                                   float(RoughnessBins));
    const int lo = std::min(int(index), RoughnessBins - 1);
    return GGXReflection(r, anisotropy, ior, slices[lo], slices[lo + 1], index - lo);
}

float GGXReflection::Distribution(const Vector3f& h) const
{
    if (h.z <= 0.0f)
        return 0.0f;
    const float d = Square(h.x / alpha.x) + Square(h.y / alpha.y) + h.z * h.z;
    return 1.0f / (PI * alpha.x * alpha.y * d * d);
}

float GGXReflection::Lambda(const Vector3f& w) const
{
    const float slope2 = Square(alpha.x * w.x) + Square(alpha.y * w.y);
    return 0.5f * (std::sqrt(1.0f + slope2 / (w.z * w.z)) - 1.0f);
}

GGXReflection::Moments GGXReflection::Integrand(const Vector3f& v, const Vector2f& u) const
{
    Moments m;
    const auto h = SampleNormal(v, u), l = glm::reflect(-v, h);
    const float vh = glm::clamp(glm::dot(v, h), 0.0f, 1.0f);
    const float reflected = l.z > 0 ? MaskingWeight(v, l) : 0;
    const float grazing = Pow5(1 - vh);
    m.albedo = Vector3f(reflected, reflected * grazing, reflected * Fresnel(vh));
    m.edge = reflected * vh * grazing * (1 - vh);
    if (film) {
        m.film_albedo = reflected * FilmFresnel(vh);
        m.metal_albedo = reflected * FilmMetalFresnel(vh);
    }
    for (int side = 0; side < 2; ++side) {
        const double eta = side ? 1.0 / double(ior) : double(ior);
        const auto t = glm::refract(-v, h, float(1 / eta));
        const float transmitted = t.z < 0 ? MaskingWeight(v, t) : 0;
        const float f = DielectricFresnel(vh, eta);
        m.loss[side] = eta == 1 ? 0 : glm::clamp(1 - f * reflected - (1 - f) * transmitted, 0.0f, 1.0f);
        if (film) {
            const auto f = FilmFresnel(vh, side);
            m.film_loss[side] =
                glm::clamp(Vector3f(1) - f * reflected - (Vector3f(1) - f) * transmitted, Vector3f(0), Vector3f(1));
        }
    }
    return m;
}

const GGXReflection::Moments& GGXReflection::Measure(const Vector3f& v) const
{
    if (measured_view && v == last_view)
        return last_moments;
    using Key = std::array<uint64_t, 6>;
    static std::mutex cache_mutex;
    static std::map<Key, Moments> cache;
    constexpr int Samples = 2048;
    const bool isotropic = alpha.x == alpha.y;
    auto knot = [&](int cosine_bin, int azimuth_bin) {
        if (isotropic)
            azimuth_bin = 0;
        const Key key{std::bit_cast<uint32_t>(alpha.x),
                      std::bit_cast<uint32_t>(alpha.y),
                      std::bit_cast<uint32_t>(ior),
                      film ? film->CacheId() : 0,
                      uint64_t(cosine_bin),
                      uint64_t(azimuth_bin)};
        {
            std::lock_guard<std::mutex> lock(cache_mutex);
            const auto found = cache.find(key);
            if (found != cache.end())
                return found->second;
        }
        const float mu = std::max(1e-5f, Square(float(cosine_bin) / CosineBins));
        const float sine = std::sqrt(std::max(0.0f, 1 - mu * mu));
        const float phi = .5f * PI * azimuth_bin / AzimuthBins;
        const Vector3f view(sine * std::cos(phi), sine * std::sin(phi), mu);
        Moments sum;
        for (int i = 0; i < Samples; ++i) {
            const Vector2f u((i + .5f) / Samples, float(std::fmod((i + .5) * .6180339887498948482, 1.0)));
            const auto sample = Integrand(view, u);
            sum.albedo += sample.albedo / float(Samples);
            sum.edge += sample.edge / float(Samples);
            sum.loss += sample.loss / float(Samples);
            sum.film_albedo += sample.film_albedo / float(Samples);
            sum.metal_albedo += sample.metal_albedo / float(Samples);
            for (int side = 0; side < 2; ++side)
                sum.film_loss[side] += sample.film_loss[side] / float(Samples);
        }
        std::lock_guard<std::mutex> lock(cache_mutex);
        const auto found = cache.find(key);
        if (found != cache.end())
            return found->second;
        if (cache.size() >= 65536)
            cache.erase(cache.begin());
        return cache.emplace(key, sum).first->second;
    };
    const float m = std::sqrt(glm::clamp(v.z, 0.0f, 1.0f)) * CosineBins;
    const float p = std::atan2(std::abs(v.y), std::abs(v.x)) * (2.0f / PI) * AzimuthBins;
    const int mi = std::min(int(m), CosineBins - 1), pi = std::min(int(p), AzimuthBins - 1);
    auto mix = [](const Moments& a, const Moments& b, float t) {
        Moments result;
        result.albedo = glm::mix(a.albedo, b.albedo, t);
        result.edge = glm::mix(a.edge, b.edge, t);
        result.loss = glm::mix(a.loss, b.loss, t);
        result.film_albedo = glm::mix(a.film_albedo, b.film_albedo, t);
        result.metal_albedo = glm::mix(a.metal_albedo, b.metal_albedo, t);
        for (int side = 0; side < 2; ++side)
            result.film_loss[side] = glm::mix(a.film_loss[side], b.film_loss[side], t);
        return result;
    };
    const auto lower = mix(knot(mi, pi), knot(mi, pi + 1), p - pi);
    const auto upper = mix(knot(mi + 1, pi), knot(mi + 1, pi + 1), p - pi);
    last_view = v;
    last_moments = mix(lower, upper, m - mi);
    measured_view = true;
    return last_moments;
}

void GGXReflection::MeasureAverages() const
{
    if (!dynamic || delta || measured_averages)
        return;
    using Key = std::array<uint64_t, 4>;
    struct Averages {
        Vector2f interface{0};
        float reflection = 0;
        std::array<Vector3f, 2> film{Vector3f(0), Vector3f(0)};
    };
    static std::mutex cache_mutex;
    static std::map<Key, Averages> cache;
    const Key key{std::bit_cast<uint32_t>(alpha.x), std::bit_cast<uint32_t>(alpha.y), std::bit_cast<uint32_t>(ior),
                  film ? film->CacheId() : 0};
    {
        std::lock_guard<std::mutex> lock(cache_mutex);
        const auto found = cache.find(key);
        if (found != cache.end()) {
            interface_loss_average = found->second.interface;
            reflection_loss_average = found->second.reflection;
            film_loss_average = found->second.film;
            measured_averages = true;
            return;
        }
    }
    // Joint quadrature over cosine-weighted views and visible microfacets avoids
    // building an entire angular table for one textured shading point.
    constexpr int Samples = 8192;
    static const auto points = [] {
        std::array<glm::vec4, Samples> result;
        for (int i = 0; i < Samples; ++i) {
            int dimension = 0;
            for (int base : {2, 3, 5, 7}) {
                double value = 0, scale = 1.0 / base;
                for (int index = i + 1; index; index /= base) {
                    value += (index % base) * scale;
                    scale /= base;
                }
                result[i][dimension++] = float(value);
            }
        }
        return result;
    }();
    for (const auto& u : points) {
        const auto v = CosineSample(Vector2f(u.x, u.y));
        const auto m = Integrand(v, Vector2f(u.z, u.w));
        interface_loss_average += m.loss / float(Samples);
        reflection_loss_average += (1 - m.albedo.x) / float(Samples);
        for (int side = 0; side < 2; ++side)
            film_loss_average[side] += m.film_loss[side] / float(Samples);
    }
    const Averages result{interface_loss_average, reflection_loss_average, film_loss_average};
    std::lock_guard<std::mutex> lock(cache_mutex);
    const auto found = cache.find(key);
    if (found != cache.end()) {
        interface_loss_average = found->second.interface;
        reflection_loss_average = found->second.reflection;
        film_loss_average = found->second.film;
    } else {
        if (cache.size() >= 4096)
            cache.erase(cache.begin());
        cache.emplace(key, result);
    }
    measured_averages = true;
}

float GGXReflection::AverageInterfaceLoss(bool inside) const
{
    MeasureAverages();
    return interface_loss_average[inside ? 1 : 0];
}
float GGXReflection::AverageReflectionLoss() const
{
    MeasureAverages();
    return reflection_loss_average;
}
Vector3f GGXReflection::FilmAverageInterfaceLoss(bool inside) const
{
    MeasureAverages();
    return film_loss_average[inside ? 1 : 0];
}

float GGXReflection::G1(const Vector3f& w) const
{
    return 1.0f / (1.0f + Lambda(w));
}

float GGXReflection::MaskingWeight(const Vector3f& v, const Vector3f& l) const
{
    if (delta)
        return 1;
    return (1 + Lambda(v)) / (1 + Lambda(v) + Lambda(l));
}

Vector3f GGXReflection::FilmFresnel(float c, bool inside) const
{
    return film->Dielectric(c, inside);
}
Vector3f GGXReflection::FilmMetalFresnel(float c) const
{
    return film->Metal(c);
}
Vector3f GGXReflection::FilmAverageFresnel(bool metallic) const
{
    return metallic ? film->AverageMetal() : film->AverageDielectric();
}

Vector3f GGXReflection::FilmAlbedo(const Vector3f& v, bool metallic) const
{
    if (delta)
        return metallic ? FilmMetalFresnel(v.z) : FilmFresnel(v.z);
    if (dynamic) {
        const auto& m = Measure(v);
        return metallic ? m.metal_albedo : m.film_albedo;
    }
    if (lower && lower == upper)
        return lower->FilmAlbedo(v, metallic);
    if (lower)
        return glm::mix(lower->FilmAlbedo(v, metallic), upper->FilmAlbedo(v, metallic), blend);
    return InterpolateAngularTable(metallic ? film_metal_albedo : film_albedo, v, CosineBins, AzimuthBins);
}

Vector3f GGXReflection::FilmInterfaceLoss(const Vector3f& v, bool inside) const
{
    if (delta)
        return Vector3f(0);
    if (dynamic)
        return Measure(v).film_loss[inside ? 1 : 0];
    if (lower && lower == upper)
        return lower->FilmInterfaceLoss(v, inside);
    if (lower)
        return glm::mix(lower->FilmInterfaceLoss(v, inside), upper->FilmInterfaceLoss(v, inside), blend);
    return InterpolateAngularTable(film_loss[inside ? 1 : 0], v, CosineBins, AzimuthBins);
}

SheetSample SampleFilmInterface(const GGXReflection& distribution, double eta, bool inside, const Vector3f& v,
                                const Vector2f& u, float branch)
{
    if (v.z <= 0)
        return {};
    const bool delta = distribution.IsDelta();
    const Vector3f loss = distribution.FilmInterfaceLoss(v, inside);
    const float pss = delta ? 1.0f : glm::clamp(1 - glm::compMax(loss), .05f, .95f);
    Vector3f l, weight;
    if (branch < pss) {
        const Vector3f h = delta ? Vector3f(0, 0, 1) : distribution.SampleNormal(v, u);
        const Vector3f f = distribution.FilmFresnel(glm::clamp(glm::dot(v, h), 0.0f, 1.0f), inside);
        const Vector3f t = Vector3f(1) - f;
        const float pr = glm::compMax(f) / (glm::compMax(f) + glm::compMax(t));
        const bool reflection = branch / pss < pr;
        l = reflection ? glm::reflect(-v, h) : glm::refract(-v, h, float(1 / eta));
        if (reflection ? l.z <= 0 : l.z >= 0)
            return {};
        weight = (reflection ? f / pr : t / float((1 - pr) * eta * eta)) * distribution.MaskingWeight(v, l) / pss;
    } else {
        l = CosineSample(u);
        const bool transmission = (branch - pss) / (1 - pss) < .5f;
        if (transmission)
            l = -l;
        const Vector3f other_loss =
            distribution.FilmInterfaceLoss(transmission ? -l : l, transmission ? !inside : inside);
        const Vector3f denominator = distribution.FilmAverageInterfaceLoss(inside) +
                                     float(eta * eta) * distribution.FilmAverageInterfaceLoss(!inside);
        for (int c = 0; c < 3; ++c)
            weight[c] = denominator[c] > 0 ? loss[c] * other_loss[c] / (denominator[c] * .5f * (1 - pss)) : 0;
    }
    if (l.z == 0)
        return {};
    return {l, weight / std::abs(l.z), 1.0f, delta};
}

Vector3f GGXReflection::Sample(const Vector3f& v, const Vector2f& u) const
{
    if (delta)
        return Vector3f(-v.x, -v.y, v.z);
    return glm::reflect(-v, SampleNormal(v, u));
}

Vector3f GGXReflection::SampleNormal(const Vector3f& v, const Vector2f& u) const
{
    // Heitz 2018 visible-normal sampling, in the anisotropic tangent frame.
    const Vector3f vh = glm::normalize(Vector3f(alpha.x * v.x, alpha.y * v.y, v.z));
    const float lensq = vh.x * vh.x + vh.y * vh.y;
    const Vector3f t1 = lensq > 0.0f ? Vector3f(-vh.y, vh.x, 0.0f) / std::sqrt(lensq) : Vector3f(1.0f, 0.0f, 0.0f);
    const Vector3f t2 = glm::cross(vh, t1);
    const float r = std::sqrt(u.x), phi = 2.0f * PI * u.y;
    const float x = r * std::cos(phi);
    const float s = 0.5f * (1.0f + vh.z);
    const float y = (1.0f - s) * std::sqrt(std::max(0.0f, 1.0f - x * x)) + s * r * std::sin(phi);
    const Vector3f nh = x * t1 + y * t2 + std::sqrt(std::max(0.0f, 1.0f - x * x - y * y)) * vh;
    return glm::normalize(Vector3f(alpha.x * nh.x, alpha.y * nh.y, std::max(0.0f, nh.z)));
}

float GGXReflection::Pdf(const Vector3f& v, const Vector3f& l) const
{
    if (delta || v.z <= 0.0f || l.z <= 0.0f)
        return 0.0f;
    return Distribution(glm::normalize(v + l)) * G1(v) / (4.0f * v.z);
}

float GGXReflection::Evaluate(const Vector3f& v, const Vector3f& l) const
{
    if (delta || v.z <= 0.0f || l.z <= 0.0f)
        return 0.0f;
    const float g = 1.0f / (1.0f + Lambda(v) + Lambda(l));
    return Distribution(glm::normalize(v + l)) * g / (4.0f * v.z * l.z);
}

GGXAlbedo GGXReflection::Albedo(const Vector3f& v) const
{
    if (delta)
        return {1.0f, Pow5(1.0f - v.z), Fresnel(v.z)};
    if (lower && lower == upper)
        return lower->Albedo(v);
    if (lower) {
        const auto lo = lower->Albedo(v), hi = upper->Albedo(v);
        return {glm::mix(lo.reflector, hi.reflector, blend), glm::mix(lo.grazing, hi.grazing, blend),
                glm::mix(lo.dielectric, hi.dielectric, blend)};
    }
    const Vector3f moments = dynamic ? Measure(v).albedo : InterpolateAngularTable(albedo, v, CosineBins, AzimuthBins);
    return {moments.x, moments.y, moments.z};
}

float GGXReflection::EdgeTintAlbedo(const Vector3f& v) const
{
    if (delta)
        return v.z * Pow5(1.0f - v.z) * (1.0f - v.z);
    if (dynamic)
        return Measure(v).edge;
    if (lower && lower == upper)
        return lower->EdgeTintAlbedo(v);
    if (lower)
        return glm::mix(lower->EdgeTintAlbedo(v), upper->EdgeTintAlbedo(v), blend);
    return InterpolateAngularTable(edge_albedo, v, CosineBins, AzimuthBins);
}

float GGXReflection::InterfaceLoss(const Vector3f& v, bool inside) const
{
    if (delta || ior == 1.0f)
        return 0.0f;
    if (dynamic)
        return Measure(v).loss[inside ? 1 : 0];
    if (lower && lower == upper)
        return lower->InterfaceLoss(v, inside);
    if (lower)
        return glm::mix(lower->InterfaceLoss(v, inside), upper->InterfaceLoss(v, inside), blend);
    return InterpolateAngularTable(interface_loss, v, CosineBins, AzimuthBins)[inside ? 1 : 0];
}

InterfaceSample DielectricInterface::Sample(const Vector3f& v, const Vector2f& u, float branch) const
{
    if (v.z <= 0.0f)
        return {};
    const Vector3f h = IsDelta() ? Vector3f(0, 0, 1) : distribution.SampleNormal(v, u);
    const float f = Fresnel(glm::dot(v, h));
    const bool reflection = branch < f;
    const Vector3f l = reflection ? glm::reflect(-v, h) : glm::refract(-v, h, float(1.0 / eta));
    // Reject masked paths, without renormalizing the visible-normal distribution.
    if ((reflection && l.z <= 0.0f) || (!reflection && l.z >= 0.0f))
        return {};
    InterfaceSample result;
    result.direction = l;
    result.delta = IsDelta();
    if (result.delta) {
        result.pdf = reflection ? f : 1.0f - f;
        result.value = result.pdf / (std::abs(l.z) * (reflection ? 1.0f : eta * eta));
    } else {
        result.value = Evaluate(v, l, result.pdf);
    }
    return result;
}

float DielectricInterface::Evaluate(const Vector3f& v, const Vector3f& l, float& pdf) const
{
    pdf = 0.0f;
    if (IsDelta() || v.z <= 0.0f || l.z == 0.0f)
        return 0.0f;
    const bool reflection = l.z > 0.0f;
    // Transmission half vectors nearly cancel near index matching; Fresnel is
    // also ill-conditioned near the critical angle. Retain double intermediates.
    // Float-normalized directions can still have O(1e-7) length error, which
    // becomes significant in Fresnel transmission near the critical angle.
    const Vector3d vd = glm::normalize(Vector3d(v)), ld = glm::normalize(Vector3d(l));
    Vector3d hd = vd + (reflection ? ld : eta * ld);
    if (glm::dot(hd, hd) == 0.0)
        return 0.0f;
    hd = glm::normalize(hd);
    if (hd.z < 0.0)
        hd = -hd;
    const Vector3f h(hd);
    const double vh = glm::dot(vd, hd), lh = glm::dot(ld, hd);
    if (vh <= 0.0f || (reflection ? lh <= 0.0f : lh >= 0.0f))
        return 0.0f;
    const float f = Fresnel(vh);
    if (reflection) {
        pdf = f * distribution.Pdf(v, l);
        return f * distribution.Evaluate(v, l);
    }
    const double denominator = vh + eta * lh;
    if (denominator == 0.0f)
        return 0.0f;
    const float d = distribution.Distribution(h);
    const float g = 1.0f / (1.0f + distribution.Lambda(v) + distribution.Lambda(l));
    const double jacobian = std::abs(eta * eta * lh / (denominator * denominator));
    pdf = (1.0f - f) * d * distribution.G1(v) * vh / v.z * jacobian;
    // The eta^2 BTDF Jacobian is canceled by 1/eta^2 for radiance transport.
    return (1.0f - f) * d * g * std::abs(vh * lh / (v.z * l.z)) / (denominator * denominator);
}

float CompensatedDielectric::SingleProbability(const Vector3f& v) const
{
    if (IsDelta())
        return 1.0f;
    // The multiple-scattering term is proportional to this directional loss.
    // Polished glass can have zero loss; in that case only single scattering
    // contributes. Keep a small cosine proposal when the fitted loss is positive.
    const float loss = distribution.InterfaceLoss(v, inside);
    return loss > 0.0f ? glm::clamp(1.0f - loss, 0.05f, 0.999f) : 1.0f;
}

float CompensatedDielectric::TransmissionProbability() const
{
    const float a = distribution.AverageInterfaceLoss(inside);
    const float b = distribution.AverageInterfaceLoss(!inside);
    return a + b > 0.0f ? b / (a + b) : 0.5f;
}

float CompensatedDielectric::Evaluate(const Vector3f& v, const Vector3f& l, float& pdf) const
{
    const float ss = single.Evaluate(v, l, pdf);
    if (IsDelta() || v.z <= 0.0f || l.z == 0.0f)
        return ss;
    const bool transmission = l.z < 0.0f;
    const float pss = SingleProbability(v), pt = TransmissionProbability();
    pdf = pss * pdf + (1.0f - pss) * (transmission ? pt : 1.0f - pt) * std::abs(l.z) * INV_PI;
    const float denominator =
        distribution.AverageInterfaceLoss(inside) + Eta() * Eta() * distribution.AverageInterfaceLoss(!inside);
    // D_i = cosine-weighted average of side i's missing energy d_i.
    // f_ms(i,j) = d_i(v) d_j(l) / [pi (D_i + eta_ij^2 D_j)].
    // For reflection the denominator still includes the opposite escape side.
    // Integrating reflection + eta^2 transmission recovers d_i(v); reversing
    // transmission multiplies radiance f by eta^2, as required by reciprocity.
    if (denominator <= 0.0f)
        return ss;
    const float loss_v = distribution.InterfaceLoss(v, inside);
    const float loss_l = distribution.InterfaceLoss(transmission ? -l : l, transmission ? !inside : inside);
    return ss + loss_v * loss_l * INV_PI / denominator;
}

InterfaceSample CompensatedDielectric::Sample(const Vector3f& v, const Vector2f& u, float branch) const
{
    if (IsDelta())
        return single.Sample(v, u, branch);
    if (v.z <= 0.0f)
        return {};
    InterfaceSample result;
    const float pss = SingleProbability(v);
    if (branch < pss) {
        result = single.Sample(v, u, branch / pss);
        if (result.pdf <= 0.0f)
            return {};
    } else {
        result.direction = CosineSample(u);
        if ((branch - pss) / (1.0f - pss) < TransmissionProbability())
            result.direction = -result.direction;
    }
    result.value = Evaluate(v, result.direction, result.pdf);
    return result;
}

float SheetWeights::ReflectionProbability() const
{
    const float r = glm::compMax(reflection), t = glm::compMax(transmission);
    return r + t > 0.0f ? r / (r + t) : 0.5f;
}

SheetWeights ThinDielectric::Weights(float cosine) const
{
    const double c = std::clamp(double(cosine), 0.0, 1.0);
    const double f = DielectricFresnel(c, ior);
    if (f >= 1.0)
        return {Vector3f(1.0f), Vector3f(0.0f)};
    const double ct = std::sqrt(std::max(1e-16, 1.0 - (1.0 - c * c) / (double(ior) * ior)));
    SheetWeights result{};
    for (int channel = 0; channel < 3; ++channel) {
        // color specifies one traversal's normal-incidence absorption.
        const double a = std::pow(double(color[channel]), 1.0 / ct);
        const double denominator = 1.0 - f * f * a * a;
        const double transmitted = (1.0 - f) * (1.0 - f) * a / denominator;
        result.transmission[channel] = float(transmitted);
        result.reflection[channel] = float(f + transmitted * f * a);
    }
    return result;
}

Vector3f ThinDielectric::Evaluate(const Vector3f& v, const Vector3f& l, float& pdf) const
{
    pdf = 0.0f;
    if (IsDelta() || v.z <= 0.0f || l.z == 0.0f)
        return Vector3f(0.0f);
    const Vector3f reflected(l.x, l.y, std::abs(l.z));
    const Vector3f h = glm::normalize(v + reflected);
    const auto weights = Weights(glm::clamp(glm::dot(v, h), 0.0f, 1.0f));
    const float ev = distribution.Albedo(v).reflector;
    const float el = distribution.Albedo(reflected).reflector;
    const float average_loss = distribution.AverageReflectionLoss();
    const float multiple = average_loss > 0.0f ? (1.0f - ev) * (1.0f - el) * INV_PI / average_loss : 0.0f;
    const float kernel = distribution.Evaluate(v, reflected) + multiple;
    const float pss = glm::clamp(ev, 0.05f, 0.95f);
    const float pr = weights.ReflectionProbability();
    pdf = (pss * distribution.Pdf(v, reflected) + (1.0f - pss) * reflected.z * INV_PI) * (l.z > 0.0f ? pr : 1.0f - pr);
    return kernel * (l.z > 0.0f ? weights.reflection : weights.transmission);
}

SheetSample ThinDielectric::Sample(const Vector3f& v, const Vector2f& u, float branch) const
{
    if (v.z <= 0.0f)
        return {};
    SheetSample result;
    result.delta = IsDelta();
    Vector3f reflected;
    if (result.delta)
        reflected = Vector3f(-v.x, -v.y, v.z);
    else {
        const float pss = glm::clamp(distribution.Albedo(v).reflector, 0.05f, 0.95f);
        if (branch < pss) {
            reflected = distribution.Sample(v, u);
            branch /= pss;
            if (reflected.z <= 0.0f)
                return {};
        } else {
            reflected = CosineSample(u);
            branch = (branch - pss) / (1.0f - pss);
        }
    }
    const float cosine = result.delta ? v.z : glm::clamp(glm::dot(v, glm::normalize(v + reflected)), 0.0f, 1.0f);
    const auto weights = Weights(cosine);
    const float pr = weights.ReflectionProbability();
    const bool reflection = branch < pr;
    result.direction = reflected;
    if (!reflection)
        result.direction.z = -result.direction.z;
    if (result.delta) {
        result.pdf = reflection ? pr : 1.0f - pr;
        result.value = (reflection ? weights.reflection : weights.transmission) / std::abs(result.direction.z);
    } else
        result.value = Evaluate(v, result.direction, result.pdf);
    return result;
}

Vector3f EONAlbedo(float cosine, float roughness, const Vector3f& color)
{
    const float e = FujiiAlbedo(cosine, roughness);
    const float avg = (1.0f + Fujii2 * roughness) / (1.0f + Fujii1 * roughness);
    const Vector3f ms = color * color * avg / (Vector3f(1.0f) - color * (1.0f - avg));
    return glm::mix(ms, color, e);
}

Vector3f EON(const Vector3f& v, const Vector3f& l, float roughness, const Vector3f& color)
{
    if (v.z <= 0.0f || l.z <= 0.0f)
        return Vector3f(0.0f);
    const float s = glm::dot(v, l) - v.z * l.z;
    const float st = s > 0.0f ? s / std::max(v.z, l.z) : s;
    Vector3f result = color * (1.0f + roughness * st) / (1.0f + Fujii1 * roughness);
    if (roughness > 0.0f) {
        const float avg = (1.0f + Fujii2 * roughness) / (1.0f + Fujii1 * roughness);
        const Vector3f ms = color * color * avg / (Vector3f(1.0f) - color * (1.0f - avg));
        result += ms * std::max(0.0f, 1.0f - FujiiAlbedo(v.z, roughness)) *
                  std::max(0.0f, 1.0f - FujiiAlbedo(l.z, roughness)) / std::max(1e-7f, 1.0f - avg);
    }
    return result * INV_PI;
}

Fuzz::Fuzz(const Vector3f& v, float roughness)
{
    const float x = glm::clamp(v.z, 0.0f, 1.0f);
    const float y = glm::clamp(roughness, 0.01f, 1.0f);
    tangent = v.x * v.x + v.y * v.y > 0.0f ? glm::normalize(Vector3f(v.x, v.y, 0.0f)) : Vector3f(1.0f, 0.0f, 0.0f);
    bitangent = Vector3f(-tangent.y, tangent.x, 0.0f);
    const float s = y * (0.0206607f + 1.58491f * y) / (0.0379424f + y * (1.32227f + y));
    const float m = y * (-0.193854f + y * (-1.14885f + y * (1.7932f - 0.95943f * y * y))) / (0.046391f + y);
    const float o = y * (0.000654023f + (-0.0207818f + 0.119681f * y) * y) / (1.26264f + y * (-1.92021f + y));
    reflectance = glm::clamp(std::exp(-0.5f * Square((x - m) / s)) / (s * std::sqrt(2.0f * PI)) + o, 0.0f, 1.0f);
    a = (2.58126f * x + 0.813703f * y) * y / (1.0f + 0.310327f * x * x + 2.60994f * x * y);
    b = std::sqrt(1.0f - x) * (y - 1.0f) * y * y * y /
        (0.0000254053f + 1.71228f * x - 1.71506f * x * y + 1.34174f * y * y);
}

float Fuzz::Pdf(const Vector3f& l) const
{
    if (l.z <= 0.0f)
        return 0.0f;
    const Vector3f w(a * glm::dot(l, tangent) + b * l.z, a * glm::dot(l, bitangent), l.z);
    return l.z * INV_PI * Square(a / glm::dot(w, w));
}

Vector3f Fuzz::Sample(const Vector2f& u) const
{
    const Vector3f c = CosineSample(u);
    const Vector3f w = glm::normalize(Vector3f((c.x - b * c.z) / a, c.y / a, c.z));
    return tangent * w.x + bitangent * w.y + Vector3f(0.0f, 0.0f, w.z);
}
}
