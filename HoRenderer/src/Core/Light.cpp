/*
    Created by Yinghao He on 2025-06-22
*/
#include "Light.hpp"
#include "Sampler.hpp"
#include "Material.hpp"
#include "SurfaceLobes.hpp"

namespace {

Vector3f EstimateAverageEmissionRGB(const Material& material)
{
    constexpr int SampleResolution = 8;
    Vector3f emission_sum(0.0f);
    for (int y = 0; y < SampleResolution; ++y) {
        for (int x = 0; x < SampleResolution; ++x) {
            const Vector2f uv((static_cast<float>(x) + 0.5f) / SampleResolution,
                              (static_cast<float>(y) + 0.5f) / SampleResolution);
            emission_sum += material.EmitRGB(uv);
        }
    }
    return emission_sum / static_cast<float>(SampleResolution * SampleResolution);
}

float EnvironmentRowMeasure(int y, int height)
{
    const float theta_min = PI * static_cast<float>(y) / static_cast<float>(height);
    const float theta_max = PI * static_cast<float>(y + 1) / static_cast<float>(height);
    return std::cos(theta_min) - std::cos(theta_max);
}

float EnvironmentTexelSolidAngle(int y, int width, int height)
{
    return (2.0f * PI / static_cast<float>(width)) * EnvironmentRowMeasure(y, height);
}

float EnvironmentDirectionalPdf(const AliasTable2D& table,
                                int x,
                                int y,
                                int width,
                                int height)
{
    const float solid_angle = EnvironmentTexelSolidAngle(y, width, height);
    if (solid_angle <= 0.0f)
        return 0.0f;

    const float cell_probability = table.Pdf(x, y) / static_cast<float>(width * height);
    return cell_probability / solid_angle;
}

} // namespace

SampledSpectrum QuadAreaLight::Sample(const Ray&,
                                      const Hit_Payload& rec,
                                      const SampledWavelengths& lambda,
                                      Vector3f& light_direction,
                                      float& light_distance,
                                      float& pdf,
                                      Sampler& sampler) const
{
    const Vector2f uv = sampler.get_2d_sample();
    const Vector3f light_point = quad->get_Q() + uv.x * quad->get_u() + uv.y * quad->get_v();
    const Vector3f surface_to_light = light_point - rec.p;
    const float distance_sq = glm::dot(surface_to_light, surface_to_light);
    if (distance_sq < Epsilon) {
        pdf = 0.0f;
        light_distance = 0.0f;
        return SampledSpectrum(0.0f);
    }
    const float distance = std::sqrt(distance_sq);
    light_direction = surface_to_light / distance;
    light_distance = distance;

    const Vector3f light_normal = glm::normalize(glm::cross(quad->get_u(), quad->get_v()));
    float cos_theta = glm::dot(-light_direction, light_normal);
    const bool front_face = cos_theta > 0.0f;
    if (quad->get_mat()->IsThinWalled())
        cos_theta = std::abs(cos_theta);
    if (cos_theta <= 0.0f) {
        pdf = 0.0f;
        return SampledSpectrum(0.0f);
    }

    pdf = distance_sq / (area * cos_theta);
    Hit_Payload light_hit{};
    light_hit.p = light_point;
    light_hit.uv = uv;
    light_hit.normal = light_hit.geometric_normal = front_face ? light_normal : -light_normal;
    light_hit.tangent = glm::normalize(quad->get_u());
    light_hit.bitangent = glm::normalize(glm::cross(light_hit.normal, light_hit.tangent));
    light_hit.front_face = front_face;
    light_hit.lambda = lambda;
    return quad->get_mat()->Emit(Ray(rec.p, light_direction), light_hit, uv.x, uv.y);
}

