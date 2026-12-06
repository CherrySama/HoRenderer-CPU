/*
    Created by Yinghao He on 2025-05-24
*/
#include "RendererScene.hpp"
#include "Shape.hpp"
#include "Material.hpp"
#include "OpenPBR.hpp"
#include "Filter.hpp"
#include "Transform.hpp"
#include "Light.hpp"
#include "Medium.hpp"
#include "VdbDensityField.hpp"
#include "../Common/FileManager.hpp"

namespace {

std::shared_ptr<OpenPBR> DiffuseSurface(const Vector3f& color)
{
    OpenPBRParameters p;
    p.base_color = color;
    p.specular_weight = 0.0f;
    return std::make_shared<OpenPBR>(p);
}

std::shared_ptr<OpenPBR> EmissiveSurface(const Vector3f& radiance)
{
    OpenPBRParameters p;
    p.base_weight = 0.0f;
    p.specular_weight = 0.0f;
    p.emission_color = radiance;
    p.emission_luminance = 1.0f;
    return std::make_shared<OpenPBR>(p);
}

} // namespace

namespace RendererScene
{    
    RenderSetup McLaren()
    {
        CameraParams camParams = { 16.0f / 9.0f,
                                   900,
                                   36.0f,
                                   Vector3f(4.8f, 2.7f, -6.2f),
                                   Vector3f(0.0f, 0.0f, -0.4f),
                                   Vector3f(0.0f, 1.0f, 0.0f),
                                   0.0f,
                                   1.0f,
                                   -1};
        std::unique_ptr<Camera> camera = std::make_unique<Camera>();
        camera->Create(camParams);

        std::unique_ptr<Integrator> integrator = std::make_unique<Integrator>(camera->image_width, camera->image_height, Integrator::AllThreads, 12);
        std::unique_ptr<Sampler> sampler = std::make_unique<Sampler>(FilterType::GAUSSIAN);
        std::unique_ptr<Scene> scene = std::make_unique<Scene>();

        // material
        OpenPBRParameters ground;
        ground.base_color.value = Vector3f(0.18f);
        ground.specular_roughness = 0.65f;
        auto groundMaterial = std::make_shared<OpenPBR>(ground);
        auto emitMaterial = EmissiveSurface(Vector3f(6.0f));

        // model and material bindings
        const auto& fm = FileManager::Instance();
        auto data = LoadOBJ(fm.getModelPath("mclaren/f1_2021_mclaren_mcl35m.obj"));
        // This converted asset has Y-up positions but Z-up vertex normals.
        // Apply the missing -90 degree X rotation to its normals only; this is
        // an asset correction, not an OBJ convention or a loader heuristic.
        for (auto& normal : data.normals)
            normal = Vector3f(normal.x, normal.z, -normal.y);
        MeshMaterialBindings bindings;
        std::vector<bool> used(data.slots.size(), false);
        for (size_t slot : data.material_slots) used[slot] = true;
        for (size_t i = 0; i < data.slots.size(); ++i) {
            if (!used[i]) continue;
            const auto& slot = data.slots[i];
            std::shared_ptr<Texture> color = std::make_shared<SolidTexture>(slot.diffuse_color);
            if (!slot.diffuse_texture_path.empty()) {
                auto image = std::make_shared<ImageTexture>(slot.diffuse_texture_path);
                if (!image->IsLoaded())
                    throw std::runtime_error("McLaren texture failed to load: " + slot.diffuse_texture_path);
                color = std::make_shared<ScaledTexture>(image, slot.diffuse_color);
            }
            // Authored choices for this example, NOT a conversion of Ns/Ks/d.
            // Slots are texture atlases, not a complete segmentation into physical
            // substances. Keep their decals/color maps; do not infer metalness
            // from pixel brightness or pretend the atlas is a roughness map.
            OpenPBRParameters surface;
            surface.base_color = {Vector3f(1.0f), color};
            if (slot.name == "mat6" || slot.name == "mat7") {
                surface.specular_roughness = 0.6f;
                surface.base_diffuse_roughness = 0.55f;
            } else if (slot.name == "mat5") {
                // Steering-wheel atlas mixes grips, buttons and display details.
                surface.specular_roughness = 0.4f;
                surface.base_diffuse_roughness = 0.35f;
            } else if (slot.name == "mat4") {
                // Black wheel rims: an opaque finish, not bare black metal.
                surface.specular_roughness = 0.3f;
                surface.coat_weight = 1.0f;
                surface.coat_roughness = 0.2f;
                surface.coat_ior = 1.5f;
            } else {
                surface.specular_roughness = 0.25f;
                surface.coat_weight = 1.0f;
                surface.coat_roughness = 0.12f;
                surface.coat_ior = 1.5f;
            }
            bindings.overrides[slot.name] = std::make_shared<OpenPBR>(surface);
        }
        scene->Add(std::make_shared<Mesh>(std::move(data), bindings));

        // ground
        scene->Add(std::make_shared<Quad>(Vector3f(-100.0f, -0.565f, -100.0f),
                                          Vector3f(0.0f, 0.0f, 200.0f),
                                          Vector3f(200.0f, 0.0f, 0.0f),
                                          Transform(),
                                          groundMaterial));

        // direct light
        auto key = std::make_shared<Quad>(Vector3f(-3.0f, 6.0f, -4.0f),
                                          Vector3f(6.0f, 0.0f, 0.0f),
                                          Vector3f(0.0f, 0.0f, 8.0f),
                                          Transform(),
                                          emitMaterial);
        scene->AddLights(std::make_shared<QuadAreaLight>(key));
        // Side reflections reveal the clearcoat and dark components that a
        // single overhead softbox leaves facing a black environment.
        scene->AddEnvLight(std::make_shared<InfiniteAreaLight>(
            std::make_shared<HDRTexture>(fm.getEnvBGPath("studio.hdr")), 0.7f));

        scene->BuildBVH();
        scene->BuildLightTable();
        return {std::move(camera), std::move(integrator), std::move(sampler), std::move(scene)};
    }

