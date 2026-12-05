/*
    Created by Yinghao He on 2025-05-18
*/
#include "Shape.hpp"
#include "Embree.hpp"
#include "Material.hpp"

namespace {

void BuildFallbackTangentFrame(const Vector3f& normal,
                               Vector3f& tangent,
                               Vector3f& bitangent)
{
    const float normal_length = glm::length(normal);
    if (normal_length <= Epsilon) {
        tangent = Vector3f(0.0f);
        bitangent = Vector3f(0.0f);
        return;
    }

    const Vector3f n = normal / normal_length;
    const Vector3f reference = std::abs(n.z) < 0.999f
        ? Vector3f(0.0f, 0.0f, 1.0f)
        : Vector3f(0.0f, 1.0f, 0.0f);
    tangent = glm::normalize(glm::cross(reference, n));
    bitangent = glm::normalize(glm::cross(n, tangent));
}

void SetHitTangentFrame(Hit_Payload& rec,
                        const Vector3f& outward_normal,
                        const Vector3f& outward_tangent,
                        const Vector3f& outward_bitangent)
{
    const float normal_length = glm::length(outward_normal);
    if (normal_length <= Epsilon) {
        rec.tangent = Vector3f(0.0f);
        rec.bitangent = Vector3f(0.0f);
        return;
    }

    const Vector3f n = outward_normal / normal_length;
    Vector3f tangent = outward_tangent - n * glm::dot(n, outward_tangent);
    if (glm::length2(tangent) <= Epsilon * Epsilon) {
        BuildFallbackTangentFrame(n, tangent, rec.bitangent);
        rec.tangent = tangent;
        if (!rec.front_face) {
            rec.bitangent = -rec.bitangent;
        }
        return;
    }

    tangent = glm::normalize(tangent);
    const float handedness = glm::dot(glm::cross(n, tangent), outward_bitangent) < 0.0f
        ? -1.0f
        : 1.0f;
    rec.tangent = tangent;
    rec.bitangent = handedness * glm::normalize(glm::cross(rec.geometric_normal, tangent));
}

} // namespace


bool Sphere::isHit(const Ray &r, Vector2f t_interval, Hit_Payload &rec) const
{
    Vector3f oc = center - r.origin();
    float a = glm::dot(r.direction(), r.direction());
    float h = glm::dot(r.direction(), oc);   // make b = -2h
    float c = glm::dot(oc, oc) - radius*radius;
    float discriminant = h * h -  a * c; //
    

    if (discriminant > 0) { 
        float sqrt_d = std::sqrtf(discriminant);
        float root = (h - sqrt_d) / a; 
        if (isInInterval(t_interval, root)){
            rec.t = root;
            rec.p = r.at(rec.t);
            // rec.normal = (rec.p - center) / radius;
            Vector3f outward_normal = (rec.p - center) / radius;
            rec.set_face_normal(r, outward_normal);
            SetHitTangentFrame(rec,
                               outward_normal,
                               Vector3f(-outward_normal.z, 0.0f, outward_normal.x),
                               glm::cross(outward_normal,
                                          Vector3f(-outward_normal.z, 0.0f, outward_normal.x)));
            rec.mat = mat.get();
            rec.uv = getSphereUV(rec.p);
            rec.hit_object = this;
            rec.interior_medium_id = interior_id;
            rec.exterior_medium_id = exterior_id;
            return true;
        }
        root = (h + sqrt_d) / a;
        if (isInInterval(t_interval, root)){
            rec.t = root;
            rec.p = r.at(rec.t);
            Vector3f outward_normal = (rec.p - center) / radius;
            rec.set_face_normal(r, outward_normal);
            SetHitTangentFrame(rec,
                               outward_normal,
                               Vector3f(-outward_normal.z, 0.0f, outward_normal.x),
                               glm::cross(outward_normal,
                                          Vector3f(-outward_normal.z, 0.0f, outward_normal.x)));
            rec.mat = mat.get();
            rec.uv = getSphereUV(rec.p);
            rec.hit_object = this;
            rec.interior_medium_id = interior_id;
            rec.exterior_medium_id = exterior_id;
            return true;
        }
    }

    return false;
}