SampledSpectrum QuadAreaLight::Evaluate(const Ray& r_in,
                                        const Hit_Payload& rec,
                                        const SampledWavelengths& lambda,
                                        float& pdf) const
{
    const Vector3f light_normal = glm::normalize(glm::cross(quad->get_u(), quad->get_v()));
    float cos_theta = glm::dot(-glm::normalize(r_in.direction()), light_normal);
    if (quad->get_mat()->IsThinWalled())
        cos_theta = std::abs(cos_theta);
    if (cos_theta <= 0.0f) {
        pdf = 0.0f;
        return SampledSpectrum(0.0f);
    }

    const float distance = glm::length(rec.p - r_in.origin());
    pdf = (distance * distance) / (area * cos_theta);

    Hit_Payload eval_hit = rec;
    eval_hit.lambda = lambda;
    return quad->get_mat()->Emit(r_in, eval_hit, rec.uv.x, rec.uv.y);
}

LightLeSample QuadAreaLight::SampleLe(const SampledWavelengths& lambda, Sampler& sampler) const
{
    LightLeSample out;
    if (area <= 0.0f || !quad->get_mat())
        return out;

    const Vector2f uv = sampler.get_2d_sample();
    const Vector3f p = quad->get_Q() + uv.x * quad->get_u() + uv.y * quad->get_v();
    Vector3f n = glm::normalize(glm::cross(quad->get_u(), quad->get_v()));
    const bool two_sided = quad->get_mat()->IsThinWalled();
    bool front_face = true;
    if (two_sided && sampler.random_float() < 0.5f) {
        n = -n;
        front_face = false;
    }

    const Vector3f local_dir = SurfaceLobes::CosineSample(sampler.get_2d_sample());
    if (local_dir.z <= 0.0f)
        return out;
    const Vector3f dir = ToWorld(local_dir, n);

    Hit_Payload hit{};
    hit.p = p;
    hit.uv = uv;
    hit.normal = hit.geometric_normal = n;
    hit.tangent = glm::normalize(quad->get_u());
    hit.bitangent = glm::normalize(glm::cross(n, hit.tangent));
    hit.front_face = front_face;
    hit.lambda = lambda;

    out.ray = Ray::SpawnRay(p, dir, n);
    out.normal = n;
    out.pdf_pos = 1.0f / area;
    out.pdf_dir = local_dir.z * INV_PI * (two_sided ? 0.5f : 1.0f);
    out.Le = quad->get_mat()->Emit(Ray(p + dir, -dir), hit, uv.x, uv.y);
    return out;
}

float QuadAreaLight::GetPower() const
{
    const Vector3f emission = EstimateAverageEmissionRGB(*quad->get_mat());
    const float luminance = std::max(0.0f, Spectra::LinearSRGBLuminance(emission));
    return area * luminance * PI * (quad->get_mat()->IsThinWalled() ? 2.0f : 1.0f);
}

std::shared_ptr<Hittable> QuadAreaLight::GetShape() const
{
    return quad;
}

