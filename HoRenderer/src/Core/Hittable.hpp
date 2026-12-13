/*
    Created by Yinghao He on 2025-05-18
*/
#pragma once

#include "Ray.hpp"
#include "AABB.hpp"
#include "Spectrum.hpp"

class Hittable;

class Hit_Payload {
public:    
    Vector3f p;
    Vector3f normal;
    Vector3f geometric_normal = Vector3f(0.0f);
    Vector3f tangent = Vector3f(0.0f);
    Vector3f bitangent = Vector3f(0.0f);
    float t;
    bool front_face;
    // Non-owning: shapes (or the integrator, for medium variants) keep the material alive.
    const Material* mat = nullptr;
    Vector2f uv;
    const Hittable* hit_object = nullptr;
    int interior_medium_id = -1;  // Internal medium ID, -1 means vacuum
    int exterior_medium_id = -1;  // External medium ID, -1 means vacuum
    // Integrator context. Standalone BSDF callers retain object-local transport.
    bool scene_transport = false;
    SampledWavelengths lambda;
    // Active absolute IOR of the owning interior at lambda.Hero(). The integrator
    // supplies this on exits so a UV-varying entry IOR remains frozen for the segment.
    float interior_ior = 0.0f;
    // Active absolute IOR of the surrounding exterior medium at lambda.Hero() (> 0 overrides Material::ExteriorIOR()).
    float exterior_ior = 0.0f;

public:
    void set_face_normal(const Ray &r, const Vector3f &outward_normal);
    void set_face_normals(const Ray &r,
                          const Vector3f &outward_geometric_normal,
                          const Vector3f &outward_shading_normal);
};

class Hittable{
public:
    virtual ~Hittable() = default;
    virtual bool isHit(const Ray &r, Vector2f t_interval, Hit_Payload &rec) const = 0;
    virtual AABB getBoundingBox() const = 0;
    // True if a shadow ray could pass through some surface of this object:
    // a material-free medium boundary or a cutout (opacity < 1). Conservative.
    virtual bool HasNonOpaqueSurfaces() const { return true; }
};