    RenderSetup CornellBox()
    {
        CameraParams camParams = { 1.0f,
                                   600,
                                   40.0f,
                                   Vector3f(278.0f, 278.0f, -800.0f),
                                   Vector3f(278.0f, 278.0f, 0.0f),
                                   Vector3f(0.0f, 1.0f, 0.0f),
                                   0.0f,
                                   1.0f,
                                   -1};
        std::unique_ptr<Camera> camera = std::make_unique<Camera>();
        camera->Create(camParams);

        std::unique_ptr<Integrator> integrator = std::make_unique<Integrator>(camera->image_width, camera->image_height, Integrator::AllThreads, 25);
        std::unique_ptr<Sampler> sampler = std::make_unique<Sampler>(FilterType::GAUSSIAN);
        std::unique_ptr<Scene> scene = std::make_unique<Scene>();

        auto emitMaterial = EmissiveSurface(Vector3f(50.0f, 50.0f, 50.0f));
        auto redMaterial = DiffuseSurface(Vector3f(0.65f, 0.05f, 0.05f));
        auto whiteMaterial = DiffuseSurface(Vector3f(0.73f, 0.73f, 0.73f));
        auto greenMaterial = DiffuseSurface(Vector3f(0.12f, 0.45f, 0.15f));
        OpenPBRParameters glass;
        glass.transmission_weight = 1.0f;
        glass.specular_roughness = 0.03f;
        glass.specular_ior = 1.5f;
        // Color comes from the explicitly bound liquid medium, not an extra
        // surface tint applied each time the dragon boundary is crossed.
        auto clearFrostedGlassMaterial = std::make_shared<OpenPBR>(glass);

        scene->Add(std::make_shared<Quad>(Vector3f(555.0f, 0.0f, 0.0f),
                                          Vector3f(0.0f, 555.0f, 0.0f),
                                          Vector3f(0.0f, 0.0f, 555.0f),
                                          Transform(),
                                          greenMaterial));

        scene->Add(std::make_shared<Quad>(Vector3f(0.0f, 0.0f, 0.0f),
                                          Vector3f(0.0f, 555.0f, 0.0f),
                                          Vector3f(0.0f, 0.0f, 555.0f),
                                          Transform(),
                                          redMaterial));

        auto ceiling_quad = std::make_shared<Quad>(Vector3f(213.0f, 549.5f, 227.0f),
                                                   Vector3f(130.0f, 0.0f, 0.0f),
                                                   Vector3f(0.0f, 0.0f, 105.0f),
                                                   Transform(),
                                                   emitMaterial);
        auto ceiling_light = std::make_shared<QuadAreaLight>(ceiling_quad);
        scene->AddLights(ceiling_light);

        scene->Add(std::make_shared<Quad>(Vector3f(0.0f, 0.0f, 0.0f),
                                          Vector3f(555.0f, 0.0f, 0.0f),
                                          Vector3f(0.0f, 0.0f, 555.0f),
                                          Transform(),
                                          whiteMaterial));

        scene->Add(std::make_shared<Quad>(Vector3f(555.0f, 555.0f, 555.0f),
                                          Vector3f(-555.0f, 0.0f, 0.0f),
                                          Vector3f(0.0f, 0.0f, -555.0f),
                                          Transform(),
                                          whiteMaterial));

        scene->Add(std::make_shared<Quad>(Vector3f(0.0f, 0.0f, 555.0f),
                                          Vector3f(0.0f, 555.0f, 0.0f),
                                          Vector3f(555.0f, 0.0f, 0.0f),
                                          Transform(),
                                          whiteMaterial));

        // Transform box1_transform = Transform::Translate(Vector3f(212.5f, 82.5f, 147.5f)) * Transform::Rotate(Vector3f(0.0f, 15.0f, 0.0f));
        // auto box1 = std::make_shared<Box>(Vector3f(0.0f, 0.0f, 0.0f),
        //                                   Vector3f(165.0f, 165.0f, 165.0f),
        //                                   box1_transform,
        //                                   whiteMaterial);
        // scene->Add(box1);

        // Transform box2_transform = Transform::Translate(Vector3f(347.5f, 165.0f, 377.5f)) * Transform::Rotate(Vector3f(0.0f, -18.0f, 0.0f));
        // auto box2 = std::make_shared<Box>(Vector3f(0.0f, 0.0f, 0.0f),
        //                                   Vector3f(165.0f, 330.0f, 165.0f),
        //                                   box2_transform,
        //                                   whiteMaterial);
        // scene->Add(box2);
        const auto& fm = FileManager::Instance();
        Transform dragon_transform = Transform::Translate(Vector3f(200.0f, 80.0f, 200.0f)) * Transform::Rotate(Vector3f(0.0f, 25.0f, 0.0f)) * Transform::Scale(300.0f);
        auto dragon_mesh = std::make_shared<Mesh>(fm.getModelPath("dragon.obj"),
                                                  dragon_transform,
                                                  clearFrostedGlassMaterial,
                                                  0,
                                                  -1);
        scene->Add(dragon_mesh);

        auto blueLiquidMedium = std::make_shared<HomogeneousMedium>(Vector3f(0.0f, 0.0f, 0.0f),
                                                                    Vector3f(0.024f, 0.008f, 0.0006f),
                                                                    std::make_shared<IsotropicPhase>(),
                                                                    1.5f);
        scene->AddMedium(blueLiquidMedium);

        scene->BuildBVH();
        scene->BuildLightTable(); 
        return {std::move(camera), std::move(integrator), std::move(sampler), std::move(scene)};
    }