SampledSpectrum SphereAreaLight::Sample(const Ray&,
                                        const Hit_Payload& rec,
                                        const SampledWavelengths& lambda,
                                        Vector3f& light_direction,
                                        float& light_distance,
                                        float& pdf,
                                        Sampler& sampler) const
{
    Vector3f dir_to_center = center - rec.p;
    const float dist_sq = glm::dot(dir_to_center, dir_to_center);
    if (dist_sq <= radius * radius) {
        const Vector3f surface_point = SampleSphereSurface(sampler);
        const float dist = glm::length(surface_point - rec.p);
        if (dist <= Epsilon) {
            pdf = 0.0f;
            light_distance = 0.0f;
            return SampledSpectrum(0.0f);
        }
        light_direction = (surface_point - rec.p) / dist;
        light_distance = dist;

        const Vector3f surface_normal = glm::normalize(surface_point - center);
        float cos_theta = glm::dot(-light_direction, surface_normal);
        if (sphere->get_mat()->IsThinWalled())
            cos_theta = std::abs(cos_theta);
        if (cos_theta <= 0.0f) {
            pdf = 0.0f;
            return SampledSpectrum(0.0f);
        }

        pdf = (dist * dist) / (area * cos_theta);
        Hit_Payload light_hit{};
        const Ray light_ray(rec.p, light_direction);
        if (!sphere->isHit(light_ray, Vector2f(Epsilon, Infinity), light_hit)) {
            pdf = 0.0f;
            return SampledSpectrum(0.0f);
        }
        light_distance = light_hit.t;
        light_hit.lambda = lambda;
        return sphere->get_mat()->Emit(light_ray, light_hit, light_hit.uv.x, light_hit.uv.y);
    }

    const float inv_dist = 1.0f / std::sqrt(dist_sq);
    dir_to_center *= inv_dist;
    const float sin_theta_max = radius * inv_dist;
    const float cos_theta_max = std::sqrt(std::max(0.0f, 1.0f - sin_theta_max * sin_theta_max));

    const Vector2f sample = sampler.get_2d_sample();
    const float cos_theta = 1.0f - sample.x + sample.x * cos_theta_max;
    const float sin_theta = std::sqrt(std::max(0.0f, 1.0f - cos_theta * cos_theta));
    const float phi = 2.0f * PI * sample.y;

    const Vector3f local_dir(sin_theta * std::cos(phi), sin_theta * std::sin(phi), cos_theta);
    light_direction = ToWorld(local_dir, dir_to_center);
    const Ray light_ray(rec.p, light_direction);
    Hit_Payload light_hit;
    if (!sphere->isHit(light_ray, Vector2f(Epsilon, Infinity), light_hit)) {
        pdf = 0.0f;
        light_distance = 0.0f;
        return SampledSpectrum(0.0f);
    }

    light_distance = light_hit.t;
    pdf = 1.0f / (2.0f * PI * std::max(1e-8f, 1.0f - cos_theta_max));
    light_hit.lambda = lambda;
    return sphere->get_mat()->Emit(light_ray, light_hit, light_hit.uv.x, light_hit.uv.y);
}

SampledSpectrum SphereAreaLight::Evaluate(const Ray& r_in,
                                          const Hit_Payload& rec,
                                          const SampledWavelengths& lambda,
                                          float& pdf) const
{
    const Vector3f dir_to_center = center - r_in.origin();
    const float dist_sq = glm::dot(dir_to_center, dir_to_center);
    Hit_Payload eval_hit = rec;
    eval_hit.lambda = lambda;
    if (dist_sq <= radius * radius) {
        const float distance = glm::length(rec.p - r_in.origin());
        const Vector3f surface_normal = glm::normalize(rec.p - center);
        float cos_theta = glm::dot(-glm::normalize(r_in.direction()), surface_normal);
        if (sphere->get_mat()->IsThinWalled())
            cos_theta = std::abs(cos_theta);
        if (cos_theta <= 0.0f) {
            pdf = 0.0f;
            return SampledSpectrum(0.0f);
        }
        pdf = (distance * distance) / (area * cos_theta);
        return sphere->get_mat()->Emit(r_in, eval_hit, rec.uv.x, rec.uv.y);
    }

    const float cos_theta_max = std::sqrt(std::max(0.0f, 1.0f - radius * radius / dist_sq));
    pdf = 1.0f / (2.0f * PI * std::max(1e-8f, 1.0f - cos_theta_max));
    return sphere->get_mat()->Emit(r_in, eval_hit, rec.uv.x, rec.uv.y);
}

LightLeSample SphereAreaLight::SampleLe(const SampledWavelengths& lambda, Sampler& sampler) const
{
    LightLeSample out;
    if (area <= 0.0f || !sphere->get_mat())
        return out;

    const Vector3f p = SampleSphereSurface(sampler);
    Vector3f n = glm::normalize(p - center);
    const bool two_sided = sphere->get_mat()->IsThinWalled();
    bool front_face = true;
    if (two_sided && sampler.random_float() < 0.5f) {
        n = -n;
        front_face = false;
    }

    const Vector3f local_dir = SurfaceLobes::CosineSample(sampler.get_2d_sample());
    if (local_dir.z <= 0.0f)
        return out;
    const Vector3f dir = ToWorld(local_dir, n);

    const Vector2f uv = CartesianToSpherical(glm::normalize(p - center));
    Hit_Payload hit{};
    hit.p = p;
    hit.uv = uv;
    hit.normal = hit.geometric_normal = n;
    hit.front_face = front_face;
    hit.lambda = lambda;

    out.ray = Ray::SpawnRay(p, dir, n);
    out.normal = n;
    out.pdf_pos = 1.0f / area;
    out.pdf_dir = local_dir.z * INV_PI * (two_sided ? 0.5f : 1.0f);
    out.Le = sphere->get_mat()->Emit(Ray(p + dir, -dir), hit, uv.x, uv.y);
    return out;
}

