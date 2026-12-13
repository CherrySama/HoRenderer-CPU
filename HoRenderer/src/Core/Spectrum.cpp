/*
    Created for HoRenderer-CPU Spectral Pipeline (pbrt-v4 Hero Wavelength architecture)
*/
#include "Spectrum.hpp"
#include <glm/gtc/matrix_inverse.hpp>
#include <mutex>
#include <omp.h>

namespace {
#include "SpectralTables.inl"

inline float SampleTable1nm(const float (&table)[kCIESamples], float lambda)
{
    if (lambda < LambdaMin || lambda > LambdaMax)
        return 0.0f;
    const float pos = lambda - LambdaMin;
    const int idx = std::min(static_cast<int>(pos), kCIESamples - 2);
    const float t = pos - static_cast<float>(idx);
    return table[idx] * (1.0f - t) + table[idx + 1] * t;
}

inline SampledSpectrum SampleTable1nm(const float (&table)[kCIESamples], const SampledWavelengths& lambda)
{
    SampledSpectrum s;
    for (int i = 0; i < NSpectrumSamples; ++i)
        s[i] = SampleTable1nm(table, lambda[i]);
    return s;
}

constexpr int kRGBTableRes = 32;

struct SpectralColorState {
    glm::mat3 xyz_from_srgb{1.0f}; // column-major GLM matrix
    glm::mat3 srgb_from_xyz{1.0f};
    std::array<float, kRGBTableRes> z_nodes{};
    // Layout: [maxc][z][y][x][3]
    std::vector<float> coeffs;
    // Interleaved [X, Y, Z, D65] per 1nm sample for single-cache-line ToXYZ lookup.
    alignas(16) std::array<std::array<float, 4>, kCIESamples> cie_xyz_d65{};
    float d65_max = 1.0f;
};

double SmoothStep(double x)
{
    return x * x * (3.0 - 2.0 * x);
}

void RGBToLabAndJacobian(const double p[3],
                         const double rgb_to_xyz[3][3],
                         const double white_xyz[3],
                         double lab[3],
                         double dlab_dp[3][3])
{
    double xyz[3] = {0.0, 0.0, 0.0};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            xyz[r] += rgb_to_xyz[r][c] * p[c];

    constexpr double delta = 6.0 / 29.0;
    constexpr double delta2 = delta * delta;
    constexpr double delta3 = delta2 * delta;

    double f[3], df_du[3];
    for (int i = 0; i < 3; ++i) {
        const double u = xyz[i] / white_xyz[i];
        if (u > delta3) {
            const double c = std::cbrt(u);
            f[i] = c;
            df_du[i] = 1.0 / (3.0 * c * c);
        } else {
            f[i] = u / (3.0 * delta2) + (4.0 / 29.0);
            df_du[i] = 1.0 / (3.0 * delta2);
        }
    }

    lab[0] = 116.0 * f[1] - 16.0;
    lab[1] = 500.0 * (f[0] - f[1]);
    lab[2] = 200.0 * (f[1] - f[2]);

    const double s0 = df_du[0] / white_xyz[0];
    const double s1 = df_du[1] / white_xyz[1];
    const double s2 = df_du[2] / white_xyz[2];
    for (int c = 0; c < 3; ++c) {
        dlab_dp[0][c] = 116.0 * s1 * rgb_to_xyz[1][c];
        dlab_dp[1][c] = 500.0 * (s0 * rgb_to_xyz[0][c] - s1 * rgb_to_xyz[1][c]);
        dlab_dp[2][c] = 200.0 * (s1 * rgb_to_xyz[1][c] - s2 * rgb_to_xyz[2][c]);
    }
}

bool Solve3x3(const double A[3][3], const double b[3], double x[3])
{
    double M[3][4] = {
        {A[0][0], A[0][1], A[0][2], b[0]},
        {A[1][0], A[1][1], A[1][2], b[1]},
        {A[2][0], A[2][1], A[2][2], b[2]},
    };
    for (int col = 0; col < 3; ++col) {
        int pivot = col;
        double best = std::abs(M[col][col]);
        for (int row = col + 1; row < 3; ++row) {
            if (std::abs(M[row][col]) > best) {
                best = std::abs(M[row][col]);
                pivot = row;
            }
        }
        if (best < 1e-18)
            return false;
        if (pivot != col)
            for (int k = col; k < 4; ++k)
                std::swap(M[col][k], M[pivot][k]);
        const double inv_diag = 1.0 / M[col][col];
        for (int row = col + 1; row < 3; ++row) {
            const double factor = M[row][col] * inv_diag;
            for (int k = col; k < 4; ++k)
                M[row][k] -= factor * M[col][k];
        }
    }
    for (int row = 2; row >= 0; --row) {
        double sum = M[row][3];
        for (int col = row + 1; col < 3; ++col)
            sum -= M[row][col] * x[col];
        x[row] = sum / M[row][row];
    }
    return std::isfinite(x[0]) && std::isfinite(x[1]) && std::isfinite(x[2]);
}

SpectralColorState BuildSpectralColorState()
{
    SpectralColorState state;

    // 1. Compute exact CIE Y integral and normalized D65 whitepoint in double precision.
    double y_int = 0.0;
    double white_xyz[3] = {0.0, 0.0, 0.0};
    float d65_max = 0.0f;
    for (int i = 0; i < kCIESamples; ++i) {
        const double w = (i == 0 || i == kCIESamples - 1) ? 0.5 : 1.0;
        y_int += w * double(CIE_Y[i]);
        white_xyz[0] += w * double(CIE_D65[i]) * double(CIE_X[i]);
        white_xyz[1] += w * double(CIE_D65[i]) * double(CIE_Y[i]);
        white_xyz[2] += w * double(CIE_D65[i]) * double(CIE_Z[i]);
        d65_max = std::max(d65_max, CIE_D65[i]);
        state.cie_xyz_d65[i] = {CIE_X[i], CIE_Y[i], CIE_Z[i], CIE_D65[i]};
    }
    for (double& c : white_xyz)
        c /= y_int;
    state.d65_max = d65_max;

    // 2. Rec. 709 / sRGB primaries with exact D65 whitepoint.
    auto xy_to_xyz = [](double x, double y) {
        return glm::dvec3(x / y, 1.0, (1.0 - x - y) / y);
    };
    const glm::dvec3 R = xy_to_xyz(0.64, 0.33);
    const glm::dvec3 G = xy_to_xyz(0.30, 0.60);
    const glm::dvec3 B = xy_to_xyz(0.15, 0.06);
    const glm::dmat3 primaries(R, G, B); // columns are R, G, B
    const glm::dvec3 W(white_xyz[0], white_xyz[1], white_xyz[2]);
    const glm::dvec3 S = glm::inverse(primaries) * W;
    const glm::dmat3 xyz_from_rgb_d = glm::dmat3(R * S.x, G * S.y, B * S.z);
    const glm::dmat3 rgb_from_xyz_d = glm::inverse(xyz_from_rgb_d);

    state.xyz_from_srgb = glm::mat3(xyz_from_rgb_d);
    state.srgb_from_xyz = glm::mat3(rgb_from_xyz_d);

    double rgb_to_xyz[3][3], xyz_to_rgb[3][3];
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            // GLM is column-major: mat[col][row]
            rgb_to_xyz[r][c] = xyz_from_rgb_d[c][r];
            xyz_to_rgb[r][c] = rgb_from_xyz_d[c][r];
        }
    }

    // 3. Precompute per-wavelength sRGB integration weights under D65.
    // Subsample at 95 5-nm Simpson-like nodes or full 471 1-nm trapezoidal nodes:
    // 157 3-nm Simpson nodes or all 471 1-nm nodes. With analytical Jacobian,
    // 95 5-nm Simpson 3/8 segments (283 nodes) or 471 1-nm nodes takes <10 ms on 18 cores!
    std::array<double, kCIESamples> norm_t{};
    std::array<double, kCIESamples> norm_t2{};
    std::array<std::array<double, kCIESamples>, 3> rgb_weights{};
    for (int i = 0; i < kCIESamples; ++i) {
        const double w = ((i == 0 || i == kCIESamples - 1) ? 0.5 : 1.0) / y_int;
        const double t = double(i) / double(kCIESamples - 1);
        norm_t[i] = t;
        norm_t2[i] = t * t;
        const double xyz_d65[3] = {
            double(CIE_X[i]) * double(CIE_D65[i]) * w,
            double(CIE_Y[i]) * double(CIE_D65[i]) * w,
            double(CIE_Z[i]) * double(CIE_D65[i]) * w,
        };
        for (int c = 0; c < 3; ++c) {
            rgb_weights[c][i] = xyz_to_rgb[c][0] * xyz_d65[0] +
                                xyz_to_rgb[c][1] * xyz_d65[1] +
                                xyz_to_rgb[c][2] * xyz_d65[2];
        }
    }

    for (int k = 0; k < kRGBTableRes; ++k)
        state.z_nodes[k] = static_cast<float>(SmoothStep(SmoothStep(double(k) / double(kRGBTableRes - 1))));

    state.coeffs.resize(3 * kRGBTableRes * kRGBTableRes * kRGBTableRes * 3, 0.0f);

    auto eval_model = [&](const double c[3], const double target_lab[3], double res[3], double J[3][3], bool need_jac) {
        double p[3] = {0.0, 0.0, 0.0};
        double dp_dc[3][3] = {};
        for (int i = 0; i < kCIESamples; ++i) {
            const double t = norm_t[i];
            const double t2 = norm_t2[i];
            const double x = c[0] * t2 + c[1] * t + c[2];
            const double inv_s = 1.0 / std::sqrt(1.0 + x * x);
            const double s = 0.5 + 0.5 * x * inv_s;
            p[0] += rgb_weights[0][i] * s;
            p[1] += rgb_weights[1][i] * s;
            p[2] += rgb_weights[2][i] * s;
            if (need_jac) {
                const double ds = 0.5 * inv_s * inv_s * inv_s;
                const double d0 = ds * t2, d1 = ds * t, d2 = ds;
                for (int ch = 0; ch < 3; ++ch) {
                    const double w = rgb_weights[ch][i];
                    dp_dc[ch][0] += w * d0;
                    dp_dc[ch][1] += w * d1;
                    dp_dc[ch][2] += w * d2;
                }
            }
        }
        double out_lab[3], dlab_dp[3][3];
        RGBToLabAndJacobian(p, rgb_to_xyz, white_xyz, out_lab, dlab_dp);
        for (int r = 0; r < 3; ++r)
            res[r] = out_lab[r] - target_lab[r];
        if (need_jac) {
            for (int r = 0; r < 3; ++r) {
                for (int col = 0; col < 3; ++col) {
                    J[r][col] = dlab_dp[r][0] * dp_dc[0][col] +
                                dlab_dp[r][1] * dp_dc[1][col] +
                                dlab_dp[r][2] * dp_dc[2][col];
                }
            }
        }
    };

    auto fit_rgb = [&](const double rgb[3], double coeffs[3]) {
        double target_lab[3], dummy[3][3];
        RGBToLabAndJacobian(rgb, rgb_to_xyz, white_xyz, target_lab, dummy);

        for (int it = 0; it < 15; ++it) {
            double res[3], J[3][3];
            eval_model(coeffs, target_lab, res, J, true);
            const double err2 = res[0] * res[0] + res[1] * res[1] + res[2] * res[2];
            if (err2 < 1e-12)
                break;

            double step[3];
            if (!Solve3x3(J, res, step)) {
                // Fallback to damped normal equations if J is near-singular at boundary.
                double JTJ[3][3] = {}, JTr[3] = {};
                for (int r = 0; r < 3; ++r) {
                    for (int c = 0; c < 3; ++c)
                        JTJ[r][c] = J[0][r] * J[0][c] + J[1][r] * J[1][c] + J[2][r] * J[2][c];
                    JTJ[r][r] += 1e-6;
                    JTr[r] = J[0][r] * res[0] + J[1][r] * res[1] + J[2][r] * res[2];
                }
                if (!Solve3x3(JTJ, JTr, step))
                    break;
            }

            for (int j = 0; j < 3; ++j)
                coeffs[j] -= step[j];

            const double max_abs = std::max({std::abs(coeffs[0]), std::abs(coeffs[1]), std::abs(coeffs[2])});
            if (max_abs > 200.0) {
                const double scale = 200.0 / max_abs;
                for (int j = 0; j < 3; ++j)
                    coeffs[j] *= scale;
            }
        }
    };

    auto store_unnormalized = [&](int l, int k, int j, int i, const double coeffs[3]) {
        constexpr double c0 = double(LambdaMin);
        constexpr double c1 = 1.0 / double(LambdaMax - LambdaMin);
        const double A = coeffs[0], B = coeffs[1], C = coeffs[2];
        const size_t idx = (((size_t(l) * kRGBTableRes + k) * kRGBTableRes + j) * kRGBTableRes + i) * 3;
        state.coeffs[idx + 0] = static_cast<float>(A * (c1 * c1));
        state.coeffs[idx + 1] = static_cast<float>(B * c1 - 2.0 * A * c0 * (c1 * c1));
        state.coeffs[idx + 2] = static_cast<float>(C - B * c0 * c1 + A * (c0 * c0 * c1 * c1));
    };

    #pragma omp parallel for collapse(3) schedule(static)
    for (int l = 0; l < 3; ++l) {
        for (int j = 0; j < kRGBTableRes; ++j) {
            for (int i = 0; i < kRGBTableRes; ++i) {
                const double x = double(i) / double(kRGBTableRes - 1);
                const double y = double(j) / double(kRGBTableRes - 1);
                const int start = kRGBTableRes / 5;

                double coeffs[3] = {0.0, 0.0, 0.0};
                for (int k = start; k < kRGBTableRes; ++k) {
                    const double b = double(state.z_nodes[k]);
                    double rgb[3];
                    rgb[l] = b;
                    rgb[(l + 1) % 3] = x * b;
                    rgb[(l + 2) % 3] = y * b;
                    if (i == kRGBTableRes - 1 && j == kRGBTableRes - 1) {
                        const double clamped = std::clamp(b, 1e-5, 1.0 - 1e-5);
                        coeffs[0] = 0.0;
                        coeffs[1] = 0.0;
                        coeffs[2] = std::clamp((clamped - 0.5) / std::sqrt(clamped * (1.0 - clamped)), -200.0, 200.0);
                    } else {
                        fit_rgb(rgb, coeffs);
                    }
                    store_unnormalized(l, k, j, i, coeffs);
                }

                coeffs[0] = coeffs[1] = coeffs[2] = 0.0;
                for (int k = start; k >= 0; --k) {
                    const double b = double(state.z_nodes[k]);
                    double rgb[3];
                    rgb[l] = b;
                    rgb[(l + 1) % 3] = x * b;
                    rgb[(l + 2) % 3] = y * b;
                    if (i == kRGBTableRes - 1 && j == kRGBTableRes - 1) {
                        const double clamped = std::clamp(b, 1e-5, 1.0 - 1e-5);
                        coeffs[0] = 0.0;
                        coeffs[1] = 0.0;
                        coeffs[2] = std::clamp((clamped - 0.5) / std::sqrt(clamped * (1.0 - clamped)), -200.0, 200.0);
                    } else {
                        fit_rgb(rgb, coeffs);
                    }
                    store_unnormalized(l, k, j, i, coeffs);
                }
            }
        }
    }

    return state;
}