    RenderSetup HeterogeneousBunny()
    {
        CameraParams camParams = { 1.0f,
                                   600,
                                   27.0f,
                                   Vector3f(278.0f, 205.0f, -500.0f),
                                   Vector3f(278.0f, 205.0f, 275.0f),
                                   Vector3f(0.0f, 1.0f, 0.0f),
                                   0.0f,
                                   1.0f,
                                   -1};
        std::unique_ptr<Camera> camera = std::make_unique<Camera>();
        camera->Create(camParams);

        std::unique_ptr<Integrator> integrator = std::make_unique<Integrator>(camera->image_width, camera->image_height, Integrator::AllThreads, 256);
        std::unique_ptr<Sampler> sampler = std::make_unique<Sampler>(FilterType::GAUSSIAN, SamplingSequence::Independent);
        std::unique_ptr<Scene> scene = std::make_unique<Scene>();

        // A distant luminous backdrop gives a flat blue-purple background.
        // It is still physical geometry: indirect paths may receive its light.
        auto smokeBackdrop = EmissiveSurface(Vector3f(0.052f, 0.031f, 0.31f));
        auto emitMaterial = EmissiveSurface(Vector3f(8.0f, 7.6f, 7.2f));

        scene->Add(std::make_shared<Quad>(Vector3f(-1500.0f, -1500.0f, 1800.0f),
                                          Vector3f(0.0f, 3500.0f, 0.0f),
                                          Vector3f(3500.0f, 0.0f, 0.0f),
                                          Transform(),
                                          smokeBackdrop));
        auto key_quad = std::make_shared<Quad>(Vector3f(350.0f, 460.0f, -100.0f),
                                                Vector3f(180.0f, 0.0f, 0.0f),
                                                Vector3f(0.0f, 100.0f, 160.0f),
                                                Transform(),
                                                emitMaterial);
        scene->AddLights(std::make_shared<QuadAreaLight>(key_quad));
        auto fill_quad = std::make_shared<Quad>(Vector3f(-100, 0, -100),
                                                Vector3f(250, 0, 0), Vector3f(0, 300, 0), Transform(),
                                                EmissiveSurface(Vector3f(0.9f, 0.95f, 1.05f)));
        scene->AddLights(std::make_shared<QuadAreaLight>(fill_quad));

        const auto& fm = FileManager::Instance();
        const auto vdb_path = fm.getModelPath("bunny_smoke/bunny_smoke.vdb");
        AABB local_bounds;
        {
            const VdbDensityField local_density(vdb_path);
            local_bounds = local_density.Bounds();
        }
        const Vector3f local_center = 0.5f * (local_bounds.min() + local_bounds.max());
        // Cache is Z-up. Keep a right-handed rotation into this Y-up scene;
        // camera looks along +Z, so its screen-right direction is world -X.
        const Transform bunny_transform = Transform::Translate(Vector3f(278.0f, 205.0f, 275.0f)) *
                                          Transform::Rotate(Vector3f(0.0f, -10.0f, 0.0f)) *
                                          Transform::Rotate(Vector3f(0.0f, 180.0f, 0.0f)) *
                                          Transform::Rotate(Vector3f(-90.0f, 0.0f, 0.0f)) *
                                          Transform::Scale(1700.0f) * Transform::Translate(-local_center);
        const auto bunny_density = std::make_shared<VdbDensityField>(vdb_path, bunny_transform);
        std::cout << "VDB: " << vdb_path << ", max density=" << bunny_density->MaxDensity()
                  << ", extinction=0.3, albedo=0.995, bounces=256, yaw=-10" << std::endl;

        const AABB smoke_bounds = bunny_density->Bounds();
        const Vector3f smoke_center = 0.5f * (smoke_bounds.min() + smoke_bounds.max());
        const Vector3f smoke_dimensions = smoke_bounds.max() - smoke_bounds.min();
        scene->Add(std::make_shared<Box>(smoke_center,
                                         smoke_dimensions,
                                         Transform(),
                                         nullptr,
                                         0,
                                         -1));

        auto smoke_medium = std::make_shared<HeterogeneousMedium>(bunny_density,
                                                                  Vector3f(0.3f * 0.995f),
                                                                  Vector3f(0.3f * (1.0f - 0.995f)),
                                                                  std::make_shared<HenyeyGreensteinPhase>(0.18f));
        scene->AddMedium(smoke_medium);

        scene->BuildBVH();
        scene->BuildLightTable();
        return {std::move(camera), std::move(integrator), std::move(sampler), std::move(scene)};
    }

