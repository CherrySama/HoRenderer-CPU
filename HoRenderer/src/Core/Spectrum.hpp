/*
    Created for HoRenderer-CPU Spectral Pipeline (pbrt-v4 Hero Wavelength architecture)
*/
#pragma once

#include "Util.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <vector>

inline constexpr float LambdaMin = 360.0f;
inline constexpr float LambdaMax = 830.0f;
inline constexpr int NSpectrumSamples = 4;
inline constexpr float CIE_Y_integral = 106.856915f;

class SampledWavelengths;

class alignas(16) SampledSpectrum {
public:
    SampledSpectrum() = default;
    explicit constexpr SampledSpectrum(float c) : values{c, c, c, c} {}
    constexpr SampledSpectrum(float v0, float v1, float v2, float v3) : values{v0, v1, v2, v3} {}
    explicit constexpr SampledSpectrum(const std::array<float, NSpectrumSamples>& v) : values(v) {}

    constexpr float operator[](int i) const { return values[i]; }
    constexpr float& operator[](int i) { return values[i]; }

    constexpr SampledSpectrum& operator+=(const SampledSpectrum& s)
    {
        for (int i = 0; i < NSpectrumSamples; ++i)
            values[i] += s.values[i];
        return *this;
    }
    constexpr SampledSpectrum operator+(const SampledSpectrum& s) const
    {
        SampledSpectrum r = *this;
        return r += s;
    }
    constexpr SampledSpectrum& operator-=(const SampledSpectrum& s)
    {
        for (int i = 0; i < NSpectrumSamples; ++i)
            values[i] -= s.values[i];
        return *this;
    }
    constexpr SampledSpectrum operator-(const SampledSpectrum& s) const
    {
        SampledSpectrum r = *this;
        return r -= s;
    }
    friend constexpr SampledSpectrum operator-(float a, const SampledSpectrum& s)
    {
        SampledSpectrum r;
        for (int i = 0; i < NSpectrumSamples; ++i)
            r.values[i] = a - s.values[i];
        return r;
    }
    friend constexpr SampledSpectrum operator+(float a, const SampledSpectrum& s)
    {
        SampledSpectrum r;
        for (int i = 0; i < NSpectrumSamples; ++i)
            r.values[i] = a + s.values[i];
        return r;
    }
    constexpr SampledSpectrum operator+(float a) const
    {
        SampledSpectrum r = *this;
        for (int i = 0; i < NSpectrumSamples; ++i)
            r.values[i] += a;
        return r;
    }
    constexpr SampledSpectrum operator-(float a) const
    {
        SampledSpectrum r = *this;
        for (int i = 0; i < NSpectrumSamples; ++i)
            r.values[i] -= a;
        return r;
    }
    constexpr SampledSpectrum& operator*=(const SampledSpectrum& s)
    {
        for (int i = 0; i < NSpectrumSamples; ++i)
            values[i] *= s.values[i];
        return *this;
    }
    constexpr SampledSpectrum operator*(const SampledSpectrum& s) const
    {
        SampledSpectrum r = *this;
        return r *= s;
    }
    constexpr SampledSpectrum& operator*=(float a)
    {
        for (int i = 0; i < NSpectrumSamples; ++i)
            values[i] *= a;
        return *this;
    }
    constexpr SampledSpectrum operator*(float a) const
    {
        SampledSpectrum r = *this;
        return r *= a;
    }
    friend constexpr SampledSpectrum operator*(float a, const SampledSpectrum& s) { return s * a; }

    constexpr SampledSpectrum& operator/=(const SampledSpectrum& s)
    {
        for (int i = 0; i < NSpectrumSamples; ++i)
            values[i] /= s.values[i];
        return *this;
    }
    constexpr SampledSpectrum operator/(const SampledSpectrum& s) const
    {
        SampledSpectrum r = *this;
        return r /= s;
    }
    constexpr SampledSpectrum& operator/=(float a)
    {
        const float inv = 1.0f / a;
        for (int i = 0; i < NSpectrumSamples; ++i)
            values[i] *= inv;
        return *this;
    }
    constexpr SampledSpectrum operator/(float a) const
    {
        SampledSpectrum r = *this;
        return r /= a;
    }
    friend constexpr SampledSpectrum operator/(float a, const SampledSpectrum& s)
    {
        SampledSpectrum r;
        for (int i = 0; i < NSpectrumSamples; ++i)
            r.values[i] = a / s.values[i];
        return r;
    }

