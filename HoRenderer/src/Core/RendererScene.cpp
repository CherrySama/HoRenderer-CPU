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
    std::shared_ptr<Renderer> McLaren()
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

        std::unique_ptr<Integrator> integrator = std::make_unique<Integrator>(camera->image_width, camera->image_height, 12, 12);
        std::unique_ptr<Sampler> sampler = std::make_unique<Sampler>(FilterType::GAUSSIAN);
        std::unique_ptr<Scene> scene = std::make_unique<Scene>();

        // material
        OpenPBRParameters ground;
        ground.base_color.value = Vector3f(0.18f);
        ground.specular_roughness = 0.65f;
        auto groundMaterial = std::make_shared<OpenPBR>(ground);
        auto emitMaterial = EmissiveSurface(Vector3f(6.0f));

        // model and material bindings
        auto fm = FileManager::getInstance();
        fm->init();
        auto data = LoadOBJ(fm->getModelPath("mclaren/f1_2021_mclaren_mcl35m.obj"));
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
            std::make_shared<HDRTexture>(fm->getEnvBGPath("studio.hdr")), 0.7f));

        scene->BuildBVH();
        scene->BuildLightTable();
        return std::make_shared<Renderer>(std::move(camera),
                                          std::move(integrator),
                                          std::move(sampler),
                                          std::move(scene));
    }

    std::shared_ptr<Renderer> CornellBox()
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

        std::unique_ptr<Integrator> integrator = std::make_unique<Integrator>(camera->image_width, camera->image_height, 12, 25);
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
        auto fm = FileManager::getInstance();
        fm->init();
        Transform dragon_transform = Transform::Translate(Vector3f(200.0f, 80.0f, 200.0f)) * Transform::Rotate(Vector3f(0.0f, 25.0f, 0.0f)) * Transform::Scale(300.0f);
        auto dragon_mesh = std::make_shared<Mesh>(fm->getModelPath("dragon.obj"),
                                                  dragon_transform,
                                                  clearFrostedGlassMaterial,
                                                  0,
                                                  -1);
        scene->Add(dragon_mesh);

        auto blueLiquidMedium = std::make_shared<HomogeneousMedium>(Vector3f(0.0f, 0.0f, 0.0f),
                                                                    Vector3f(0.024f, 0.008f, 0.0006f),
                                                                    std::make_shared<IsotropicPhase>(),
                                                                    Vector3f(1.5f));
        scene->AddMedium(blueLiquidMedium);

        scene->BuildBVH();
        scene->BuildLightTable(); 
        auto renderer = std::make_shared<Renderer>(std::move(camera), std::move(integrator), std::move(sampler), std::move(scene));
        return renderer;
    }

    std::shared_ptr<Renderer> HeterogeneousBunny()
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

        std::unique_ptr<Integrator> integrator = std::make_unique<Integrator>(camera->image_width, camera->image_height, 16, 256);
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

        auto fm = FileManager::getInstance();
        fm->init();
        const auto vdb_path = fm->getModelPath("bunny_smoke/bunny_smoke.vdb");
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
        return std::make_shared<Renderer>(std::move(camera),
                                          std::move(integrator),
                                          std::move(sampler),
                                          std::move(scene));
    }

    std::shared_ptr<Renderer> SpaichingenHill()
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

        std::unique_ptr<Integrator> integrator = std::make_unique<Integrator>(camera->image_width, camera->image_height, 12, 25);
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
        auto fm = FileManager::getInstance();
        fm->init();
        auto hdr_texture = std::make_shared<HDRTexture>(fm->getEnvBGPath("industrial.hdr").c_str());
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
        auto dragon_mesh = std::make_shared<Mesh>(fm->getModelPath("dragon.obj"),
                                                  dragon_transform,
                                                  frostedGlassMaterial);
        scene->Add(dragon_mesh);

        scene->BuildBVH();
        scene->BuildLightTable();

        auto renderer = std::make_shared<Renderer>(std::move(camera), std::move(integrator), std::move(sampler), std::move(scene));
        return renderer;
    }
}
