/*
    Created by Yinghao He on 2026-10-25
*/
#include "MetalOptics.hpp"

namespace {

void CheckUnit(float value, const char* name)
{
    if (!std::isfinite(value) || value < 0 || value > 1)
        throw std::invalid_argument(std::string("Metal migration: invalid ") + name);
}

struct RoughnessPair {
    float roughness, anisotropy;
    bool swap;
};

RoughnessPair ConvertRoughness(float u, float v)
{
    CheckUnit(u, "roughness U");
    CheckUnit(v, "roughness V");
    if (u <= 1e-6f && v <= 1e-6f) return {0, 0, false};
    const float au = std::max(u * u, 1e-4f);
    const float av = std::max(v * v, 1e-4f);
    // ax^2 + ay^2 = 2*r^4 in OpenPBR's parameterization.
    return {std::pow((au * au + av * av) * 0.5f, 0.25f),
            1 - std::min(au, av) / std::max(au, av), av > au};
}

// Packed R/G are the new roughness/anisotropy, B flags the frame rotation.
class RoughnessTexture final : public Texture {
public:
    RoughnessTexture(SurfaceScalar u, SurfaceScalar v)
        : Texture(TextureType::DERIVED), u(std::move(u)), v(std::move(v)) {}
    Vector3f GetColor(float x, float y) const override {
        const auto result = ConvertRoughness(u.Evaluate({x, y}), v.Evaluate({x, y}));
        return {result.roughness, result.anisotropy, result.swap ? 1.0f : 0.0f};
    }
private:
    SurfaceScalar u, v;
};

class RotatedTangentTexture final : public Texture {
public:
    RotatedTangentTexture(std::shared_ptr<Texture> roughness, std::shared_ptr<Texture> tangent)
        : Texture(TextureType::DERIVED), roughness(std::move(roughness)), tangent(std::move(tangent)) {}
    Vector3f GetColor(float u, float v) const override {
        Vector3f direction = tangent ? tangent->GetColor(u, v) * 2.0f - Vector3f(1)
                                     : Vector3f(1, 0, 0);
        if (!std::isfinite(direction.x) || !std::isfinite(direction.y) ||
            direction.x * direction.x + direction.y * direction.y < 1e-12f)
            direction = Vector3f(1, 0, 0);
        if (roughness->GetColor(u, v).z > 0.5f)
            direction = Vector3f(-direction.y, direction.x, 0);
        return direction * 0.5f + Vector3f(0.5f);
    }
private:
    std::shared_ptr<Texture> roughness, tangent;
};

Vector3f EdgeTint(const Vector3f& f0, const Vector3f& f82)
{
    constexpr float c = 1.0f / 7.0f;
    const float schlick = std::pow(1 - c, 5.0f);
    return glm::clamp(f82 / (f0 + (Vector3f(1) - f0) * schlick), Vector3f(0), Vector3f(1));
}

class EdgeTintTexture final : public Texture {
public:
    EdgeTintTexture(SurfaceColor tint, Vector3f f0, Vector3f f82)
        : Texture(TextureType::DERIVED), tint(std::move(tint)), f0(f0), f82(f82) {}
    Vector3f GetColor(float u, float v) const override {
        const Vector3f color = tint.Evaluate({u, v});
        for (int c = 0; c < 3; ++c) CheckUnit(color[c], "tint map");
        return EdgeTint(color * f0, color * f82);
    }
private:
    SurfaceColor tint;
    Vector3f f0, f82;
};

} // namespace

Vector3f MetalOptics::Fresnel(float cosine) const
{
    if (!std::isfinite(cosine)) throw std::invalid_argument("Metal migration: nonfinite cosine");
    const double c = glm::clamp(cosine, 0.0f, 1.0f);
    const double c2 = c * c, s2 = 1 - c2;
    Vector3f result;
    for (int channel = 0; channel < 3; ++channel) {
        const double n = eta[channel], extinction = k[channel];
        if (!std::isfinite(n) || !std::isfinite(extinction) || n <= 0 || extinction < 0)
            throw std::invalid_argument("Metal migration: eta must be positive and k nonnegative");
        if (n == 1 && extinction == 0) { result[channel] = 0; continue; }
        const double t = n * n - extinction * extinction - s2;
        const double a2b2 = std::hypot(t, 2 * n * extinction);
        const double a = std::sqrt(std::max(0.0, (a2b2 + t) * 0.5));
        const double t1 = a2b2 + c2, t2 = 2 * c * a;
        const double t3 = a2b2 * c2 + s2 * s2, t4 = t2 * s2;
        const double rs = (t1 - t2) / (t1 + t2);
        result[channel] = float(std::clamp(0.5 * rs * (1 + (t3 - t4) / (t3 + t4)), 0.0, 1.0));
    }
    return result;
}