    constexpr SampledSpectrum operator-() const
    {
        SampledSpectrum r;
        for (int i = 0; i < NSpectrumSamples; ++i)
            r.values[i] = -values[i];
        return r;
    }

    constexpr bool operator==(const SampledSpectrum& s) const { return values == s.values; }
    constexpr bool operator!=(const SampledSpectrum& s) const { return values != s.values; }

    constexpr bool IsZero() const
    {
        for (int i = 0; i < NSpectrumSamples; ++i)
            if (values[i] != 0.0f)
                return false;
        return true;
    }
    explicit constexpr operator bool() const { return !IsZero(); }

    bool HasNaNs() const
    {
        for (int i = 0; i < NSpectrumSamples; ++i)
            if (std::isnan(values[i]))
                return true;
        return false;
    }
    bool IsFinite() const
    {
        for (int i = 0; i < NSpectrumSamples; ++i)
            if (!std::isfinite(values[i]))
                return false;
        return true;
    }

    constexpr float MinComponentValue() const
    {
        float m = values[0];
        for (int i = 1; i < NSpectrumSamples; ++i)
            m = std::min(m, values[i]);
        return m;
    }
    constexpr float MaxComponentValue() const
    {
        float m = values[0];
        for (int i = 1; i < NSpectrumSamples; ++i)
            m = std::max(m, values[i]);
        return m;
    }
    constexpr float Average() const
    {
        float sum = values[0];
        for (int i = 1; i < NSpectrumSamples; ++i)
            sum += values[i];
        return sum * (1.0f / float(NSpectrumSamples));
    }

    float ActiveAverage(const SampledWavelengths& lambda) const;
    float ActiveMax(const SampledWavelengths& lambda) const;

    Vector3f ToXYZ(const SampledWavelengths& lambda) const;
    Vector3f ToLinearSRGB(const SampledWavelengths& lambda) const;
    float Luminance(const SampledWavelengths& lambda) const;

private:
    std::array<float, NSpectrumSamples> values{};
};

class alignas(16) SampledWavelengths {
public:
    SampledWavelengths() = default;

    static SampledWavelengths SampleUniform(float u, float lambda_min = LambdaMin, float lambda_max = LambdaMax)
    {
        SampledWavelengths swl;
        swl.lambda[0] = glm::mix(lambda_min, lambda_max, u);
        const float delta = (lambda_max - lambda_min) / float(NSpectrumSamples);
        for (int i = 1; i < NSpectrumSamples; ++i) {
            swl.lambda[i] = swl.lambda[i - 1] + delta;
            if (swl.lambda[i] >= lambda_max)
                swl.lambda[i] = lambda_min + (swl.lambda[i] - lambda_max);
        }
        swl.pdf.fill(1.0f / (lambda_max - lambda_min));
        return swl;
    }

    // pbrt-v4 visual-sensitivity importance sampling over [360, 830] nm.
    static SampledWavelengths SampleVisible(float u)
    {
        SampledWavelengths swl;
        for (int i = 0; i < NSpectrumSamples; ++i) {
            float up = u + float(i) * (1.0f / float(NSpectrumSamples));
            if (up >= 1.0f)
                up -= 1.0f;
            const float arg = std::clamp(0.85691062f - 1.82750197f * up, -0.999999f, 0.999999f);
            const float wl = std::clamp(538.0f - 138.888889f * std::atanh(arg), LambdaMin, LambdaMax);
            const float ch = std::cosh(0.0072f * (wl - 538.0f));
            swl.lambda[i] = wl;
            swl.pdf[i] = 0.0039398042f / (ch * ch);
        }
        return swl;
    }

    constexpr float operator[](int i) const { return lambda[i]; }
    constexpr float& operator[](int i) { return lambda[i]; }
    constexpr float Hero() const { return lambda[0]; }
    constexpr SampledSpectrum PDF() const { return SampledSpectrum(pdf); }

    constexpr void TerminateSecondary()
    {
        if (SecondaryTerminated())
            return;
        for (int i = 1; i < NSpectrumSamples; ++i)
            pdf[i] = 0.0f;
        pdf[0] *= (1.0f / float(NSpectrumSamples));
    }

    constexpr bool SecondaryTerminated() const
    {
        for (int i = 1; i < NSpectrumSamples; ++i)
            if (pdf[i] != 0.0f)
                return false;
        return true;
    }

