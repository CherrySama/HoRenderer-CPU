#include "MeshData.hpp"
#define TINYOBJLOADER_IMPLEMENTATION
#include "tiny_obj_loader.h"

namespace {
// Keep the source directory per material: an OBJ may refer to MTLs in subfolders.
class ObjMaterialReader : public tinyobj::MaterialReader {
public:
    explicit ObjMaterialReader(std::filesystem::path directory) : directory(std::move(directory)) {}

    bool operator()(const std::string& name, std::vector<tinyobj::material_t>* materials,
                    std::map<std::string, int>* names, std::string* warn, std::string* err) override {
        const auto path = (directory / name).lexically_normal();
        std::ifstream input(path);
        if (!input) throw std::runtime_error("Cannot open MTL: " + path.string());
        const size_t first = materials->size();
        tinyobj::LoadMtl(names, materials, &input, warn, err);
        for (size_t i = first; i < materials->size(); ++i)
            material_directories.push_back(path.parent_path());
        return true;
    }

    std::vector<std::filesystem::path> material_directories;
private:
    std::filesystem::path directory;
};
}

MeshData LoadOBJ(const std::string& filepath)
{
    const auto path = std::filesystem::absolute(filepath).lexically_normal();
    std::ifstream input(path);
    if (!input) throw std::runtime_error("Cannot open OBJ: " + path.string());

    tinyobj::attrib_t attrib;
    std::vector<tinyobj::shape_t> shapes;
    std::vector<tinyobj::material_t> source_materials;
    ObjMaterialReader reader(path.parent_path());
    std::string warn, err;
    const bool loaded = tinyobj::LoadObj(&attrib, &shapes, &source_materials, &warn, &err,
                                         &input, &reader, true);
    if (!loaded || !err.empty())
        throw std::runtime_error("Invalid OBJ " + path.string() + ": " + err);
    // tinyobj uses -1 both for absent usemtl and unresolved usemtl. Do not silently
    // merge a misspelled declaration into the legitimate default slot.
    if (warn.find("not found in .mtl") != std::string::npos)
        throw std::runtime_error("Unresolved OBJ material in " + path.string() + ": " + warn);
    if (!warn.empty()) std::cerr << "OBJ warning: " << warn;

    MeshData data;
    std::map<std::string, size_t> slot_names;
    for (size_t i = 0; i < source_materials.size(); ++i) {
        const auto& source = source_materials[i];
        if (source.name.empty() || !slot_names.emplace(source.name, i).second)
            throw std::runtime_error("Empty or duplicate material name in " + path.string() + ": " + source.name);
        MeshMaterialSlot slot;
        slot.name = source.name;
        slot.diffuse_color = Vector3f(source.diffuse[0], source.diffuse[1], source.diffuse[2]);
        if (!source.diffuse_texname.empty())
            slot.diffuse_texture_path = (reader.material_directories.at(i) / source.diffuse_texname).lexically_normal().string();
        data.slots.push_back(std::move(slot));
    }

    std::map<std::tuple<int, int, int>, int> vertex_map;
    bool has_texcoords = false;
    const size_t default_slot = source_materials.size();
    for (const auto& shape : shapes) {
        size_t offset = 0;
        for (size_t face = 0; face < shape.mesh.num_face_vertices.size(); ++face) {
            if (shape.mesh.num_face_vertices[face] != 3 || offset + 3 > shape.mesh.indices.size())
                throw std::runtime_error("OBJ triangulation failed: " + path.string());
            Vector3i triangle;
            for (int v = 0; v < 3; ++v) {
                const auto idx = shape.mesh.indices[offset + v];
                if (idx.vertex_index < 0 || static_cast<size_t>(idx.vertex_index) >= attrib.vertices.size() / 3 ||
                    idx.normal_index < -1 || (idx.normal_index >= 0 && static_cast<size_t>(idx.normal_index) >= attrib.normals.size() / 3) ||
                    idx.texcoord_index < -1 || (idx.texcoord_index >= 0 && static_cast<size_t>(idx.texcoord_index) >= attrib.texcoords.size() / 2))
                    throw std::runtime_error("OBJ vertex/normal/UV index out of range: " + path.string());
                const auto key = std::make_tuple(idx.vertex_index, idx.normal_index, idx.texcoord_index);
                auto [it, inserted] = vertex_map.emplace(key, static_cast<int>(data.vertices.size()));
                triangle[v] = it->second;
                if (!inserted) continue;
                data.vertices.emplace_back(attrib.vertices[3 * idx.vertex_index],
                                           attrib.vertices[3 * idx.vertex_index + 1],
                                           attrib.vertices[3 * idx.vertex_index + 2]);
                if (idx.normal_index >= 0)
                    data.normals.emplace_back(attrib.normals[3 * idx.normal_index],
                                              attrib.normals[3 * idx.normal_index + 1],
                                              attrib.normals[3 * idx.normal_index + 2]);
                else data.normals.emplace_back(0.0f);
                if (idx.texcoord_index >= 0) {
                    has_texcoords = true;
                    data.texcoords.emplace_back(attrib.texcoords[2 * idx.texcoord_index],
                                                attrib.texcoords[2 * idx.texcoord_index + 1]);
                } else data.texcoords.emplace_back(0.0f);
            }
            const int material = shape.mesh.material_ids.at(face);
            if (material < -1 || material >= static_cast<int>(source_materials.size()))
                throw std::runtime_error("OBJ material index out of range: " + path.string());
            if (material == -1 && data.slots.size() == default_slot)
                data.slots.push_back(MeshMaterialSlot{});
            data.indices.push_back(triangle);
            data.material_slots.push_back(material == -1 ? default_slot : static_cast<size_t>(material));
            offset += 3;
        }
    }
    if (!has_texcoords) data.texcoords.clear();
    if (data.vertices.empty() || data.indices.empty())
        throw std::runtime_error("OBJ has no triangles: " + path.string());
    std::cout << "Loaded OBJ: " << data.vertices.size() << " mesh vertices, "
              << data.indices.size() << " triangles, " << data.slots.size() << " material slots" << std::endl;
    return data;
}