float SphereAreaLight::GetPower() const
{
    const Vector3f emission = EstimateAverageEmissionRGB(*sphere->get_mat());
    const float luminance = std::max(0.0f, Spectra::LinearSRGBLuminance(emission));
    return area * luminance * PI * (sphere->get_mat()->IsThinWalled() ? 2.0f : 1.0f);
}

std::shared_ptr<Hittable> SphereAreaLight::GetShape() const
{
    return sphere;
}

Vector3f SphereAreaLight::SampleSphereSurface(Sampler& sampler) const
{
    const Vector2f sample = sampler.get_2d_sample();
    const float z = 1.0f - 2.0f * sample.x;
    const float r = std::sqrt(std::max(0.0f, 1.0f - z * z));
    const float phi = 2.0f * PI * sample.y;
    return center + radius * Vector3f(r * std::cos(phi), r * std::sin(phi), z);
}

CollimatedBeamLight::CollimatedBeamLight(const Vector3f& corner_q,
                                         const Vector3f& edge_u,
                                         const Vector3f& edge_v,
                                         const Vector3f& irr_rgb,
                                         bool circular_aperture)
    : q(corner_q),
      u(edge_u),
      v(edge_v),
      circular(circular_aperture),
      irradiance_rgb(glm::max(irr_rgb, Vector3f(0.0f))),
      irradiance_spec(glm::max(irr_rgb, Vector3f(0.0f)))
{
    Spectra::Init();
    u_len = glm::length(u);
    v_len = glm::length(v);
    const Vector3f cross_uv = glm::cross(u, v);
    const float cross_len = glm::length(cross_uv);
    if (!(u_len > 0.0f) || !(v_len > 0.0f) || !(cross_len > 0.0f))
        throw std::invalid_argument("CollimatedBeamLight: edge vectors must be non-collinear and non-zero");
    u_axis = u / u_len;
    v_axis = v / v_len;
    direction = cross_uv / cross_len;
    area = circular ? (0.25f * PI * cross_len) : cross_len;
    photon_area = area;
}

void CollimatedBeamLight::SetPhotonWindow(float u_min, float u_max, float v_min, float v_max)
{
    u_min = glm::clamp(u_min, 0.0f, 1.0f);
    u_max = glm::clamp(u_max, u_min + 1e-4f, 1.0f);
    v_min = glm::clamp(v_min, 0.0f, 1.0f);
    v_max = glm::clamp(v_max, v_min + 1e-4f, 1.0f);
    photon_u_range = Vector2f(u_min, u_max);
    photon_v_range = Vector2f(v_min, v_max);
    const float sub_frac = (u_max - u_min) * (v_max - v_min);
    photon_area = area * sub_frac;
}

SampledSpectrum CollimatedBeamLight::Sample(const Ray&,
                                            const Hit_Payload& rec,
                                            const SampledWavelengths& lambda,
                                            Vector3f& light_direction,
                                            float& light_distance,
                                            float& pdf,
                                            Sampler&) const
{
    const Vector3f rel = rec.p - q;
    const float dist = glm::dot(rel, direction);
    if (dist <= Epsilon) {
        pdf = 0.0f;
        light_distance = 0.0f;
        return SampledSpectrum(0.0f);
    }
    const Vector3f in_plane = rel - dist * direction;
    const float s = glm::dot(in_plane, u_axis) / u_len;
    const float t = glm::dot(in_plane, v_axis) / v_len;
    if (circular) {
        const float dx = 2.0f * s - 1.0f;
        const float dy = 2.0f * t - 1.0f;
        if (dx * dx + dy * dy > 1.0f) {
            pdf = 0.0f;
            light_distance = 0.0f;
            return SampledSpectrum(0.0f);
        }
    } else if (s < 0.0f || s > 1.0f || t < 0.0f || t > 1.0f) {
        pdf = 0.0f;
        light_distance = 0.0f;
        return SampledSpectrum(0.0f);
    }

    light_direction = -direction;
    light_distance = dist;
    pdf = 1.0f;
    return irradiance_spec.Sample(lambda);
}