    RenderSetup SpaichingenHill()
    {
        CameraParams camParams = { 16.0f / 9.0f,
                                   900,
                                   35.0f,
                                   Vector3f(278.0f, 278.0f, -800.0f),
                                   Vector3f(278.0f, 278.0f, 0.0f),
                                   Vector3f(0.0f, 1.0f, 0.0f),
                                   0.0f,
                                   1.0f,
                                   -1};
        std::unique_ptr<Camera> camera = std::make_unique<Camera>();
        camera->Create(camParams);

        std::unique_ptr<Integrator> integrator = std::make_unique<Integrator>(camera->image_width, camera->image_height, Integrator::AllThreads, 25);
        std::unique_ptr<Sampler> sampler = std::make_unique<Sampler>(FilterType::GAUSSIAN);
        std::unique_ptr<Scene> scene = std::make_unique<Scene>();

        // material
        auto whiteMaterial = DiffuseSurface(Vector3f(0.73f, 0.73f, 0.73f));

        OpenPBRParameters glass;
        glass.transmission_weight = 1.0f;
        glass.specular_roughness = 0.05f;
        glass.specular_ior = 1.3f;
        glass.transmission_color = Vector3f(0.95f, 0.95f, 0.98f);
        // This color specifies normal attenuation over 100 scene units. Previously it
        // was multiplied per interface, independent of the dragon's thickness.
        glass.transmission_depth = 100.0f;
        auto frostedGlassMaterial = std::make_shared<OpenPBR>(glass);

        // Env Light
        const auto& fm = FileManager::Instance();
        auto hdr_texture = std::make_shared<HDRTexture>(fm.getEnvBGPath("industrial.hdr").c_str());
        auto env_light = std::make_shared<InfiniteAreaLight>(hdr_texture, 1.0f);
        scene->AddEnvLight(env_light);

        // ground & wall
        scene->Add(std::make_shared<Quad>(Vector3f(555.0f, 0.0f, 0.0f),
                                          Vector3f(0.0f, 555.0f, 0.0f),
                                          Vector3f(0.0f, 0.0f, 555.0f),
                                          Transform(),
                                          whiteMaterial));
        scene->Add(std::make_shared<Quad>(Vector3f(0.0f, 0.0f, 0.0f),
                                          Vector3f(555.0f, 0.0f, 0.0f),
                                          Vector3f(0.0f, 0.0f, 555.0f),
                                          Transform(),
                                          whiteMaterial));
        scene->Add(std::make_shared<Quad>(Vector3f(0.0f, 0.0f, 555.0f),
                                          Vector3f(0.0f, 555.0f, 0.0f),
                                          Vector3f(555.0f, 0.0f, 0.0f),
                                          Transform(),
                                          whiteMaterial));

        // model
        Transform dragon_transform = Transform::Translate(Vector3f(250.0f, 90.0f, 200.0f)) * Transform::Rotate(Vector3f(0.0f, -20.0f, 0.0f)) * Transform::Scale(300.0f);
        auto dragon_mesh = std::make_shared<Mesh>(fm.getModelPath("dragon.obj"),
                                                  dragon_transform,
                                                  frostedGlassMaterial);
        scene->Add(dragon_mesh);

        scene->BuildBVH();
        scene->BuildLightTable();

        return {std::move(camera), std::move(integrator), std::move(sampler), std::move(scene)};
    }

    namespace {

    void AppendQuadFace(MeshData& data,
                        const Vector3f& p0,
                        const Vector3f& p1,
                        const Vector3f& p2,
                        const Vector3f& p3)
    {
        const Vector3f n = glm::normalize(glm::cross(p1 - p0, p2 - p0));
        const int base = static_cast<int>(data.vertices.size());
        data.vertices.push_back(p0);
        data.vertices.push_back(p1);
        data.vertices.push_back(p2);
        data.vertices.push_back(p3);
        for (int k = 0; k < 4; ++k)
            data.normals.push_back(n);
        data.indices.push_back(Vector3i(base + 0, base + 1, base + 2));
        data.indices.push_back(Vector3i(base + 0, base + 2, base + 3));
        data.material_slots.push_back(0);
        data.material_slots.push_back(0);
    }

    void AppendTriFace(MeshData& data,
                       const Vector3f& p0,
                       const Vector3f& p1,
                       const Vector3f& p2)
    {
        const Vector3f n = glm::normalize(glm::cross(p1 - p0, p2 - p0));
        const int base = static_cast<int>(data.vertices.size());
        data.vertices.push_back(p0);
        data.vertices.push_back(p1);
        data.vertices.push_back(p2);
        for (int k = 0; k < 3; ++k)
            data.normals.push_back(n);
        data.indices.push_back(Vector3i(base + 0, base + 1, base + 2));
        data.material_slots.push_back(0);
    }

    // Closed flat-shaded triangular prism: apex on -X, vertical base on +X, extruded along Z.
    MeshData BuildTriangularPrismMesh(float apex_x, float base_x, float half_height, float half_depth)
    {
        MeshData data;
        data.slots.push_back({"prism", Vector3f(1.0f), ""});

        const Vector3f f_apex(apex_x, 0.0f, -half_depth);
        const Vector3f f_top(base_x, +half_height, -half_depth);
        const Vector3f f_bot(base_x, -half_height, -half_depth);

        const Vector3f b_apex(apex_x, 0.0f, +half_depth);
        const Vector3f b_top(base_x, +half_height, +half_depth);
        const Vector3f b_bot(base_x, -half_height, +half_depth);

        // Front cap (-Z outward normal): CCW seen from -Z is (f_apex -> f_top -> f_bot)?
        // Check: (f_top - f_apex) = (+dx, +h, 0), (f_bot - f_apex) = (+dx, -h, 0), cross = (0, 0, -2*dx*h) -> -Z!
        AppendTriFace(data, f_apex, f_top, f_bot);
        // Back cap (+Z outward normal): cross((b_bot - b_apex), (b_top - b_apex)) = (0, 0, +2*dx*h) -> +Z!
        AppendTriFace(data, b_apex, b_bot, b_top);

        // Upper-left slanted face (normal points -X, +Y):
        // p1 - p0 = f_top - f_apex = (+dx, +h, 0), p2 - p0 = b_top - f_apex -> cross((+dx,+h,0), (0,0,+2d)) = (+2dh, -2ddx, 0) (inward!), so reverse!
        AppendQuadFace(data, f_apex, b_apex, b_top, f_top);
        // Lower-left slanted face (normal points -X, -Y):
        AppendQuadFace(data, f_bot, b_bot, b_apex, f_apex);
        // Right base face (+X outward normal):
        AppendQuadFace(data, f_top, b_top, b_bot, f_bot);

        return data;
    }