Vector2f Sphere::getSphereUV(const Vector3f &hit_point) const
{
    Vector3f unit_p = glm::normalize(hit_point - center);
    float theta = std::acos(glm::clamp(unit_p.y, -1.0f, 1.0f));
    float phi = std::atan2(unit_p.z, unit_p.x);

    if (phi < 0)
        phi += 2.0f * PI;

    float u = phi / (2.0f * PI);
    float v = theta / PI;
    return Vector2f(u, v);
}

bool Quad::isHit(const Ray &r, Vector2f t_interval, Hit_Payload &rec) const
{
    // Compute the intersection of a ray and a plane
    float denom = glm::dot(normal, r.direction());
    
    // If the ray is parallel or nearly parallel to the plane, there is no intersection
    if (std::fabs(denom) < 1e-6)
        return false;
    
    // Calculate the intersection parameter t
    float t = (D - glm::dot(normal, r.origin())) / denom;
    
    // Check if t is in the valid range
    if (t < t_interval.x || t > t_interval.y)
        return false;
    
    // Calculate intersection points
    Vector3f hit_point = r.at(t);
    
    // Calculate the vector from the intersection point to the center
    Vector3f hit_vec = hit_point - Q;
    
    // Compute parameter coordinates (alpha, beta)
    float alpha = glm::dot(w, glm::cross(hit_vec, v));
    float beta = glm::dot(w, glm::cross(u, hit_vec));
    
    // Check if it is within the rectangle
    if (alpha < -Epsilon || alpha > 1 + Epsilon || beta < -Epsilon || beta > 1 + Epsilon)
        return false;
    
    rec.t = t;
    rec.p = hit_point;
    rec.set_face_normal(r, normal);
    SetHitTangentFrame(rec, normal, u, v);
    rec.mat = mat.get();
    rec.uv = Vector2f(alpha, beta);
    rec.hit_object = this;
    rec.interior_medium_id = interior_id;
    rec.exterior_medium_id = exterior_id;

    return true;
}

bool Box::isHit(const Ray &r, Vector2f t_interval, Hit_Payload &rec) const {
    Hit_Payload temp_rec;
    bool hit_anything = false;
    float closest_t = t_interval.y;
    
    // Check the intersection of the ray with each face
    for (const auto& side : sides) {
        if (side->isHit(r, Vector2f(t_interval.x, closest_t), temp_rec)) {
            hit_anything = true;
            closest_t = temp_rec.t;
            rec = temp_rec;
            rec.hit_object = this;
        }
    }
    
    return hit_anything;
}