SampledSpectrum CollimatedBeamLight::Evaluate(const Ray&,
                                              const Hit_Payload&,
                                              const SampledWavelengths&,
                                              float& pdf) const
{
    pdf = 0.0f;
    return SampledSpectrum(0.0f);
}

LightLeSample CollimatedBeamLight::SampleLe(const SampledWavelengths& lambda, Sampler& sampler) const
{
    LightLeSample out;
    Vector2f st = sampler.get_2d_sample();
    if (circular) {
        const float r = std::sqrt(st.x);
        const float phi = 2.0f * PI * st.y;
        st = Vector2f(0.5f + 0.5f * r * std::cos(phi), 0.5f + 0.5f * r * std::sin(phi));
        st.x = glm::mix(photon_u_range.x, photon_u_range.y, st.x);
        st.y = glm::mix(photon_v_range.x, photon_v_range.y, st.y);
    } else {
        st.x = glm::mix(photon_u_range.x, photon_u_range.y, st.x);
        st.y = glm::mix(photon_v_range.x, photon_v_range.y, st.y);
    }
    const Vector3f p = q + st.x * u + st.y * v;
    out.ray = Ray(p, direction);
    out.normal = direction;
    out.pdf_pos = 1.0f / std::max(1e-8f, photon_area);
    out.pdf_dir = 1.0f;
    out.delta_direction = true;
    out.Le = irradiance_spec.Sample(lambda);
    return out;
}

float CollimatedBeamLight::GetPower() const
{
    return area * std::max(0.0f, Spectra::LinearSRGBLuminance(irradiance_rgb));
}

namespace {

void BuildOrthonormalBasis(const Vector3f& n, Vector3f& t, Vector3f& b)
{
    const Vector3f helper = std::abs(n.y) < 0.99f ? Vector3f(0.0f, 1.0f, 0.0f) : Vector3f(1.0f, 0.0f, 0.0f);
    t = glm::normalize(glm::cross(helper, n));
    b = glm::cross(n, t);
}

} // namespace

SpotLight::SpotLight(const Vector3f& pos,
                     const Vector3f& target,
                     const Vector3f& intensity,
                     float outer_angle_deg,
                     float inner_angle_deg)
    : position(pos),
      intensity_rgb(glm::max(intensity, Vector3f(0.0f))),
      intensity_spec(glm::max(intensity, Vector3f(0.0f)))
{
    Spectra::Init();
    const Vector3f d = target - pos;
    if (!(glm::length(d) > 0.0f))
        throw std::invalid_argument("SpotLight: target must differ from position");
    axis = glm::normalize(d);
    BuildOrthonormalBasis(axis, tangent, bitangent);
    const float outer = glm::clamp(outer_angle_deg, 0.1f, 89.9f);
    const float inner = glm::clamp(inner_angle_deg, 0.0f, outer);
    cos_outer = std::cos(glm::radians(outer));
    cos_inner = std::cos(glm::radians(inner));
    photon_axis = axis;
    photon_tangent = tangent;
    photon_bitangent = bitangent;
    photon_cos_max = cos_outer;
}

void SpotLight::SetPhotonCone(const Vector3f& photon_target, float half_angle_deg)
{
    const Vector3f d = photon_target - position;
    if (!(glm::length(d) > 0.0f))
        return;
    photon_axis = glm::normalize(d);
    BuildOrthonormalBasis(photon_axis, photon_tangent, photon_bitangent);
    photon_cos_max = std::cos(glm::radians(glm::clamp(half_angle_deg, 0.05f, 89.9f)));
}