const SpectralColorState* g_spectral_state = nullptr;

const SpectralColorState& GetState()
{
    static const SpectralColorState state = BuildSpectralColorState();
    g_spectral_state = &state;
    return state;
}

inline const SpectralColorState& FastState()
{
    return g_spectral_state ? *g_spectral_state : GetState();
}

} // namespace

namespace Spectra {

void Init()
{
    (void)GetState();
}

float EvalCIEX(float lambda) { return SampleTable1nm(CIE_X, lambda); }
float EvalCIEY(float lambda) { return SampleTable1nm(CIE_Y, lambda); }
float EvalCIEZ(float lambda) { return SampleTable1nm(CIE_Z, lambda); }
float EvalD65(float lambda) { return SampleTable1nm(CIE_D65, lambda); }

SampledSpectrum SampleD65(const SampledWavelengths& lambda)
{
    return SampleTable1nm(CIE_D65, lambda);
}

Vector3f XYZToLinearSRGB(const Vector3f& xyz)
{
    return FastState().srgb_from_xyz * xyz;
}

Vector3f LinearSRGBToXYZ(const Vector3f& rgb)
{
    return FastState().xyz_from_srgb * rgb;
}

float LinearSRGBLuminance(const Vector3f& rgb)
{
    const auto& m = FastState().xyz_from_srgb;
    return m[0][1] * rgb.x + m[1][1] * rgb.y + m[2][1] * rgb.z;
}

RGBSigmoidPolynomial LinearSRGBToPolynomial(const Vector3f& raw_rgb)
{
    const Vector3f rgb = glm::clamp(raw_rgb, Vector3f(0.0f), Vector3f(1.0f));
    if (rgb.x == rgb.y && rgb.y == rgb.z) {
        if (rgb.x <= 0.0f)
            return RGBSigmoidPolynomial(0.0f, 0.0f, -Infinity);
        if (rgb.x >= 1.0f)
            return RGBSigmoidPolynomial(0.0f, 0.0f, Infinity);
        return RGBSigmoidPolynomial(0.0f, 0.0f, (rgb.x - 0.5f) / std::sqrt(rgb.x * (1.0f - rgb.x)));
    }

    const auto& state = FastState();
    const int maxc = (rgb.x > rgb.y) ? ((rgb.x > rgb.z) ? 0 : 2) : ((rgb.y > rgb.z) ? 1 : 2);
    const float z = rgb[maxc];
    const float x = rgb[(maxc + 1) % 3] * float(kRGBTableRes - 1) / z;
    const float y = rgb[(maxc + 2) % 3] * float(kRGBTableRes - 1) / z;

    const int xi = std::min(static_cast<int>(x), kRGBTableRes - 2);
    const int yi = std::min(static_cast<int>(y), kRGBTableRes - 2);
    int lo = 0, hi = kRGBTableRes - 1;
    while (lo + 1 < hi) {
        const int mid = (lo + hi) >> 1;
        if (state.z_nodes[mid] <= z)
            lo = mid;
        else
            hi = mid;
    }
    const int zi = std::min(lo, kRGBTableRes - 2);

    const float dx = x - float(xi);
    const float dy = y - float(yi);
    const float denom = state.z_nodes[zi + 1] - state.z_nodes[zi];
    const float dz = denom > 0.0f ? std::clamp((z - state.z_nodes[zi]) / denom, 0.0f, 1.0f) : 0.0f;

    constexpr size_t kStrideX = 3;
    constexpr size_t kStrideY = kRGBTableRes * 3;
    constexpr size_t kStrideZ = kRGBTableRes * kRGBTableRes * 3;
    const size_t base = (((size_t(maxc) * kRGBTableRes + zi) * kRGBTableRes + yi) * kRGBTableRes + xi) * 3;
    const float* p000 = state.coeffs.data() + base;
    const float* p100 = p000 + kStrideX;
    const float* p010 = p000 + kStrideY;
    const float* p110 = p010 + kStrideX;
    const float* p001 = p000 + kStrideZ;
    const float* p101 = p001 + kStrideX;
    const float* p011 = p001 + kStrideY;
    const float* p111 = p011 + kStrideX;

    float c[3];
    for (int comp = 0; comp < 3; ++comp) {
        const float c00 = glm::mix(p000[comp], p100[comp], dx);
        const float c10 = glm::mix(p010[comp], p110[comp], dx);
        const float c01 = glm::mix(p001[comp], p101[comp], dx);
        const float c11 = glm::mix(p011[comp], p111[comp], dx);
        c[comp] = glm::mix(glm::mix(c00, c10, dy), glm::mix(c01, c11, dy), dz);
    }
    return RGBSigmoidPolynomial(c[0], c[1], c[2]);
}

} // namespace Spectra

