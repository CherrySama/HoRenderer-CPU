/*
    Created by Yinghao He on 2025-06-22
*/
#pragma once

#include "Util.hpp"
#include "Shape.hpp"
#include "Scene.hpp"
#include "Texture.hpp"
#include "Spectrum.hpp"

struct LightLeSample {
    Ray ray;
    Vector3f normal = Vector3f(0.0f);
    SampledSpectrum Le{0.0f};
    float pdf_pos = 0.0f;
    float pdf_dir = 0.0f;
    bool delta_direction = false;
};

class Light {
public:
    virtual ~Light() = default;

    virtual SampledSpectrum Sample(const Ray& r_in,
                                   const Hit_Payload& rec,
                                   const SampledWavelengths& lambda,
                                   Vector3f& light_direction,
                                   float& light_distance,
                                   float& pdf,
                                   Sampler& sampler) const = 0;
    virtual SampledSpectrum Evaluate(const Ray& r_in,
                                     const Hit_Payload& rec,
                                     const SampledWavelengths& lambda,
                                     float& pdf) const = 0;
    virtual LightLeSample SampleLe(const SampledWavelengths& lambda, Sampler& sampler) const = 0;
    virtual float GetPower() const = 0;
    virtual std::shared_ptr<Hittable> GetShape() const = 0;
    virtual bool IsDeltaLight() const { return false; }

    bool CastsCaustics() const { return casts_caustics; }
    void SetCastsCaustics(bool enabled) { casts_caustics = enabled; }

private:
    bool casts_caustics = true;
};

class QuadAreaLight : public Light {
public:
    explicit QuadAreaLight(std::shared_ptr<Quad> quad)
        : quad(std::move(quad))
    {
        area = glm::length(glm::cross(this->quad->get_u(), this->quad->get_v()));
    }

    SampledSpectrum Sample(const Ray& r_in,
                           const Hit_Payload& rec,
                           const SampledWavelengths& lambda,
                           Vector3f& light_direction,
                           float& light_distance,
                           float& pdf,
                           Sampler& sampler) const override;
    SampledSpectrum Evaluate(const Ray& r_in,
                             const Hit_Payload& rec,
                             const SampledWavelengths& lambda,
                             float& pdf) const override;
    LightLeSample SampleLe(const SampledWavelengths& lambda, Sampler& sampler) const override;
    float GetPower() const override;
    std::shared_ptr<Hittable> GetShape() const override;

private:
    std::shared_ptr<Quad> quad;
    float area;
};

class SphereAreaLight : public Light {
public:
    explicit SphereAreaLight(std::shared_ptr<Sphere> sphere)
        : sphere(std::move(sphere))
    {
        center = this->sphere->getCenter();
        radius = this->sphere->getRadius();
        area = 4.0f * PI * radius * radius;
    }

    SampledSpectrum Sample(const Ray& r_in,
                           const Hit_Payload& rec,
                           const SampledWavelengths& lambda,
                           Vector3f& light_direction,
                           float& light_distance,
                           float& pdf,
                           Sampler& sampler) const override;
    SampledSpectrum Evaluate(const Ray& r_in,
                             const Hit_Payload& rec,
                             const SampledWavelengths& lambda,
                             float& pdf) const override;
    LightLeSample SampleLe(const SampledWavelengths& lambda, Sampler& sampler) const override;
    float GetPower() const override;
    std::shared_ptr<Hittable> GetShape() const override;

private:
    Vector3f SampleSphereSurface(Sampler& sampler) const;

private:
    std::shared_ptr<Sphere> sphere;
    Vector3f center;
    float radius;
    float area;
};

// Collimated parallel beam with a finite rectangular (or circular) aperture.
// Supports exact delta NEE for unrefracted direct beams and photon emission for dispersive caustics.
class CollimatedBeamLight : public Light {
public:
    CollimatedBeamLight(const Vector3f& corner_q,
                        const Vector3f& edge_u,
                        const Vector3f& edge_v,
                        const Vector3f& irradiance_rgb,
                        bool circular_aperture = false);