    float EvalWaterHeight(float x, float z, Vector3f* out_normal = nullptr)
    {
        // Isotropic 28-direction Golden-Angle capillary/gravity wave spectrum + gentle base swell:
        // eliminates straight-line grid artifacts and forms organic curved Voronoi cellular caustics!
        float h = 426.0f;
        float dh_dx = 0.0f;
        float dh_dz = 0.0f;

        // Gentle large tank swell for natural wavy meniscus along the Cornell walls:
        {
            const float a1 = 0.015f * x + 0.011f * z + 0.6f;
            h += 5.5f * std::sin(a1);
            dh_dx += 5.5f * 0.015f * std::cos(a1);
            dh_dz += 5.5f * 0.011f * std::cos(a1);

            const float a2 = -0.019f * x + 0.016f * z + 2.2f;
            h += 3.5f * std::sin(a2);
            dh_dx += -3.5f * 0.019f * std::cos(a2);
            dh_dz += 3.5f * 0.016f * std::cos(a2);
        }

        // 24 Golden-Angle isotropic capillary-gravity ripples focusing Voronoi cells at depth 200..450:
        constexpr int NumRipples = 24;
        for (int i = 0; i < NumRipples; ++i) {
            const float fi = static_cast<float>(i);
            const float angle = fi * 2.39996323f + 0.35f; // golden angle = 137.508 deg
            const float k = 0.052f + 0.0068f * fi;        // wavelengths ~ 30..120 units
            const float amp = 0.52f / (1.0f + 0.14f * fi);
            const float kx = k * std::cos(angle);
            const float kz = k * std::sin(angle);
            const float phase = fi * 1.71828f + 0.9f;
            const float arg = kx * x + kz * z + phase;
            h += amp * std::sin(arg);
            const float d = amp * std::cos(arg);
            dh_dx += d * kx;
            dh_dz += d * kz;
        }

        if (out_normal)
            *out_normal = glm::normalize(Vector3f(-dh_dx, 1.0f, -dh_dz));
        return h;
    }

    MeshData BuildWaterVolumeMesh(float x0, float x1, float z0, float z1, float y_bottom, int res)
    {
        MeshData data;
        data.slots.push_back({"water", Vector3f(1.0f), ""});

        // 1. Smooth-shaded displaced top water surface (+Y outward normal).
        const int stride = res + 1;
        for (int iz = 0; iz <= res; ++iz) {
            const float z = glm::mix(z0, z1, float(iz) / float(res));
            for (int ix = 0; ix <= res; ++ix) {
                const float x = glm::mix(x0, x1, float(ix) / float(res));
                Vector3f n;
                const float y = EvalWaterHeight(x, z, &n);
                data.vertices.push_back(Vector3f(x, y, z));
                data.normals.push_back(n);
            }
        }
        for (int iz = 0; iz < res; ++iz) {
            for (int ix = 0; ix < res; ++ix) {
                const int v00 = iz * stride + ix;
                const int v10 = v00 + 1;
                const int v01 = (iz + 1) * stride + ix;
                const int v11 = v01 + 1;
                // Check normal: v01 - v00 = (0, 0, +dz), v10 - v00 = (+dx, 0, 0), cross(+dz, +dx) = +Y!
                data.indices.push_back(Vector3i(v00, v01, v11));
                data.indices.push_back(Vector3i(v00, v11, v10));
                data.material_slots.push_back(0);
                data.material_slots.push_back(0);
            }
        }

        auto top_pos = [&](int ix, int iz) {
            return data.vertices[size_t(iz * stride + ix)];
        };

        // 2. Flat vertical front wall at z = z0 (-Z outward normal):
        // For outward -Z: p1 - p0 = (+dx, 0, 0), p2 - p0 = (+dx, +dy, 0), cross((+dx,0,0), (0,+dy,0)) = (0,0,+dx*dy) (+Z!), so reverse!
        for (int ix = 0; ix < res; ++ix) {
            const Vector3f t0 = top_pos(ix, 0);
            const Vector3f t1 = top_pos(ix + 1, 0);
            const Vector3f b0(t0.x, y_bottom, z0);
            const Vector3f b1(t1.x, y_bottom, z0);
            AppendQuadFace(data, b1, b0, t0, t1);
        }
        // 3. Back wall at z = z1 (+Z outward normal):
        for (int ix = 0; ix < res; ++ix) {
            const Vector3f t0 = top_pos(ix, res);
            const Vector3f t1 = top_pos(ix + 1, res);
            const Vector3f b0(t0.x, y_bottom, z1);
            const Vector3f b1(t1.x, y_bottom, z1);
            AppendQuadFace(data, b0, b1, t1, t0);
        }
        // 4. Left wall at x = x0 (-X outward normal):
        for (int iz = 0; iz < res; ++iz) {
            const Vector3f t0 = top_pos(0, iz);
            const Vector3f t1 = top_pos(0, iz + 1);
            const Vector3f b0(x0, y_bottom, t0.z);
            const Vector3f b1(x0, y_bottom, t1.z);
            AppendQuadFace(data, b0, b1, t1, t0);
        }
        // 5. Right wall at x = x1 (+X outward normal):
        for (int iz = 0; iz < res; ++iz) {
            const Vector3f t0 = top_pos(res, iz);
            const Vector3f t1 = top_pos(res, iz + 1);
            const Vector3f b0(x1, y_bottom, t0.z);
            const Vector3f b1(x1, y_bottom, t1.z);
            AppendQuadFace(data, b1, b0, t0, t1);
        }
        // 6. Bottom face at y = y_bottom (-Y outward normal):
        AppendQuadFace(data,
                       Vector3f(x0, y_bottom, z0),
                       Vector3f(x1, y_bottom, z0),
                       Vector3f(x1, y_bottom, z1),
                       Vector3f(x0, y_bottom, z1));
        return data;
    }

    } // namespace