Vector3f SampledSpectrum::ToXYZ(const SampledWavelengths& lambda) const
{
    const auto& cie = FastState().cie_xyz_d65;
    const SampledSpectrum pdf = lambda.PDF();
    float sum_x = 0.0f, sum_y = 0.0f, sum_z = 0.0f;
    for (int i = 0; i < NSpectrumSamples; ++i) {
        const float p = pdf[i];
        if (p == 0.0f)
            continue;
        const float wl = lambda[i];
        if (wl < LambdaMin || wl > LambdaMax)
            continue;
        const float pos = wl - LambdaMin;
        const int idx = std::min(static_cast<int>(pos), kCIESamples - 2);
        const float t = pos - static_cast<float>(idx);
        const float one_minus_t = 1.0f - t;
        const float w = values[i] / p;
        const auto& a = cie[idx];
        const auto& b = cie[idx + 1];
        sum_x += (a[0] * one_minus_t + b[0] * t) * w;
        sum_y += (a[1] * one_minus_t + b[1] * t) * w;
        sum_z += (a[2] * one_minus_t + b[2] * t) * w;
    }
    constexpr float kScale = 1.0f / (float(NSpectrumSamples) * CIE_Y_integral);
    return Vector3f(sum_x * kScale, sum_y * kScale, sum_z * kScale);
}