float SpotLight::Falloff(const Vector3f& w) const
{
    const float c = glm::dot(w, axis);
    if (c <= cos_outer)
        return 0.0f;
    if (c >= cos_inner || cos_inner <= cos_outer)
        return 1.0f;
    const float t = (c - cos_outer) / (cos_inner - cos_outer);
    return t * t * (3.0f - 2.0f * t);
}

SampledSpectrum SpotLight::Sample(const Ray&,
                                  const Hit_Payload& rec,
                                  const SampledWavelengths& lambda,
                                  Vector3f& light_direction,
                                  float& light_distance,
                                  float& pdf,
                                  Sampler&) const
{
    const Vector3f to_light = position - rec.p;
    const float dist2 = glm::dot(to_light, to_light);
    if (!(dist2 > 1e-12f)) {
        pdf = 0.0f;
        return SampledSpectrum(0.0f);
    }
    const float dist = std::sqrt(dist2);
    light_direction = to_light / dist;
    light_distance = dist;
    const float falloff = Falloff(-light_direction);
    if (falloff <= 0.0f) {
        pdf = 0.0f;
        return SampledSpectrum(0.0f);
    }
    pdf = 1.0f;
    return intensity_spec.Sample(lambda) * (falloff / dist2);
}

SampledSpectrum SpotLight::Evaluate(const Ray&, const Hit_Payload&, const SampledWavelengths&, float& pdf) const
{
    pdf = 0.0f;
    return SampledSpectrum(0.0f);
}

LightLeSample SpotLight::SampleLe(const SampledWavelengths& lambda, Sampler& sampler) const
{
    LightLeSample out;
    // Uniform direction inside the photon cone.
    const Vector2f u = sampler.get_2d_sample();
    const float cos_theta = glm::mix(1.0f, photon_cos_max, u.x);
    const float sin_theta = std::sqrt(std::max(0.0f, 1.0f - cos_theta * cos_theta));
    const float phi = 2.0f * PI * u.y;
    const Vector3f w = glm::normalize(photon_tangent * (sin_theta * std::cos(phi)) +
                                      photon_bitangent * (sin_theta * std::sin(phi)) +
                                      photon_axis * cos_theta);
    const float falloff = Falloff(w);
    out.ray = Ray(position, w);
    out.normal = w;
    out.pdf_pos = 1.0f;
    out.pdf_dir = 1.0f / (2.0f * PI * std::max(1e-8f, 1.0f - photon_cos_max));
    out.delta_direction = true; // point emitter: no projected-area cosine
    out.Le = falloff > 0.0f ? intensity_spec.Sample(lambda) * falloff : SampledSpectrum(0.0f);
    return out;
}

float SpotLight::GetPower() const
{
    const float lum = std::max(0.0f, Spectra::LinearSRGBLuminance(intensity_rgb));
    return lum * 2.0f * PI * ((1.0f - cos_inner) + 0.5f * (cos_inner - cos_outer));
}

InfiniteAreaLight::InfiniteAreaLight(std::shared_ptr<HDRTexture> hdr, float scale)
    : hdr_texture(std::move(hdr)), scale(scale)
{
    if (!hdr_texture)
        throw std::invalid_argument("Environment light requires an HDR texture");

    const int width = hdr_texture->getWidth();
    const int height = hdr_texture->getHeight();
    if (width <= 0 || height <= 0)
        throw std::runtime_error("Cannot create an environment light from an invalid HDR texture");

    Spectra::Init();
    std::vector<float> weights(size_t(width) * height);
    for (int y = 0; y < height; ++y) {
        const float row_measure = EnvironmentRowMeasure(y, height);
        for (int x = 0; x < width; ++x) {
            const float u = (x + 0.5f) / width;
            const float v = (y + 0.5f) / height;
            const Vector3f color = hdr_texture->GetColor(u, v);
            weights[size_t(y) * width + x] = std::max(Spectra::LinearSRGBLuminance(color), 0.0f) * row_measure;
        }
    }
    table = AliasTable2D(weights, width, height);
}

