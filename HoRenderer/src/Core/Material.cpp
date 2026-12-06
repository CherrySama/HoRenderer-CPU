/*
	Created by Yinghao He on 2025-05-21
*/
#include "Material.hpp"
#include "Hittable.hpp"

namespace {

bool IsFiniteNonZeroVector(const Vector3f& value)
{
    return std::isfinite(value.x) &&
           std::isfinite(value.y) &&
           std::isfinite(value.z) &&
           glm::length2(value) > Epsilon * Epsilon;
}

} // namespace

ShadingFrame::ShadingFrame(const Hit_Payload& hit, const Vector3f& normal, const Texture* tangent_map)
    : z(normal)
{
    x = hit.tangent - z * glm::dot(hit.tangent, z);
    if (glm::dot(x, x) < 1e-12f)
        x = glm::cross(std::abs(z.z) < 0.999f ? Vector3f(0, 0, 1) : Vector3f(0, 1, 0), z);
    x = glm::normalize(x);
    y = glm::cross(z, x);
    if (tangent_map) {
        const Vector3f mapped = tangent_map->GetColor(hit.uv.x, hit.uv.y) * 2.0f - Vector3f(1);
        const Vector3f direction = mapped.x * x + mapped.y * y;
        if (glm::dot(direction, direction) > 1e-12f) {
            x = glm::normalize(direction);
            y = glm::cross(z, x);
        }
    }
}

SampledSpectrum Material::Emit(const Ray& r_in, const Hit_Payload& rec, float u, float v) const
{
	return SampledSpectrum(0.0f);
}

bool Material::IsScatteringDirectionValid(const Hit_Payload& rec,
                                          const Vector3f& view_direction,
                                          const Vector3f& scatter_direction) const
{
    Vector3f geometric_normal = rec.geometric_normal;
    if (glm::length2(geometric_normal) <= Epsilon * Epsilon) {
        geometric_normal = rec.normal;
    }

    const float side_product = glm::dot(view_direction, geometric_normal) *
                               glm::dot(scatter_direction, geometric_normal);
    return side_product > 0.0f || (side_product < 0.0f && SupportsTransmission());
}

Vector3f Material::GetSurfaceNormal(const Hit_Payload& rec) const
{
    return MappedNormal(rec, normal_texture.get());
}

Vector3f Material::MappedNormal(const Hit_Payload& rec, const Texture* map)
{
    const Vector3f fallback_normal(0.0f, 0.0f, 1.0f);
    Vector3f surface_normal = IsFiniteNonZeroVector(rec.normal)
        ? glm::normalize(rec.normal)
        : (IsFiniteNonZeroVector(rec.geometric_normal)
            ? glm::normalize(rec.geometric_normal)
            : fallback_normal);

    if (map != nullptr) {
        Vector3f tangent_normal = map->GetColor(rec.uv.x, rec.uv.y);
        Vector3f mapped_normal = glm::normalize(tangent_normal * 2.0f - 1.0f);
        if (!IsFiniteNonZeroVector(mapped_normal)) {
            mapped_normal = Vector3f(0.0f, 0.0f, 1.0f);
        }
        Vector3f tangent = rec.tangent - surface_normal * glm::dot(surface_normal, rec.tangent);
        if (IsFiniteNonZeroVector(tangent)) {
            tangent = glm::normalize(tangent);
            Vector3f bitangent = glm::cross(surface_normal, tangent);
            if (glm::dot(bitangent, rec.bitangent) < 0.0f) bitangent = -bitangent;
            surface_normal = glm::normalize(mapped_normal.x * tangent +
                                            mapped_normal.y * bitangent +
                                            mapped_normal.z * surface_normal);
        } else {
            surface_normal = ToWorld(mapped_normal, surface_normal);
        }

        if (glm::length2(rec.geometric_normal) > Epsilon * Epsilon &&
            glm::dot(surface_normal, rec.geometric_normal) < 0.0f) {
            surface_normal = -surface_normal;
        }
    }
    
    return surface_normal;
}