void Box::CreateSides(const Vector3f& center, const Vector3f& dimensions, const Transform& transform)
{
    sides.clear();
    Vector3f half_dim = dimensions * 0.5f;
    
    // bottom (y-)
    sides.push_back(std::make_shared<Quad>(
        Vector3f(center.x - half_dim.x, center.y - half_dim.y, center.z - half_dim.z), // Q
        Vector3f(dimensions.x, 0, 0),                                                   // u
        Vector3f(0, 0, dimensions.z),                                                   // v
        transform, mat, interior_id, exterior_id));

    // top (y+)
    sides.push_back(std::make_shared<Quad>(
        Vector3f(center.x - half_dim.x, center.y + half_dim.y, center.z + half_dim.z), // Q
        Vector3f(dimensions.x, 0, 0),                                                   // u
        Vector3f(0, 0, -dimensions.z),                                                  // v
        transform, mat, interior_id, exterior_id));

    // front (z+)
    sides.push_back(std::make_shared<Quad>(
        Vector3f(center.x - half_dim.x, center.y - half_dim.y, center.z + half_dim.z), // Q
        Vector3f(dimensions.x, 0, 0),                                                   // u
        Vector3f(0, dimensions.y, 0),                                                   // v
        transform, mat, interior_id, exterior_id));

    // back (z-)
    sides.push_back(std::make_shared<Quad>(
        Vector3f(center.x + half_dim.x, center.y - half_dim.y, center.z - half_dim.z), // Q
        Vector3f(-dimensions.x, 0, 0),                                                  // u
        Vector3f(0, dimensions.y, 0),                                                   // v
        transform, mat, interior_id, exterior_id));

    // right (x+)
    sides.push_back(std::make_shared<Quad>(
        Vector3f(center.x + half_dim.x, center.y - half_dim.y, center.z - half_dim.z), // Q
        Vector3f(0, dimensions.y, 0),                                                   // u
        Vector3f(0, 0, dimensions.z),                                                   // v
        transform, mat, interior_id, exterior_id));

    // left (x-)
    sides.push_back(std::make_shared<Quad>(
        Vector3f(center.x - half_dim.x, center.y - half_dim.y, center.z + half_dim.z), // Q
        Vector3f(0, dimensions.y, 0),                                                   // u
        Vector3f(0, 0, -dimensions.z),                                                  // v
        transform, mat, interior_id, exterior_id));

    if (!sides.empty()) {
        bbox = sides[0]->getBoundingBox();
        for (size_t i = 1; i < sides.size(); i++) {
            Vector3f side_min = sides[i]->getBoundingBox().min();
            Vector3f side_max = sides[i]->getBoundingBox().max();
            
            Vector3f current_min = bbox.min();
            Vector3f current_max = bbox.max();
            
            min_corner = Vector3f(std::min(current_min.x, side_min.x),
                                 std::min(current_min.y, side_min.y),
                                 std::min(current_min.z, side_min.z));
            max_corner = Vector3f(std::max(current_max.x, side_max.x),
                                 std::max(current_max.y, side_max.y),
                                 std::max(current_max.z, side_max.z));
            bbox = AABB(min_corner, max_corner);
        }
    }
}

Mesh::Mesh(const std::string& obj_path, const Transform& transform,
           std::shared_ptr<Material> material, int interior_medium_id, int exterior_medium_id)
    : Mesh(LoadOBJ(obj_path),
           MeshMaterialBindings{material, {}, !material && interior_medium_id != exterior_medium_id},
           transform, interior_medium_id, exterior_medium_id)
{
}

Mesh::Mesh(MeshData data, const MeshMaterialBindings& bindings, const Transform& transform,
           int interior_medium_id, int exterior_medium_id)
    : vertices(std::move(data.vertices)), normals(std::move(data.normals)),
      texcoords(std::move(data.texcoords)), indices(std::move(data.indices)),
      triangle_material_slots(std::move(data.material_slots)),
      interior_id(interior_medium_id), exterior_id(exterior_medium_id)
{
    if (vertices.empty() || indices.empty() || triangle_material_slots.size() != indices.size() ||
        (!normals.empty() && normals.size() != vertices.size()) ||
        (!texcoords.empty() && texcoords.size() != vertices.size()))
        throw std::invalid_argument("Invalid MeshData array sizes");
    for (const auto& triangle : indices)
        for (int v = 0; v < 3; ++v)
            if (triangle[v] < 0 || static_cast<size_t>(triangle[v]) >= vertices.size())
                throw std::invalid_argument("Mesh triangle vertex index out of range");

    materials.assign(data.slots.size(), bindings.all);
    std::map<std::string, size_t> names;
    for (size_t i = 0; i < data.slots.size(); ++i)
        if (!names.emplace(data.slots[i].name, i).second)
            throw std::invalid_argument("Duplicate mesh material slot: " + data.slots[i].name);
    if (bindings.medium_boundary &&
        (interior_id == exterior_id || bindings.all || !bindings.overrides.empty()))
        throw std::invalid_argument("A mesh medium boundary requires different medium IDs and no surface bindings");
    for (const auto& [name, material] : bindings.overrides) {
        const auto slot = names.find(name);
        if (slot == names.end()) throw std::invalid_argument("Unknown mesh material slot: " + name);
        if (!material) throw std::invalid_argument("Null mesh material override: " + name);
        materials[slot->second] = material;
    }
    for (size_t slot : triangle_material_slots) {
        if (slot >= materials.size()) throw std::invalid_argument("Mesh material slot index out of range");
        if (!materials[slot] && !bindings.medium_boundary)
            throw std::invalid_argument("Unbound mesh material slot: " +
                (data.slots[slot].name.empty() ? std::string("<default>") : data.slots[slot].name));
    }

    if (normals.empty()) {
        normals.resize(vertices.size(), Vector3f(0.0f));
        CalculateFaceNormals();
    }
    ApplyTransform(transform);
    CalculateBoundingBox();
    // All input/binding validation precedes allocation. Construction failure must
    // release handles too: C++ does not invoke ~Mesh for a failed constructor.
    try {
        embree_device = AcquireEmbreeDevice();
        CommitEmbree();
    } catch (...) {
        ReleaseEmbree();
        throw;
    }
}