    RenderSetup SpectralPrism()
    {
        // Camera at +Z looking toward -Z (+X screen RIGHT, +Y UP), framing the entire 3D crystal prism on the left.
        CameraParams camParams = {
            1.0f,
            600,
            26.0f,
            Vector3f(1.25f, -0.12f, 22.2f),
            Vector3f(1.25f, -0.12f, 0.0f),
            Vector3f(0.0f, 1.0f, 0.0f),
            0.0f,
            1.0f,
            -1
        };
        auto camera = std::make_unique<Camera>();
        camera->Create(camParams);

        auto integrator = std::make_unique<Integrator>(camera->image_width, camera->image_height, Integrator::AllThreads, 16);
        CausticConfig caustics;
        caustics.enabled = true;
        caustics.photons_per_iteration = 6000;
        caustics.max_beams_per_iteration = 3000;
        caustics.beam_radius = 0.062f;
        caustics.radius_alpha = 0.74f;
        caustics.default_medium_id = 0;
        caustics.enable_surface_caustics = false;
        caustics.enable_volume_beams = true;
        integrator->SetCausticConfig(caustics);

        auto sampler = std::make_unique<Sampler>(FilterType::GAUSSIAN);
        auto scene = std::make_unique<Scene>();
        scene->SetBackgroundColor(Vector3f(0.0f));

        // 1. Exterior aerosol fog chamber (medium_id = 0): moody slate-gray fog for high spectral contrast.
        auto fog = std::make_shared<HomogeneousMedium>(Vector3f(0.022f), Vector3f(0.001f),
                                                       std::make_shared<IsotropicPhase>(), 1.0f);
        scene->AddMedium(fog);
        scene->Add(std::make_shared<Box>(Vector3f(0.0f), Vector3f(48.0f, 36.0f, 8.0f), Transform(), nullptr, 0, -1));

        // 2. Interior dispersive crystal medium inside the prism (medium_id = 1):
        // subtle Tyndall scatter reveals internal crossing rainbow cones without clouding the clear glass!
        auto crystal_tyndall = std::make_shared<HomogeneousMedium>(
            Vector3f(0.009f), Vector3f(0.001f),
            std::make_shared<IsotropicPhase>(), 1.54f, 1.0f, 3.7f);
        scene->AddMedium(crystal_tyndall);

        OpenPBRParameters prism_params;
        prism_params.transmission_weight = 1.0f;
        prism_params.specular_roughness = 0.0f;
        prism_params.specular_ior = 1.54f;
        prism_params.transmission_dispersion_scale = 1.0f;
        prism_params.transmission_dispersion_abbe_number = 3.7f;
        auto prism_mat = std::make_shared<OpenPBR>(prism_params);

        MeshData prism_data = BuildTriangularPrismMesh(-1.05f, 0.95f, 1.08f, 1.55f);
        Transform prism_xf = Transform::Translate(Vector3f(-3.45f, -0.22f, 0.0f)) *
                             Transform::Rotate(Vector3f(7.0f, -22.0f, 0.0f));
        scene->Add(std::make_shared<Mesh>(std::move(prism_data), MeshMaterialBindings{prism_mat, {}, false},
                                          prism_xf, 1, 0));

        // Broad horizontal white sheet beam illuminating the room fog uniformly & casting the pitch-black umbra.
        auto sheet_beam = std::make_shared<CollimatedBeamLight>(
            Vector3f(-17.0f, -12.0f, -0.85f),
            Vector3f(0.0f, 24.0f, 0.0f),
            Vector3f(0.0f, 0.0f, 1.70f),
            Vector3f(14.0f, 14.0f, 14.0f));
        sheet_beam->SetCastsCaustics(false);
        scene->AddLights(sheet_beam);

        // Prism-entry concentrated slit beam starting off-screen left (x = -5.15) just before the prism apex:
        // zero visible white bar on the left, zero umbra leak, and electric full-spectrum rainbow fans!
        auto prism_beam = std::make_shared<CollimatedBeamLight>(
            Vector3f(-5.15f, -1.14f, -0.85f),
            Vector3f(0.0f, 1.84f, 0.0f),
            Vector3f(0.0f, 0.0f, 1.70f),
            Vector3f(185.0f, 185.0f, 185.0f));
        scene->AddLights(prism_beam);

        scene->BuildBVH();
        scene->BuildLightTable();
        return {std::move(camera), std::move(integrator), std::move(sampler), std::move(scene)};
    }

