#pragma once

#include "Util.hpp"

// File metadata, not a scattering model. An empty name denotes unassigned faces.
struct MeshMaterialSlot {
    std::string name;
    Vector3f diffuse_color = Vector3f(1.0f);
    std::string diffuse_texture_path;
};

struct MeshData {
    std::vector<Vector3f> vertices;
    std::vector<Vector3f> normals;
    std::vector<Vector2f> texcoords;
    std::vector<Vector3i> indices;
    // One entry per triangle, in exactly the same order as indices.
    std::vector<size_t> material_slots;
    std::vector<MeshMaterialSlot> slots;
};

// Paths are resolved relative to the OBJ and the declaring MTL respectively.
// Throws on invalid geometry or unresolved/ambiguous material declarations.
MeshData LoadOBJ(const std::string& filepath);