Mesh::~Mesh()
{
    ReleaseEmbree();
}

void Mesh::ReleaseEmbree()
{
    if (embree_geometry) rtcReleaseGeometry(embree_geometry);
    if (embree_scene) rtcReleaseScene(embree_scene);
    if (embree_device) rtcReleaseDevice(embree_device);
    embree_geometry = nullptr;
    embree_scene = nullptr;
    embree_device = nullptr;
}

void Mesh::CommitEmbree()
{
    // create scene
    embree_scene = rtcNewScene(embree_device);
    if (!embree_scene) throw std::runtime_error("Failed to create Embree scene");
    
    // create triangle mesh geometry
    embree_geometry = rtcNewGeometry(embree_device, RTC_GEOMETRY_TYPE_TRIANGLE);
    if (!embree_geometry) throw std::runtime_error("Failed to create Embree geometry");

    // set up geometry buffer
    float* vertex_buffer = (float*)rtcSetNewGeometryBuffer(
        embree_geometry, RTC_BUFFER_TYPE_VERTEX, 0, RTC_FORMAT_FLOAT3, 
        3 * sizeof(float), vertices.size());
    if (!vertex_buffer) throw std::runtime_error("Failed to allocate Embree vertex buffer");
    
    for (size_t i = 0; i < vertices.size(); i++) {
        vertex_buffer[3 * i + 0] = vertices[i].x;
        vertex_buffer[3 * i + 1] = vertices[i].y;
        vertex_buffer[3 * i + 2] = vertices[i].z;
    }

    // set up the index buffer
    unsigned int* index_buffer = (unsigned int*)rtcSetNewGeometryBuffer(
        embree_geometry, RTC_BUFFER_TYPE_INDEX, 0, RTC_FORMAT_UINT3,
        3 * sizeof(unsigned int), indices.size());
    if (!index_buffer) throw std::runtime_error("Failed to allocate Embree index buffer");
    
    for (size_t i = 0; i < indices.size(); i++) {
        index_buffer[3 * i + 0] = indices[i].x;
        index_buffer[3 * i + 1] = indices[i].y;
        index_buffer[3 * i + 2] = indices[i].z;
    }

    rtcCommitGeometry(embree_geometry);
    rtcAttachGeometry(embree_scene, embree_geometry);
    rtcCommitScene(embree_scene);
    if (rtcGetDeviceError(embree_device) != RTC_ERROR_NONE)
        throw std::runtime_error("Failed to commit Embree mesh");
}