    RenderSetup DispersiveMonkey()
    {
        // Camera at +Z looking toward origin (+X screen right, +Y up), subtle studio DoF for soft horizon edge.
        CameraParams camParams = {
            1.0f,
            600,
            34.0f,
            Vector3f(0.48f, 2.74f, 5.15f),
            Vector3f(0.32f, 0.58f, 0.06f),
            Vector3f(0.0f, 1.0f, 0.0f),
            0.45f,
            5.20f,
            -1
        };
        auto camera = std::make_unique<Camera>();
        camera->Create(camParams);

        auto integrator = std::make_unique<Integrator>(camera->image_width, camera->image_height, Integrator::AllThreads, 18);
        CausticConfig caustics;
        caustics.enabled = true;
        caustics.photons_per_iteration = 90000;
        caustics.surface_radius = 0.038f;
        caustics.radius_alpha = 0.68f;
        caustics.enable_surface_caustics = true;
        caustics.enable_volume_beams = false;
        integrator->SetCausticConfig(caustics);

        auto sampler = std::make_unique<Sampler>(FilterType::GAUSSIAN);
        auto scene = std::make_unique<Scene>();
        scene->SetBackgroundColor(Vector3f(0.0f));

        auto floor_mat = DiffuseSurface(Vector3f(0.80f, 0.80f, 0.80f));
        Transform floor_xf = Transform::Rotate(Vector3f(0.0f, -8.0f, 0.0f));
        scene->Add(std::make_shared<Quad>(
            Vector3f(-12.0f, 0.0f, -5.6f),
            Vector3f(0.0f, 0.0f, 18.0f),
            Vector3f(24.0f, 0.0f, 0.0f),
            floor_xf,
            floor_mat));

        // High-dispersion crystal glass Suzanne in upper-left, cranium focusing key beam into a blazing rainbow streak.
        OpenPBRParameters crystal;
        crystal.transmission_weight = 1.0f;
        crystal.specular_roughness = 0.0f;
        crystal.specular_ior = 1.60f;
        crystal.transmission_dispersion_scale = 1.0f;
        crystal.transmission_dispersion_abbe_number = 9.8f;
        auto crystal_mat = std::make_shared<OpenPBR>(crystal);

        const auto& fm = FileManager::Instance();
        Transform monkey_xf = Transform::Translate(Vector3f(-0.76f, 0.03f, -0.45f)) *
                              Transform::Rotate(Vector3f(-18.0f, 170.0f, 4.0f)) *
                              Transform::Scale(1.12f);
        scene->Add(std::make_shared<Mesh>(fm.getModelPath("suzanne.obj"), monkey_xf, crystal_mat));

        // 1. Key collimated beam from upper-back-left: 100% of caustic photons focus onto Suzanne's silhouette.
        const Vector3f beam_dir = glm::normalize(Vector3f(0.60f, -0.52f, 0.61f));
        const Vector3f beam_right = glm::normalize(glm::cross(Vector3f(0.0f, 1.0f, 0.0f), beam_dir));
        const Vector3f beam_up = glm::normalize(glm::cross(beam_dir, beam_right));
        const float span = 24.0f;
        const Vector3f monkey_center(-0.76f, 1.12f, -0.45f);
        const Vector3f beam_center = monkey_center - 8.0f * beam_dir;
        auto key_beam = std::make_shared<CollimatedBeamLight>(
            beam_center - 0.5f * span * (beam_right + beam_up),
            span * beam_right,
            span * beam_up,
            Vector3f(2.75f, 2.75f, 2.75f));
        key_beam->SetPhotonWindow(0.5f - 1.55f / span, 0.5f + 1.55f / span,
                                  0.5f - 1.35f / span, 0.5f + 1.35f / span);
        scene->AddLights(key_beam);

        // 2. Overhead + front-camera studio catchlights (CastsCaustics = false):
        // puts gleaming white studio reflections on Suzanne's eyeballs, brow ridges, nose & ears while keeping shadow dark!
        auto top_softbox = std::make_shared<Quad>(
            Vector3f(-2.6f, 7.8f, 0.6f),
            Vector3f(2.6f, 0.0f, 0.0f),
            Vector3f(0.0f, -0.4f, 2.6f),
            Transform(),
            EmissiveSurface(Vector3f(3.0f, 3.0f, 3.0f)));
        auto top_light = std::make_shared<QuadAreaLight>(top_softbox);
        top_light->SetCastsCaustics(false);
        scene->AddLights(top_light);

        // Front catchlight behind/above camera facing -Z/-Y toward Suzanne's eyes (normal: cross((-X), (+Y)) = -Z!):
        auto eye_catchlight = std::make_shared<Quad>(
            Vector3f(0.9f, 3.4f, 6.2f),
            Vector3f(-2.8f, 0.0f, 0.0f),
            Vector3f(0.0f, 2.2f, -0.8f),
            Transform(),
            EmissiveSurface(Vector3f(2.4f, 2.4f, 2.4f)));
        auto eye_light = std::make_shared<QuadAreaLight>(eye_catchlight);
        eye_light->SetCastsCaustics(false);
        scene->AddLights(eye_light);

        scene->BuildBVH();
        scene->BuildLightTable();
        return {std::move(camera), std::move(integrator), std::move(sampler), std::move(scene)};
    }