    bool operator==(const SampledWavelengths& o) const { return lambda == o.lambda && pdf == o.pdf; }
    bool operator!=(const SampledWavelengths& o) const { return !(*this == o); }

private:
    std::array<float, NSpectrumSamples> lambda{};
    std::array<float, NSpectrumSamples> pdf{};
};

inline float SampledSpectrum::ActiveAverage(const SampledWavelengths& lambda) const
{
    return lambda.SecondaryTerminated() ? values[0] : Average();
}

inline float SampledSpectrum::ActiveMax(const SampledWavelengths& lambda) const
{
    return lambda.SecondaryTerminated() ? values[0] : MaxComponentValue();
}

// Element-wise math helpers for SampledSpectrum.
inline constexpr SampledSpectrum SafeDiv(const SampledSpectrum& a, const SampledSpectrum& b)
{
    SampledSpectrum r;
    for (int i = 0; i < NSpectrumSamples; ++i)
        r[i] = (b[i] != 0.0f) ? (a[i] / b[i]) : 0.0f;
    return r;
}

inline constexpr SampledSpectrum Clamp(const SampledSpectrum& s, float lo, float hi)
{
    SampledSpectrum r;
    for (int i = 0; i < NSpectrumSamples; ++i)
        r[i] = std::clamp(s[i], lo, hi);
    return r;
}

inline constexpr SampledSpectrum ClampZero(const SampledSpectrum& s)
{
    SampledSpectrum r;
    for (int i = 0; i < NSpectrumSamples; ++i)
        r[i] = std::max(0.0f, s[i]);
    return r;
}

inline constexpr SampledSpectrum Max(const SampledSpectrum& a, const SampledSpectrum& b)
{
    SampledSpectrum r;
    for (int i = 0; i < NSpectrumSamples; ++i)
        r[i] = std::max(a[i], b[i]);
    return r;
}

inline constexpr SampledSpectrum Min(const SampledSpectrum& a, const SampledSpectrum& b)
{
    SampledSpectrum r;
    for (int i = 0; i < NSpectrumSamples; ++i)
        r[i] = std::min(a[i], b[i]);
    return r;
}

inline SampledSpectrum Exp(const SampledSpectrum& s)
{
    SampledSpectrum r;
    for (int i = 0; i < NSpectrumSamples; ++i)
        r[i] = std::exp(s[i]);
    return r;
}

inline SampledSpectrum Log(const SampledSpectrum& s)
{
    SampledSpectrum r;
    for (int i = 0; i < NSpectrumSamples; ++i)
        r[i] = std::log(s[i]);
    return r;
}

inline SampledSpectrum Sqrt(const SampledSpectrum& s)
{
    SampledSpectrum r;
    for (int i = 0; i < NSpectrumSamples; ++i)
        r[i] = std::sqrt(std::max(0.0f, s[i]));
    return r;
}

inline SampledSpectrum Pow(const SampledSpectrum& s, float e)
{
    SampledSpectrum r;
    for (int i = 0; i < NSpectrumSamples; ++i)
        r[i] = s[i] > 0.0f ? std::pow(s[i], e) : (e == 0.0f ? 1.0f : 0.0f);
    return r;
}

inline constexpr SampledSpectrum Lerp(const SampledSpectrum& a, const SampledSpectrum& b, float t)
{
    return a * (1.0f - t) + b * t;
}

inline constexpr SampledSpectrum Lerp(const SampledSpectrum& a, const SampledSpectrum& b, const SampledSpectrum& t)
{
    return a * (1.0f - t) + b * t;
}

// Jakob & Hanika (2019) quadratic algebraic sigmoid polynomial in wavelength (nm).
class RGBSigmoidPolynomial {
public:
    constexpr RGBSigmoidPolynomial() = default;
    constexpr RGBSigmoidPolynomial(float c0, float c1, float c2) : c0(c0), c1(c1), c2(c2) {}

    float operator()(float lambda) const
    {
        return Sigmoid((c0 * lambda + c1) * lambda + c2);
    }

    SampledSpectrum Sample(const SampledWavelengths& lambda) const
    {
        SampledSpectrum s;
        for (int i = 0; i < NSpectrumSamples; ++i)
            s[i] = (*this)(lambda[i]);
        return s;
    }