void Mesh::CalculateFaceNormals()
{
    bool needs_calculation = false;
    for (const auto& normal : normals) {
        if (glm::length(normal) < Epsilon) {
            needs_calculation = true;
            break;
        }
    }

    if (!needs_calculation)
        return;

    std::fill(normals.begin(), normals.end(), Vector3f(0.0f));
    
    // Calculate the face normal of each triangle
    for (size_t i = 0; i < indices.size(); i++) {
        const Vector3i& triangle = indices[i];
        Vector3f v0 = vertices[triangle.x];
        Vector3f v1 = vertices[triangle.y];
        Vector3f v2 = vertices[triangle.z];

        Vector3f face_normal = glm::normalize(glm::cross(v1 - v0, v2 - v0));

        // set surface normal for each point of each triangle
        normals[triangle.x] += face_normal;
        normals[triangle.y] += face_normal;
        normals[triangle.z] += face_normal;
    }

    for (auto& normal : normals) {
        float length = glm::length(normal);
        if (length > Epsilon) {
            normal = normal / length;  
        } else {
            normal = Vector3f(0.0f, 1.0f, 0.0f);
        }
    }
}

void Mesh::ApplyTransform(const Transform& transform)
{
    if (transform.IsIdentity())
        return;

    for (auto& vertex : vertices) 
        vertex = transform.TransformPoint(vertex);

    for (auto& normal : normals) {
        if (glm::length(normal) > Epsilon) {
            normal = transform.TransformNormal(normal);
            normal = glm::normalize(normal);
        }
    }
}

void Mesh::CalculateBoundingBox()
{
    if (vertices.empty()) {
        bbox = AABB();
        return;
    }

    Vector3f min_point = vertices[0];
    Vector3f max_point = vertices[0];

    for (const auto& vertex : vertices) {
        min_point = Vector3f(std::fmin(min_point.x, vertex.x),
                            std::fmin(min_point.y, vertex.y),
                            std::fmin(min_point.z, vertex.z));
        max_point = Vector3f(std::fmax(max_point.x, vertex.x),
                            std::fmax(max_point.y, vertex.y),
                            std::fmax(max_point.z, vertex.z));
    }

    bbox = AABB(min_point, max_point);
}

Vector3f Mesh::InterpolateNormal(int triangle_id, float u, float v) const
{
    const Vector3i& triangle = indices[triangle_id];
    float w = 1.0f - u - v;

    Vector3f normal = w * normals[triangle.x] + u * normals[triangle.y] + v * normals[triangle.z];
    float length = glm::length(normal);
    if (length > Epsilon) {
        return normal / length;
    } else {
        Vector3f v0 = vertices[triangle.x];
        Vector3f v1 = vertices[triangle.y];
        Vector3f v2 = vertices[triangle.z];
        return glm::normalize(glm::cross(v1 - v0, v2 - v0));
    }
}

Vector2f Mesh::InterpolateTexCoord(int triangle_id, float u, float v) const
{
    const Vector3i& triangle = indices[triangle_id];
    float w = 1.0f - u - v;

    return w * texcoords[triangle.x] + u * texcoords[triangle.y] + v * texcoords[triangle.z];
}

void Mesh::ComputeTangentFrame(int triangle_id, Vector3f& tangent, Vector3f& bitangent) const
{
    const Vector3i& triangle = indices[triangle_id];
    const Vector3f edge_1 = vertices[triangle.y] - vertices[triangle.x];
    const Vector3f edge_2 = vertices[triangle.z] - vertices[triangle.x];
    const Vector3f unnormalized_geometric_normal = glm::cross(edge_1, edge_2);
    const float normal_length = glm::length(unnormalized_geometric_normal);
    if (normal_length <= Epsilon) {
        tangent = Vector3f(0.0f);
        bitangent = Vector3f(0.0f);
        return;
    }
    const Vector3f geometric_normal = unnormalized_geometric_normal / normal_length;

    if (texcoords.empty()) {
        BuildFallbackTangentFrame(geometric_normal, tangent, bitangent);
        return;
    }

    const Vector2f uv_1 = texcoords[triangle.y] - texcoords[triangle.x];
    const Vector2f uv_2 = texcoords[triangle.z] - texcoords[triangle.x];
    const float determinant = uv_1.x * uv_2.y - uv_1.y * uv_2.x;
    if (std::abs(determinant) <= Epsilon) {
        BuildFallbackTangentFrame(geometric_normal, tangent, bitangent);
        return;
    }

    tangent = (edge_1 * uv_2.y - edge_2 * uv_1.y) / determinant;
    bitangent = (edge_2 * uv_1.x - edge_1 * uv_2.x) / determinant;
}