    RenderSetup WaterCornellBox()
    {
        CameraParams camParams = {
            1.0f,
            600,
            41.5f,
            Vector3f(278.0f, 278.0f, -800.0f),
            Vector3f(278.0f, 278.0f, 0.0f),
            Vector3f(0.0f, 1.0f, 0.0f),
            0.0f,
            1.0f,
            -1
        };
        auto camera = std::make_unique<Camera>();
        camera->Create(camParams);

        auto integrator = std::make_unique<Integrator>(camera->image_width, camera->image_height, Integrator::AllThreads, 20);
        CausticConfig caustics;
        caustics.enabled = true;
        caustics.photons_per_iteration = 90000;
        caustics.max_beams_per_iteration = 4500;
        caustics.surface_radius = 5.8f;
        caustics.beam_radius = 5.8f;
        caustics.radius_alpha = 0.68f;
        caustics.enable_surface_caustics = true;
        caustics.enable_volume_beams = true;
        integrator->SetCausticConfig(caustics);

        auto sampler = std::make_unique<Sampler>(FilterType::GAUSSIAN);
        auto scene = std::make_unique<Scene>();
        scene->SetBackgroundColor(Vector3f(0.0f));

        // Note: camera at -Z looking +Z -> +X is screen LEFT (Red), -X (x=0) is screen RIGHT (Green)!
        auto red_mat = DiffuseSurface(Vector3f(0.68f, 0.06f, 0.05f));
        auto green_mat = DiffuseSurface(Vector3f(0.10f, 0.52f, 0.12f));
        auto white_mat = DiffuseSurface(Vector3f(0.76f, 0.76f, 0.76f));
        auto blue_cube_mat = DiffuseSurface(Vector3f(0.42f, 0.58f, 0.88f));
        auto emit_mat = EmissiveSurface(Vector3f(14200.0f, 14200.0f, 14200.0f));

        // Left wall (x = 555, inward normal -X)
        scene->Add(std::make_shared<Quad>(Vector3f(555.0f, 0.0f, 0.0f),
                                          Vector3f(0.0f, 0.0f, 555.0f),
                                          Vector3f(0.0f, 555.0f, 0.0f),
                                          Transform(), red_mat));
        // Right wall (x = 0, inward normal +X)
        scene->Add(std::make_shared<Quad>(Vector3f(0.0f, 0.0f, 0.0f),
                                          Vector3f(0.0f, 555.0f, 0.0f),
                                          Vector3f(0.0f, 0.0f, 555.0f),
                                          Transform(), green_mat));
        // Floor (y = 0, inward normal +Y)
        scene->Add(std::make_shared<Quad>(Vector3f(0.0f, 0.0f, 0.0f),
                                          Vector3f(0.0f, 0.0f, 555.0f),
                                          Vector3f(555.0f, 0.0f, 0.0f),
                                          Transform(), white_mat));
        // Ceiling (y = 555, inward normal -Y)
        scene->Add(std::make_shared<Quad>(Vector3f(0.0f, 555.0f, 0.0f),
                                          Vector3f(555.0f, 0.0f, 0.0f),
                                          Vector3f(0.0f, 0.0f, 555.0f),
                                          Transform(), white_mat));
        // Back wall (z = 555, inward normal -Z)
        scene->Add(std::make_shared<Quad>(Vector3f(0.0f, 0.0f, 555.0f),
                                          Vector3f(555.0f, 0.0f, 0.0f),
                                          Vector3f(0.0f, 555.0f, 0.0f),
                                          Transform(), white_mat));

        // Flush downward ceiling pin-light (6 x 6 at y = 554.8, z = 252 just in front of the tall block):
        // produces shimmering ceiling reflection caustics, crisp underwater Voronoi caustics, and god-ray shafts!
        auto pin_quad = std::make_shared<Quad>(Vector3f(275.0f, 554.8f, 249.0f),
                                               Vector3f(6.0f, 0.0f, 0.0f),
                                               Vector3f(0.0f, 0.0f, 6.0f),
                                               Transform(), emit_mat);
        scene->AddLights(std::make_shared<QuadAreaLight>(pin_quad));

        // Tall left block & short right block inside the water.
        Transform tall_xf = Transform::Translate(Vector3f(365.0f, 165.0f, 345.0f)) *
                            Transform::Rotate(Vector3f(0.0f, 16.0f, 0.0f));
        scene->Add(std::make_shared<Box>(Vector3f(0.0f), Vector3f(155.0f, 330.0f, 155.0f), tall_xf, white_mat));

        Transform short_xf = Transform::Translate(Vector3f(190.0f, 92.5f, 215.0f)) *
                             Transform::Rotate(Vector3f(0.0f, -18.0f, 0.0f));
        scene->Add(std::make_shared<Box>(Vector3f(0.0f), Vector3f(155.0f, 185.0f, 155.0f), short_xf, white_mat));

        // Stepped blue-tinted floor cubes across the bottom (matching Image 3).
        constexpr int GridN = 10;
        const float cell = 555.0f / float(GridN);
        for (int gz = 0; gz < GridN; ++gz) {
            for (int gx = 0; gx < GridN; ++gx) {
                const float cx = (gx + 0.5f) * cell;
                const float cz = (gz + 0.5f) * cell;
                if (cx > 270.0f && cx < 460.0f && cz > 250.0f && cz < 440.0f)
                    continue;
                if (cx > 100.0f && cx < 280.0f && cz > 125.0f && cz < 305.0f)
                    continue;
                const uint32_t h = hash_pixel(gx * 17 + 3, gz * 31 + 7);
                const float height = 18.0f + float(h % 68u);
                scene->Add(std::make_shared<Box>(
                    Vector3f(cx, 0.5f * height, cz),
                    Vector3f(cell * 0.94f, height, cell * 0.94f),
                    Transform(),
                    blue_cube_mat));
            }
        }

        // Scattering aqua water medium (medium_id = 0) + finely rippled water volume mesh.
        auto water_medium = std::make_shared<HomogeneousMedium>(
            Vector3f(0.00078f, 0.00105f, 0.00112f),
            Vector3f(0.00095f, 0.00022f, 0.00016f),
            std::make_shared<HenyeyGreensteinPhase>(0.36f),
            1.333f);
        scene->AddMedium(water_medium);

        OpenPBRParameters water_surf;
        water_surf.transmission_weight = 1.0f;
        water_surf.specular_roughness = 0.0f;
        water_surf.specular_ior = 1.333f;
        auto water_mat = std::make_shared<OpenPBR>(water_surf);

        MeshData water_mesh = BuildWaterVolumeMesh(-2.0f, 557.0f, 0.2f, 557.0f, -2.0f, 180);
        scene->Add(std::make_shared<Mesh>(std::move(water_mesh), MeshMaterialBindings{water_mat, {}, false},
                                          Transform(), 0, -1));

        scene->BuildBVH();
        scene->BuildLightTable();
        return {std::move(camera), std::move(integrator), std::move(sampler), std::move(scene)};
    }
}