void SetAnisotropicRoughness(OpenPBRParameters& p, SurfaceScalar u, SurfaceScalar v)
{
    CheckUnit(u.value, "roughness U multiplier");
    CheckUnit(v.value, "roughness V multiplier");
    if (u.channel < 0 || u.channel > 2 || v.channel < 0 || v.channel > 2)
        throw std::invalid_argument("Metal migration: invalid roughness channel");
    if (!u.texture && !v.texture) {
        const auto result = ConvertRoughness(u.value, v.value);
        p.specular_roughness = result.roughness;
        p.specular_roughness.texture.reset();
        p.specular_roughness_anisotropy = result.anisotropy;
        p.specular_roughness_anisotropy.texture.reset();
        if (!result.swap) return;
    }
    const auto packed = std::make_shared<RoughnessTexture>(u, v);
    if (u.texture || v.texture) {
        p.specular_roughness = {1.0f};
        p.specular_roughness.texture = packed;
        p.specular_roughness.channel = 0;
        p.specular_roughness_anisotropy = {1.0f};
        p.specular_roughness_anisotropy.texture = packed;
        p.specular_roughness_anisotropy.channel = 1;
    }
    p.geometry_tangent = std::make_shared<RotatedTangentTexture>(packed, p.geometry_tangent);
}

OpenPBRParameters MetalOptics::ToOpenPBR(SurfaceScalar u, SurfaceScalar v, SurfaceColor tint) const
{
    for (int c = 0; c < 3; ++c) CheckUnit(tint.value[c], "tint");
    const Vector3f f0 = Fresnel(1), f82 = Fresnel(1.0f / 7.0f);
    OpenPBRParameters p;
    p.base_metalness = 1;
    p.base_color = {tint.value * f0, tint.texture};
    p.specular_color = tint.texture
        ? SurfaceColor{Vector3f(1), std::make_shared<EdgeTintTexture>(tint, f0, f82)}
        : SurfaceColor{EdgeTint(tint.value * f0, tint.value * f82)};
    SetAnisotropicRoughness(p, u, v);
    return p;
}

OpenPBRParameters MetalOptics::FromSpectra(const PiecewiseLinearSpectrum& eta_spec,
                                           const PiecewiseLinearSpectrum& k_spec,
                                           SurfaceScalar u,
                                           SurfaceScalar v,
                                           SurfaceColor tint)
{
    for (int c = 0; c < 3; ++c) CheckUnit(tint.value[c], "tint");
    Spectra::Init();
    auto eval_spectral_fresnel_rgb = [&](double cosine) -> Vector3f {
        const double c = std::clamp(cosine, 0.0, 1.0);
        const double c2 = c * c, s2 = 1.0 - c2;
        Vector3d xyz(0.0);
        for (int i = 0; i < 471; ++i) {
            const float wl = LambdaMin + float(i);
            const double w = (i == 0 || i == 470) ? 0.5 : 1.0;
            const double n = std::max(1e-6, double(eta_spec(wl)));
            const double ext = std::max(0.0, double(k_spec(wl)));
            double refl = 0.0;
            if (!(n == 1.0 && ext == 0.0)) {
                const double t = n * n - ext * ext - s2;
                const double a2b2 = std::hypot(t, 2.0 * n * ext);
                const double a = std::sqrt(std::max(0.0, (a2b2 + t) * 0.5));
                const double t1 = a2b2 + c2, t2 = 2.0 * c * a;
                const double t3 = a2b2 * c2 + s2 * s2, t4 = t2 * s2;
                const double rs = (t1 - t2) / (t1 + t2);
                refl = std::clamp(0.5 * rs * (1.0 + (t3 - t4) / (t3 + t4)), 0.0, 1.0);
            }
            const double illum = refl * double(Spectra::EvalD65(wl)) * w;
            xyz.x += illum * double(Spectra::EvalCIEX(wl));
            xyz.y += illum * double(Spectra::EvalCIEY(wl));
            xyz.z += illum * double(Spectra::EvalCIEZ(wl));
        }
        xyz /= double(CIE_Y_integral);
        return glm::clamp(Spectra::XYZToLinearSRGB(Vector3f(xyz)), Vector3f(0.0f), Vector3f(1.0f));
    };

    const Vector3f f0 = eval_spectral_fresnel_rgb(1.0);
    const Vector3f f82 = eval_spectral_fresnel_rgb(1.0 / 7.0);
    OpenPBRParameters p;
    p.base_metalness = 1.0f;
    p.base_color = {tint.value * f0, tint.texture};
    p.specular_color = tint.texture
        ? SurfaceColor{Vector3f(1.0f), std::make_shared<EdgeTintTexture>(tint, f0, f82)}
        : SurfaceColor{EdgeTint(tint.value * f0, tint.value * f82)};
    SetAnisotropicRoughness(p, u, v);
    return p;
}