bool Mesh::isHit(const Ray& r, Vector2f t_interval, Hit_Payload& rec) const
{
    RTCRayHit rayhit;
    rayhit.ray.org_x = r.origin().x;
    rayhit.ray.org_y = r.origin().y;
    rayhit.ray.org_z = r.origin().z;
    rayhit.ray.dir_x = r.direction().x;
    rayhit.ray.dir_y = r.direction().y;
    rayhit.ray.dir_z = r.direction().z;
    rayhit.ray.tnear = t_interval.x;
    rayhit.ray.tfar = t_interval.y;
    rayhit.ray.mask = 0xFFFFFFFF;
    rayhit.ray.flags = 0;
    rayhit.hit.geomID = RTC_INVALID_GEOMETRY_ID;
    rayhit.hit.primID = RTC_INVALID_GEOMETRY_ID;

    rtcIntersect1(embree_scene, &rayhit);

    if (rayhit.hit.geomID == RTC_INVALID_GEOMETRY_ID) 
        return false;

    FillHit(r, rayhit.ray.tfar, rayhit.hit.primID, rayhit.hit.u, rayhit.hit.v,
            Vector3f(rayhit.hit.Ng_x, rayhit.hit.Ng_y, rayhit.hit.Ng_z), rec);
    return true;
}

void Mesh::FillHit(const Ray& r, float t, unsigned int triangle, float u, float v,
                   Vector3f geometric_normal, Hit_Payload& rec) const
{
    rec.t = t;
    rec.p = r.at(rec.t);
    const float geometric_length = glm::length(geometric_normal);
    Vector3f interpolated_normal = InterpolateNormal(triangle, u, v);
    if (geometric_length > Epsilon) {
        geometric_normal /= geometric_length;
    } else {
        geometric_normal = interpolated_normal;
    }
    rec.set_face_normals(r, geometric_normal, interpolated_normal);
    Vector3f tangent;
    Vector3f bitangent;
    ComputeTangentFrame(triangle, tangent, bitangent);
    SetHitTangentFrame(rec, geometric_normal, tangent, bitangent);

    if (!texcoords.empty()) {
        rec.uv = InterpolateTexCoord(triangle, u, v);
    } else {
        rec.uv = Vector2f(u, v);
    }

    rec.mat = materials[triangle_material_slots[triangle]].get();
    rec.hit_object = this;
    rec.interior_medium_id = interior_id;
    rec.exterior_medium_id = exterior_id;
}

bool Mesh::Contains(const Vector3f& point) const
{
    const Vector3f bounds_min = bbox.min();
    const Vector3f bounds_max = bbox.max();
    if (point.x < bounds_min.x || point.x > bounds_max.x ||
        point.y < bounds_min.y || point.y > bounds_max.y ||
        point.z < bounds_min.z || point.z > bounds_max.z) {
        return false;
    }

    const Vector3f direction = glm::normalize(Vector3f(1.0f, 0.371f, 0.529f));
    Vector3f origin = point;
    int intersection_count = 0;

    constexpr int MaxIntersections = 4096;
    for (; intersection_count < MaxIntersections; intersection_count++) {
        RTCRayHit rayhit{};
        rayhit.ray.org_x = origin.x;
        rayhit.ray.org_y = origin.y;
        rayhit.ray.org_z = origin.z;
        rayhit.ray.dir_x = direction.x;
        rayhit.ray.dir_y = direction.y;
        rayhit.ray.dir_z = direction.z;
        rayhit.ray.tnear = Epsilon;
        rayhit.ray.tfar = Infinity;
        rayhit.ray.time = 0.0f;
        rayhit.ray.mask = 0xFFFFFFFF;
        rayhit.ray.id = 0;
        rayhit.ray.flags = 0;
        rayhit.hit.geomID = RTC_INVALID_GEOMETRY_ID;
        rayhit.hit.primID = RTC_INVALID_GEOMETRY_ID;

        rtcIntersect1(embree_scene, &rayhit);
        if (rayhit.hit.geomID == RTC_INVALID_GEOMETRY_ID) {
            break;
        }

        const float advance = rayhit.ray.tfar + 8.0f * Epsilon;
        if (!std::isfinite(advance) || advance <= Epsilon) {
            return false;
        }
        origin += direction * advance;
    }

    if (intersection_count == MaxIntersections) {
        return false;
    }
    return (intersection_count % 2) == 1;
}