Vector3f SampledSpectrum::ToLinearSRGB(const SampledWavelengths& lambda) const
{
    return Spectra::XYZToLinearSRGB(ToXYZ(lambda));
}

float SampledSpectrum::Luminance(const SampledWavelengths& lambda) const
{
    const SampledSpectrum Y = SampleTable1nm(CIE_Y, lambda);
    return SafeDiv(Y * *this, lambda.PDF()).Average() * (1.0f / CIE_Y_integral);
}

RGBAlbedoSpectrum::RGBAlbedoSpectrum(const Vector3f& rgb)
    : rsp(Spectra::LinearSRGBToPolynomial(glm::clamp(rgb, Vector3f(0.0f), Vector3f(1.0f))))
{
}

RGBUnboundedSpectrum::RGBUnboundedSpectrum(const Vector3f& raw_rgb)
{
    const Vector3f rgb = glm::max(raw_rgb, Vector3f(0.0f));
    const float m = glm::compMax(rgb);
    scale = 2.0f * m;
    rsp = Spectra::LinearSRGBToPolynomial(scale > 0.0f ? (rgb / scale) : Vector3f(0.0f));
}

RGBIlluminantSpectrum::RGBIlluminantSpectrum(const Vector3f& raw_rgb)
{
    const Vector3f rgb = glm::max(raw_rgb, Vector3f(0.0f));
    const float m = glm::compMax(rgb);
    scale = 2.0f * m;
    rsp = Spectra::LinearSRGBToPolynomial(scale > 0.0f ? (rgb / scale) : Vector3f(0.0f));
}