SampledSpectrum InfiniteAreaLight::Sample(const Ray&,
                                          const Hit_Payload&,
                                          const SampledWavelengths& lambda,
                                          Vector3f& light_direction,
                                          float& light_distance,
                                          float& pdf,
                                          Sampler& sampler) const
{
    light_distance = Infinity;
    if (table.Sum() <= 0.0f) {
        pdf = 0.0f;
        return SampledSpectrum(0.0f);
    }

    const Vector2f sample_2d = sampler.get_2d_sample();
    Vector2f marginal_sample = sampler.get_2d_sample();
    const Vector2i pixel = table.Sample(sample_2d, marginal_sample);
    if (pixel.x < 0 || pixel.y < 0) {
        pdf = 0.0f;
        return SampledSpectrum(0.0f);
    }

    const int width = hdr_texture->getWidth();
    const int height = hdr_texture->getHeight();
    const Vector2f texel_sample = sampler.get_2d_sample();
    const float u = (static_cast<float>(pixel.x) + texel_sample.x) / static_cast<float>(width);
    const float theta_min = PI * static_cast<float>(pixel.y) / static_cast<float>(height);
    const float theta_max = PI * static_cast<float>(pixel.y + 1) / static_cast<float>(height);
    const float cos_theta = glm::mix(std::cos(theta_min), std::cos(theta_max), texel_sample.y);
    const float v = std::acos(glm::clamp(cos_theta, -1.0f, 1.0f)) * INV_PI;
    light_direction = SphericalToCartesian(u, v);

    const Vector3f color = hdr_texture->GetColor(u, v) * scale;
    pdf = EnvironmentDirectionalPdf(table, pixel.x, pixel.y, width, height);
    return RGBIlluminantSpectrum(color).Sample(lambda);
}

SampledSpectrum InfiniteAreaLight::EvaluateFull(const Ray& r_in,
                                                const SampledWavelengths& lambda,
                                                bool need_pdf,
                                                Vector3f* out_rgb,
                                                float& pdf) const
{
    pdf = 0.0f;
    if (table.Sum() <= 0.0f) {
        if (out_rgb)
            *out_rgb = Vector3f(0.0f);
        return SampledSpectrum(0.0f);
    }

    const Vector3f dir = glm::normalize(r_in.direction());
    const Vector2f uv = CartesianToSpherical(dir);
    const Vector3f color = hdr_texture->GetColor(uv.x, uv.y) * scale;
    if (out_rgb)
        *out_rgb = color;

    if (need_pdf) {
        const int width = hdr_texture->getWidth();
        const int height = hdr_texture->getHeight();
        const int x = std::clamp(static_cast<int>(uv.x * width), 0, width - 1);
        const int y = std::clamp(static_cast<int>(uv.y * height), 0, height - 1);
        pdf = EnvironmentDirectionalPdf(table, x, y, width, height);
    }
    return RGBIlluminantSpectrum(color).Sample(lambda);
}

SampledSpectrum InfiniteAreaLight::Evaluate(const Ray& r_in,
                                            const Hit_Payload&,
                                            const SampledWavelengths& lambda,
                                            float& pdf) const
{
    return EvaluateFull(r_in, lambda, true, nullptr, pdf);
}

LightLeSample InfiniteAreaLight::SampleLe(const SampledWavelengths&, Sampler&) const
{
    return {};
}

Vector3f InfiniteAreaLight::EvaluateRGB(const Ray& r_in) const
{
    if (!hdr_texture || table.Sum() <= 0.0f)
        return Vector3f(0.0f);
    const Vector2f uv = CartesianToSpherical(glm::normalize(r_in.direction()));
    return hdr_texture->GetColor(uv.x, uv.y) * scale;
}

float InfiniteAreaLight::GetPower() const
{
    const int width = hdr_texture->getWidth();
    const int height = hdr_texture->getHeight();
    if (width <= 0 || height <= 0)
        return 0.0f;
    return table.Sum() * scale * 2.0f * PI / static_cast<float>(width);
}

std::shared_ptr<Hittable> InfiniteAreaLight::GetShape() const
{
    return nullptr;
}