LiquidContainer::LiquidContainer(std::shared_ptr<Mesh> boundary,
                                 float fill_ratio,
                                 std::shared_ptr<Material> liquid_surface_material,
                                 int liquid_medium_id,
                                 int surrounding_medium_id)
    : boundary(std::move(boundary)),
      liquid_surface_material(std::move(liquid_surface_material)),
      fill_ratio(glm::clamp(fill_ratio, 0.0f, 1.0f)),
      liquid_medium_id(liquid_medium_id),
      surrounding_medium_id(surrounding_medium_id)
{
    if (!this->boundary) {
        throw std::invalid_argument("LiquidContainer requires a mesh boundary");
    }

    const AABB bounds = this->boundary->getBoundingBox();
    fill_height = glm::mix(bounds.min().y, bounds.max().y, this->fill_ratio);
}

bool LiquidContainer::isHit(const Ray& r, Vector2f t_interval, Hit_Payload& rec) const
{
    Hit_Payload boundary_hit;
    bool hit_anything = boundary->isHit(r, t_interval, boundary_hit);
    float closest_t = hit_anything ? boundary_hit.t : t_interval.y;

    if (hit_anything) {
        boundary_hit.interior_medium_id = boundary_hit.p.y <= fill_height
            ? liquid_medium_id
            : surrounding_medium_id;
        boundary_hit.exterior_medium_id = surrounding_medium_id;
        rec = boundary_hit;
    }

    const float direction_y = r.direction().y;
    const bool has_liquid_surface = fill_ratio > 0.0f && fill_ratio < 1.0f;
    if (has_liquid_surface && std::abs(direction_y) > Epsilon) {
        const float surface_t = (fill_height - r.origin().y) / direction_y;
        if (surface_t >= t_interval.x && surface_t <= closest_t) {
            const Vector3f surface_point = r.at(surface_t);
            if (boundary->Contains(surface_point)) {
                rec.t = surface_t;
                rec.p = surface_point;
                rec.set_face_normal(r, Vector3f(0.0f, 1.0f, 0.0f));
                rec.tangent = Vector3f(1.0f, 0.0f, 0.0f);
                rec.bitangent = Vector3f(0.0f, 0.0f, 1.0f);
                rec.uv = Vector2f(surface_point.x, surface_point.z);
                rec.mat = liquid_surface_material.get();
                rec.hit_object = this;
                rec.interior_medium_id = liquid_medium_id;
                rec.exterior_medium_id = surrounding_medium_id;
                hit_anything = true;
            }
        }
    }

    return hit_anything;
}

bool Sphere::HasNonOpaqueSurfaces() const { return !mat || mat->HasCutout(); }
bool Quad::HasNonOpaqueSurfaces() const { return !mat || mat->HasCutout(); }
bool Box::HasNonOpaqueSurfaces() const { return !mat || mat->HasCutout(); }

bool Mesh::HasNonOpaqueSurfaces() const
{
    // Only slots referenced by triangles matter; unused slots may be unbound.
    std::vector<bool> used(materials.size(), false);
    for (size_t slot : triangle_material_slots) used[slot] = true;
    for (size_t i = 0; i < materials.size(); ++i)
        if (used[i] && (!materials[i] || materials[i]->HasCutout())) return true;
    return false;
}