    float MaxValue() const
    {
        float result = std::max((*this)(LambdaMin), (*this)(LambdaMax));
        if (c0 != 0.0f) {
            const float vertex = -c1 / (2.0f * c0);
            if (vertex >= LambdaMin && vertex <= LambdaMax)
                result = std::max(result, (*this)(vertex));
        }
        return result;
    }

    static float Sigmoid(float x)
    {
        if (std::isinf(x))
            return x > 0.0f ? 1.0f : 0.0f;
        return 0.5f + x / (2.0f * std::sqrt(1.0f + x * x));
    }

private:
    float c0 = 0.0f, c1 = 0.0f, c2 = -Infinity;
};

// Bounded reflectance/transmittance spectrum in [0, 1] uplifted from linear sRGB.
class RGBAlbedoSpectrum {
public:
    RGBAlbedoSpectrum() = default;
    explicit RGBAlbedoSpectrum(const Vector3f& rgb);

    float operator()(float lambda) const { return rsp(lambda); }
    SampledSpectrum Sample(const SampledWavelengths& lambda) const { return rsp.Sample(lambda); }
    float MaxValue() const { return rsp.MaxValue(); }

private:
    RGBSigmoidPolynomial rsp;
};

// Non-negative unbounded smooth spectrum (e.g., scattering/absorption coefficients).
class RGBUnboundedSpectrum {
public:
    RGBUnboundedSpectrum() = default;
    explicit RGBUnboundedSpectrum(const Vector3f& rgb);

    float operator()(float lambda) const { return scale * rsp(lambda); }
    SampledSpectrum Sample(const SampledWavelengths& lambda) const { return scale * rsp.Sample(lambda); }
    float MaxValue() const { return scale * rsp.MaxValue(); }

private:
    float scale = 0.0f;
    RGBSigmoidPolynomial rsp;
};

// Emissive radiance spectrum uplifted against CIE D65 (so linear sRGB (1,1,1) -> unit D65).
class RGBIlluminantSpectrum {
public:
    RGBIlluminantSpectrum() = default;
    explicit RGBIlluminantSpectrum(const Vector3f& rgb);

    float operator()(float lambda) const;
    SampledSpectrum Sample(const SampledWavelengths& lambda) const;
    float MaxValue() const;

private:
    float scale = 0.0f;
    RGBSigmoidPolynomial rsp;
};

// Tabulated measured spectrum (wavelengths in nm, strictly increasing).
class PiecewiseLinearSpectrum {
public:
    PiecewiseLinearSpectrum() = default;
    PiecewiseLinearSpectrum(std::span<const float> lambdas, std::span<const float> values);

    bool Empty() const { return lambdas.empty(); }
    float operator()(float lambda) const;
    SampledSpectrum Sample(const SampledWavelengths& lambda) const
    {
        SampledSpectrum s;
        for (int i = 0; i < NSpectrumSamples; ++i)
            s[i] = (*this)(lambda[i]);
        return s;
    }
    float MaxValue() const;

private:
    std::vector<float> lambdas;
    std::vector<float> values;
};

// OpenPBR Cauchy dispersion model. `wavelength_nm` is in nanometers; `nd` is IOR at Fraunhofer d-line (587.6 nm).
inline float CauchyIOR(double nd, double scale, double abbe, double wavelength_nm)
{
    if (scale == 0.0 || nd == 1.0)
        return static_cast<float>(nd);
    constexpr double C = 0.6563, d = 0.5876, F = 0.4861;
    const double wl_um = std::max(0.1, wavelength_nm * 1e-3);
    const double b = (nd - 1.0) * scale / (abbe * (1.0 / (F * F) - 1.0 / (C * C)));
    return static_cast<float>(nd + b * (1.0 / (wl_um * wl_um) - 1.0 / (d * d)));
}

namespace Spectra {
// Thread-safe one-time initialization of color-space matrices and sRGB -> spectrum table.
void Init();

float EvalCIEX(float lambda);
float EvalCIEY(float lambda);
float EvalCIEZ(float lambda);
float EvalD65(float lambda);
SampledSpectrum SampleD65(const SampledWavelengths& lambda);

Vector3f XYZToLinearSRGB(const Vector3f& xyz);
Vector3f LinearSRGBToXYZ(const Vector3f& rgb);
float LinearSRGBLuminance(const Vector3f& rgb);
RGBSigmoidPolynomial LinearSRGBToPolynomial(const Vector3f& rgb);
} // namespace Spectra