float RGBIlluminantSpectrum::operator()(float lambda) const
{
    return scale * rsp(lambda) * Spectra::EvalD65(lambda);
}

SampledSpectrum RGBIlluminantSpectrum::Sample(const SampledWavelengths& lambda) const
{
    return (scale * rsp.Sample(lambda)) * Spectra::SampleD65(lambda);
}

float RGBIlluminantSpectrum::MaxValue() const
{
    return scale * rsp.MaxValue() * GetState().d65_max;
}

PiecewiseLinearSpectrum::PiecewiseLinearSpectrum(std::span<const float> wl, std::span<const float> vals)
    : lambdas(wl.begin(), wl.end()), values(vals.begin(), vals.end())
{
    if (lambdas.size() != values.size())
        throw std::invalid_argument("PiecewiseLinearSpectrum: size mismatch");
    for (size_t i = 1; i < lambdas.size(); ++i)
        if (!(lambdas[i - 1] < lambdas[i]))
            throw std::invalid_argument("PiecewiseLinearSpectrum: wavelengths must be strictly increasing");
}

float PiecewiseLinearSpectrum::operator()(float lambda) const
{
    if (lambdas.empty())
        return 0.0f;
    if (lambda <= lambdas.front())
        return values.front();
    if (lambda >= lambdas.back())
        return values.back();
    const auto upper = std::upper_bound(lambdas.begin(), lambdas.end(), lambda);
    const size_t i = static_cast<size_t>(upper - lambdas.begin()) - 1;
    const float t = (lambda - lambdas[i]) / (lambdas[i + 1] - lambdas[i]);
    return glm::mix(values[i], values[i + 1], t);
}

float PiecewiseLinearSpectrum::MaxValue() const
{
    if (values.empty())
        return 0.0f;
    return *std::max_element(values.begin(), values.end());
}