    SampledSpectrum Sample(const Ray& r_in,
                           const Hit_Payload& rec,
                           const SampledWavelengths& lambda,
                           Vector3f& light_direction,
                           float& light_distance,
                           float& pdf,
                           Sampler& sampler) const override;
    SampledSpectrum Evaluate(const Ray& r_in,
                             const Hit_Payload& rec,
                             const SampledWavelengths& lambda,
                             float& pdf) const override;
    LightLeSample SampleLe(const SampledWavelengths& lambda, Sampler& sampler) const override;
    float GetPower() const override;
    std::shared_ptr<Hittable> GetShape() const override { return nullptr; }
    bool IsDeltaLight() const override { return true; }

    // Restricts SampleLe photon emission to [u_min, u_max] x [v_min, v_max] inside [0, 1]^2
    // while keeping full-aperture direct NEE illumination.
    void SetPhotonWindow(float u_min, float u_max, float v_min, float v_max);

private:
    Vector3f q;
    Vector3f u;
    Vector3f v;
    Vector3f u_axis;
    Vector3f v_axis;
    float u_len = 0.0f;
    float v_len = 0.0f;
    Vector3f direction;
    float area = 0.0f;
    bool circular = false;
    Vector2f photon_u_range{0.0f, 1.0f};
    Vector2f photon_v_range{0.0f, 1.0f};
    float photon_area = 0.0f;
    Vector3f irradiance_rgb{0.0f};
    RGBIlluminantSpectrum irradiance_spec;
};

// Point spotlight with smooth cone falloff (pbrt-style smoothstep between outer and inner cone).
// `intensity_rgb` is radiant intensity on the axis (W/sr per unit spectrum, D65-relative).
// Delta position: exact NEE with inverse-square falloff and photon emission for caustics.
class SpotLight : public Light {
public:
    SpotLight(const Vector3f& position,
              const Vector3f& target,
              const Vector3f& intensity_rgb,
              float outer_angle_deg,
              float inner_angle_deg);

    SampledSpectrum Sample(const Ray& r_in,
                           const Hit_Payload& rec,
                           const SampledWavelengths& lambda,
                           Vector3f& light_direction,
                           float& light_distance,
                           float& pdf,
                           Sampler& sampler) const override;
    SampledSpectrum Evaluate(const Ray& r_in,
                             const Hit_Payload& rec,
                             const SampledWavelengths& lambda,
                             float& pdf) const override;
    LightLeSample SampleLe(const SampledWavelengths& lambda, Sampler& sampler) const override;
    float GetPower() const override;
    std::shared_ptr<Hittable> GetShape() const override { return nullptr; }
    bool IsDeltaLight() const override { return true; }

    // Restricts photon emission to a narrower cone around `photon_target` (e.g. the caustic-casting object)
    // so caustic photons are not wasted on directly lit diffuse surfaces. Direct NEE keeps the full cone.
    void SetPhotonCone(const Vector3f& photon_target, float half_angle_deg);

private:
    float Falloff(const Vector3f& w_world) const;

private:
    Vector3f position;
    Vector3f axis;
    Vector3f tangent;
    Vector3f bitangent;
    float cos_outer = 0.0f;
    float cos_inner = 1.0f;
    Vector3f photon_axis;
    Vector3f photon_tangent;
    Vector3f photon_bitangent;
    float photon_cos_max = 0.0f;
    Vector3f intensity_rgb{0.0f};
    RGBIlluminantSpectrum intensity_spec;
};

class InfiniteAreaLight : public Light {
public:
    InfiniteAreaLight(std::shared_ptr<HDRTexture> hdr, float scale = 1.0f);

    SampledSpectrum Sample(const Ray& r_in,
                           const Hit_Payload& rec,
                           const SampledWavelengths& lambda,
                           Vector3f& light_direction,
                           float& light_distance,
                           float& pdf,
                           Sampler& sampler) const override;
    SampledSpectrum Evaluate(const Ray& r_in,
                             const Hit_Payload& rec,
                             const SampledWavelengths& lambda,
                             float& pdf) const override;
    SampledSpectrum EvaluateFull(const Ray& r_in,
                                 const SampledWavelengths& lambda,
                                 bool need_pdf,
                                 Vector3f* out_rgb,
                                 float& pdf) const;
    LightLeSample SampleLe(const SampledWavelengths& lambda, Sampler& sampler) const override;
    Vector3f EvaluateRGB(const Ray& r_in) const;
    float GetPower() const override;
    std::shared_ptr<Hittable> GetShape() const override;

private:
    std::shared_ptr<HDRTexture> hdr_texture;
    AliasTable2D table;
    float scale;
};
