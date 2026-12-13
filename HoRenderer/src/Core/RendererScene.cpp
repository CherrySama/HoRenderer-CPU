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
#include <random>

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

    RenderSetup McLarenRain()
    {
        // Photorealistic night wet-asphalt F1 showcase (16:9):
        //  - 100% physically consistent lighting from real-world 4K night HDRI (Shanghai Bund, CC0);
        //  - Real scanned 2K race-track pit-lane asphalt PBR maps (diffuse, roughness, normal, CC0);
        //  - Physically based rain puddles (water-darkened porosity + flattened water surface) with
        //    domain-warped thin-film oil slicks (n_oil = 1.48 over n_water = 1.333) evaluated spectrally.
        // Shanghai International Circuit main straight centerline is around X = +4.5m
        // (pit wall at X = -9.4m, main grandstand wall at X = +17.4m, start/finish gantry at Z = +52m).
        // Shot like a real F1 trackside photographer: crouched low on the wet asphalt with a ~95mm
        // telephoto lens (vfov = 20 deg) and shallow DoF so the McLaren & foreground oil-slick puddle
        // are razor-sharp while the distant Twin Skybridge & 5 red start lights compress into creamy bokeh.
        constexpr float kFloorY = -0.565f;
        constexpr float kCarX = 4.5f;
        CameraParams camParams = {
            16.0f / 9.0f,
            960,
            24.0f,
            Vector3f(kCarX + 4.15f, 0.44f, -10.10f),
            Vector3f(kCarX - 0.05f, 0.62f, 2.50f),
            Vector3f(0.0f, 1.0f, 0.0f),
            0.46f,
            10.35f,
            -1
        };
        auto camera = std::make_unique<Camera>();
        camera->Create(camParams);

        auto integrator = std::make_unique<Integrator>(camera->image_width, camera->image_height, Integrator::AllThreads, 12);
        auto sampler = std::make_unique<Sampler>(FilterType::GAUSSIAN);
        auto scene = std::make_unique<Scene>();

        const auto& fm = FileManager::Instance();

        // Deep, moody twilight HDRI sky (kept below 1.25 to preserve rich contrast and grounded shadows).
        scene->AddEnvLight(std::make_shared<InfiniteAreaLight>(
            std::make_shared<HDRTexture>(fm.getEnvBGPath("rooftop_night_4k.hdr")), 1.15f));

        // --- Real scanned pit-lane asphalt PBR textures (Poly Haven CC0) ---
        const std::string asphalt_dir = fm.getTexturePath("asphalt_pit_lane/");
        auto asphalt_diff = std::make_shared<ImageTexture>(asphalt_dir + "asphalt_pit_lane_diffuse_2k.png",
                                                           ImageTexture::Encoding::SRGB);
        auto asphalt_rough = std::make_shared<ImageTexture>(asphalt_dir + "asphalt_pit_lane_rough_2k.png",
                                                            ImageTexture::Encoding::Linear);
        auto asphalt_norm = std::make_shared<ImageTexture>(asphalt_dir + "asphalt_pit_lane_nor_gl_2k.png",
                                                           ImageTexture::Encoding::Linear);

        // Smooth 2D value noise / fBm for natural rain-puddle basins & oil-film thickness variation.
        auto hash2 = [](int ix, int iz) -> float {
            uint32_t h = static_cast<uint32_t>(ix) * 374761393u + static_cast<uint32_t>(iz) * 668265263u;
            h = (h ^ (h >> 13)) * 1274126177u;
            return static_cast<float>((h ^ (h >> 16)) & 0x00FFFFFFu) * (1.0f / 16777216.0f);
        };
        auto vnoise = [hash2](float x, float z) -> float {
            const float fx = std::floor(x), fz = std::floor(z);
            const int ix = static_cast<int>(fx), iz = static_cast<int>(fz);
            float tx = x - fx, tz = z - fz;
            tx = tx * tx * (3.0f - 2.0f * tx);
            tz = tz * tz * (3.0f - 2.0f * tz);
            const float a = hash2(ix, iz);
            const float b = hash2(ix + 1, iz);
            const float c = hash2(ix, iz + 1);
            const float d = hash2(ix + 1, iz + 1);
            return glm::mix(glm::mix(a, b, tx), glm::mix(c, d, tx), tz);
        };
        auto fbm = [vnoise](float x, float z, int octaves) -> float {
            float sum = 0.0f, amp = 0.5f, freq = 1.0f, norm = 0.0f;
            for (int i = 0; i < octaves; ++i) {
                sum += amp * vnoise(x * freq, z * freq);
                norm += amp;
                freq *= 2.03f;
                amp *= 0.5f;
            }
            return sum / norm;
        };
        auto smoothstep = [](float e0, float e1, float x) -> float {
            const float t = glm::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
        };

        // Ground UVs on Shanghai tarmac are world meters: u = z, v = x; tile real asphalt at 1.4m per repeat.
        // Modulate puddle basins with real scanned asphalt micro-roughness so water edges creep organically
        // into real stone crevices instead of looking like smooth airbrushed blobs.
        constexpr float kTileMeters = 1.4f;
        auto puddle_mask = [fbm, smoothstep, asphalt_rough, kCarX](float x, float z) -> float {
            const float lx = x - kCarX;
            const float base = fbm(lx * 0.42f + 1.7f, z * 0.36f - 0.8f, 4);
            const float micro = 1.0f - asphalt_rough->GetColor(z / kTileMeters, x / kTileMeters).x;
            const float dx1 = (lx - 1.45f) / 2.6f, dz1 = (z + 3.80f) / 3.2f;
            const float pool1 = std::exp(-(dx1 * dx1 + dz1 * dz1));
            const float dx2 = (lx + 1.15f) / 2.5f, dz2 = (z - 2.20f) / 3.0f;
            const float pool2 = std::exp(-(dx2 * dx2 + dz2 * dz2));
            return smoothstep(0.56f, 0.65f, base + 0.14f * (micro - 0.45f) + 0.30f * pool1 + 0.24f * pool2);
        };

        auto oil_eval = [fbm, smoothstep, puddle_mask, kCarX](float x, float z, float& out_weight, float& out_thickness) {
            const float p = puddle_mask(x, z);
            if (p <= 0.01f) {
                out_weight = 0.0f;
                out_thickness = 0.40f;
                return;
            }
            const float lx = x - kCarX;
            // Domain-warped organic oil film thickness in [0.24 .. 0.80] um (1st-2nd order spectral interference).
            const float wx = fbm(lx * 1.15f + 4.3f, z * 1.15f - 2.1f, 3) - 0.5f;
            const float wz = fbm(lx * 1.15f - 7.1f, z * 1.15f + 5.9f, 3) - 0.5f;
            const float swirl = fbm(lx * 1.60f + 2.5f * wx, z * 1.60f + 2.5f * wz, 4);
            const float patch = fbm(lx * 0.52f - 3.2f, z * 0.52f + 1.4f, 3);
            const float dx = (lx - 1.45f) / 3.0f, dz = (z + 3.80f) / 3.2f;
            const float fg_bias = std::exp(-(dx * dx + dz * dz));
            out_weight = p * smoothstep(0.24f, 0.46f, patch + 0.50f * fg_bias);
            out_thickness = 0.24f + 0.56f * swirl;
        };

        // Wet asphalt albedo: real scanned diffuse darkened by water porosity (stronger in puddles).
        // Shanghai tarmac & Pit_lane meshes carry world-meter UVs: u = z (meters), v = x (meters).
        auto track_color_tex = std::make_shared<ProceduralTexture>(
            [asphalt_diff, puddle_mask](float u, float v) {
                const float z = u;
                const float x = v;
                const float p = puddle_mask(x, z);
                const Vector3f dry = asphalt_diff->GetColor(z / kTileMeters, x / kTileMeters);
                // Wet porous asphalt darkens by ~60% (internal multiple scattering in water film).
                const float wet_darken = glm::mix(0.48f, 0.16f, p);
                return dry * wet_darken;
            });

        // Packed surface params: R = wet roughness, G = thin_film_weight, B = thin_film_thickness_um.
        auto track_params_tex = std::make_shared<ProceduralTexture>(
            [asphalt_rough, puddle_mask, oil_eval](float u, float v) {
                const float z = u;
                const float x = v;
                const float p = puddle_mask(x, z);
                const float dry_r = asphalt_rough->GetColor(z / kTileMeters, x / kTileMeters).x;
                const float wet_asphalt_r = glm::clamp(dry_r * 0.68f, 0.22f, 0.62f);
                const float rough = glm::mix(wet_asphalt_r, 0.010f, p);
                float oil_w = 0.0f, oil_t = 0.40f;
                oil_eval(x, z, oil_w, oil_t);
                return Vector3f(rough, oil_w, oil_t);
            });

        // Wet asphalt normal: real scanned micro-geometry flattened smoothly to a calm mirror inside puddles.
        auto track_normal_tex = std::make_shared<ProceduralTexture>(
            [asphalt_norm, puddle_mask](float u, float v) {
                const float z = u;
                const float x = v;
                const float p = puddle_mask(x, z);
                const Vector3f scanned = asphalt_norm->GetColor(z / kTileMeters, x / kTileMeters);
                Vector3f n = scanned * 2.0f - Vector3f(1.0f);
                n.x *= 1.5f;
                n.y *= 1.5f;
                n = glm::normalize(n);
                const Vector3f boosted = n * 0.5f + Vector3f(0.5f);
                return glm::mix(boosted, Vector3f(0.5f, 0.5f, 1.0f), p * 0.97f);
            });

        OpenPBRParameters track_mat_params;
        track_mat_params.base_color = {Vector3f(1.0f), track_color_tex};
        track_mat_params.specular_weight = 1.0f;
        track_mat_params.specular_ior = 1.333f; // Pure water surface IOR
        track_mat_params.specular_roughness.value = 1.0f;
        track_mat_params.specular_roughness.texture = track_params_tex;
        track_mat_params.specular_roughness.channel = 0;
        track_mat_params.thin_film_weight.value = 1.0f;
        track_mat_params.thin_film_weight.texture = track_params_tex;
        track_mat_params.thin_film_weight.channel = 1;
        track_mat_params.thin_film_thickness.value = 1.0f;
        track_mat_params.thin_film_thickness.texture = track_params_tex;
        track_mat_params.thin_film_thickness.channel = 2;
        track_mat_params.thin_film_ior = 1.49f; // Real physical hydrocarbon motor-oil refractive index
        track_mat_params.geometry_normal = track_normal_tex;
        auto track_material = std::make_shared<OpenPBR>(track_mat_params);

        // --- Real 3D Shanghai International Circuit main straight (start/finish, twin skybridges, grandstands) ---
        auto grass_img = std::make_shared<ImageTexture>(
            fm.getModelPath("shanghai_track/textures/grass-detailrealistic.png"),
            ImageTexture::Encoding::SRGB);
        auto grass_tiled = std::make_shared<TiledTexture>(grass_img, Vector2f(1.0f / 3.2f, 1.0f / 3.2f));
        OpenPBRParameters wet_grass_params;
        wet_grass_params.base_color = {Vector3f(0.46f, 0.52f, 0.40f), grass_tiled};
        wet_grass_params.specular_weight = 0.35f;
        wet_grass_params.specular_roughness = 0.62f;
        wet_grass_params.base_diffuse_roughness = 0.85f;
        auto wet_grass_material = std::make_shared<OpenPBR>(wet_grass_params);

        auto track_data = LoadOBJ(fm.getModelPath("shanghai_track/shanghai_straight.obj"));
        MeshMaterialBindings track_bindings;
        std::vector<bool> track_used(track_data.slots.size(), false);
        for (size_t slot : track_data.material_slots) track_used[slot] = true;
        for (size_t i = 0; i < track_data.slots.size(); ++i) {
            if (!track_used[i]) continue;
            const auto& slot = track_data.slots[i];
            if (slot.name == "tarmac" || slot.name == "Pit_lane") {
                track_bindings.overrides[slot.name] = track_material;
                continue;
            }
            if (slot.name == "Prato") {
                track_bindings.overrides[slot.name] = wet_grass_material;
                continue;
            }
            std::shared_ptr<Texture> color = std::make_shared<SolidTexture>(slot.diffuse_color);
            if (!slot.diffuse_texture_path.empty()) {
                auto image = std::make_shared<ImageTexture>(slot.diffuse_texture_path);
                if (image->IsLoaded())
                    color = std::make_shared<ScaledTexture>(image, slot.diffuse_color);
            }
            OpenPBRParameters surface;
            surface.base_color = {Vector3f(1.0f), color};
            if (slot.name == "sha_building_glasstower_a_03") {
                // Warm interior architectural lighting glowing through the Shanghai control-tower glass
                surface.specular_roughness = 0.08f;
                surface.coat_weight = 1.0f;
                surface.coat_roughness = 0.05f;
                surface.coat_ior = 1.52f;
                surface.emission_color = Vector3f(0.85f, 0.64f, 0.36f);
                surface.emission_luminance = 0.45f;
            } else if (slot.name.find("glass") != std::string::npos) {
                surface.specular_roughness = 0.08f;
                surface.coat_weight = 1.0f;
                surface.coat_roughness = 0.05f;
                surface.coat_ior = 1.52f;
            } else if (slot.name == "Line_asf" || slot.name == "sha_gridlines_a" || slot.name == "LInea_PITNew") {
                // Wet painted track lines & starting grid boxes
                surface.specular_roughness = 0.14f;
                surface.specular_ior = 1.333f;
            } else if (slot.name == "Out" || slot.name == "14" || slot.name == "15" ||
                       slot.name.find("runoff") != std::string::npos || slot.name.find("tarmac") != std::string::npos) {
                // Rain-darkened concrete/tarmac runoff apron alongside the main straight
                surface.base_color = {Vector3f(0.32f), color};
                surface.specular_roughness = 0.24f;
                surface.specular_ior = 1.333f;
            } else {
                // Rain-dampened trackside walls, barriers & grandstands
                surface.specular_roughness = 0.34f;
                surface.base_diffuse_roughness = 0.50f;
            }
            track_bindings.overrides[slot.name] = std::make_shared<OpenPBR>(surface);
        }
        scene->Add(std::make_shared<Mesh>(std::move(track_data), track_bindings));

        // --- McLaren MCL35M with rain-slicked clearcoat ---
        auto data = LoadOBJ(fm.getModelPath("mclaren/f1_2021_mclaren_mcl35m.obj"));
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
            OpenPBRParameters surface;
            surface.base_color = {Vector3f(1.0f), color};
            if (slot.name == "mat6" || slot.name == "mat7") {
                surface.specular_roughness = 0.36f;
                surface.base_diffuse_roughness = 0.45f;
                surface.coat_weight = 0.40f;
                surface.coat_roughness = 0.14f;
            } else if (slot.name == "mat5") {
                surface.specular_roughness = 0.35f;
                surface.base_diffuse_roughness = 0.35f;
            } else if (slot.name == "mat4") {
                surface.specular_roughness = 0.22f;
                surface.coat_weight = 1.0f;
                surface.coat_roughness = 0.10f;
                surface.coat_ior = 1.5f;
            } else {
                surface.specular_roughness = 0.18f;
                surface.coat_weight = 1.0f;
                surface.coat_roughness = 0.05f;
                surface.coat_ior = 1.52f;
            }
            bindings.overrides[slot.name] = std::make_shared<OpenPBR>(surface);
        }
        const Transform car_xf = Transform::Translate(Vector3f(kCarX, 0.0f, 0.0f));
        scene->Add(std::make_shared<Mesh>(std::move(data), bindings, car_xf));

        // Iconic glowing F1 red rain taillight on the rear crash structure.
        auto rain_taillight = std::make_shared<Box>(
            Vector3f(kCarX, -0.15f, -2.68f),
            Vector3f(0.07f, 0.16f, 0.04f),
            Transform(),
            EmissiveSurface(Vector3f(45.0f, 1.2f, 0.8f)));
        scene->Add(rain_taillight);

        // Five iconic red F1 Starting Lights glowing on the Shanghai Start/Finish gantry (Z = 51.6m).
        auto start_led_mat = EmissiveSurface(Vector3f(60.0f, 1.6f, 0.8f));
        for (int pod = 0; pod < 5; ++pod) {
            const float px = 0.72f + pod * 0.60f;
            scene->Add(std::make_shared<Sphere>(Vector3f(px, 5.22f, 51.58f), 0.11f, Transform(), start_led_mat));
            scene->Add(std::make_shared<Sphere>(Vector3f(px, 5.54f, 51.58f), 0.11f, Transform(), start_led_mat));
        }

        // Warm pit-garage bay flood spill along the Shanghai pit building on the right (X ~ -16m)
        // for rich warm/cool color contrast against the twilight sky and metal-halide stadium towers.
        const Vector3f pit_warm(520.0f, 310.0f, 155.0f);
        for (float pz : {4.0f, 26.0f, 48.0f}) {
            auto pit_spot = std::make_shared<SpotLight>(
                Vector3f(-16.5f, 4.6f, pz),
                Vector3f(-4.0f, kFloorY, pz),
                pit_warm, 58.0f, 22.0f);
            pit_spot->SetCastsCaustics(false);
            scene->AddLights(pit_spot);
        }

        // High-contrast overhead F1 metal-halide stadium floodlights (tighter cones for dramatic
        // pools of light and deep grounded shadows instead of flat uniform fill).
        const Vector3f stadium_cool(3400.0f, 3480.0f, 3720.0f);
        auto flood1 = std::make_shared<SpotLight>(
            Vector3f(kCarX - 10.5f, 19.0f, 2.5f),
            Vector3f(kCarX, kFloorY, 0.0f),
            stadium_cool * 1.10f, 32.0f, 14.0f);
        flood1->SetCastsCaustics(false);
        scene->AddLights(flood1);

        auto flood2 = std::make_shared<SpotLight>(
            Vector3f(kCarX - 12.0f, 18.0f, 28.0f),
            Vector3f(kCarX, kFloorY, 28.0f),
            stadium_cool * 1.05f, 38.0f, 16.0f);
        flood2->SetCastsCaustics(false);
        scene->AddLights(flood2);

        auto flood3 = std::make_shared<SpotLight>(
            Vector3f(kCarX + 12.0f, 21.0f, 56.0f),
            Vector3f(kCarX, kFloorY, 52.0f),
            stadium_cool * 1.20f, 40.0f, 16.0f);
        flood3->SetCastsCaustics(false);
        scene->AddLights(flood3);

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
        // Toggle uniform room smoke inside the Cornell box (set false or comment out the smoke block below).
        constexpr bool kEnableSmoke = true;
        const int room_medium_id = kEnableSmoke ? 1 : -1;

        const auto& fm = FileManager::Instance();
        Transform dragon_transform = Transform::Translate(Vector3f(200.0f, 80.0f, 200.0f)) * Transform::Rotate(Vector3f(0.0f, 25.0f, 0.0f)) * Transform::Scale(300.0f);
        auto dragon_mesh = std::make_shared<Mesh>(fm.getModelPath("dragon.obj"),
                                                  dragon_transform,
                                                  clearFrostedGlassMaterial,
                                                  0,
                                                  room_medium_id);
        scene->Add(dragon_mesh);

        auto blueLiquidMedium = std::make_shared<HomogeneousMedium>(Vector3f(0.0f, 0.0f, 0.0f),
                                                                    Vector3f(0.024f, 0.008f, 0.0006f),
                                                                    std::make_shared<IsotropicPhase>(),
                                                                    1.5f);
        scene->AddMedium(blueLiquidMedium);

        // if (kEnableSmoke) {
        //     auto smokeMedium = std::make_shared<HomogeneousMedium>(
        //         Vector3f(0.0052f),                  // sigma_s: dense milky fog (tau ~ 3 across 555 box)
        //         Vector3f(0.0003f),                  // sigma_a: high albedo (~0.95) for bright atmospheric mist
        //         std::make_shared<IsotropicPhase>(), // smooth all-around volumetric glow
        //         1.0f);
        //     scene->AddMedium(smokeMedium); // medium_id = 1

        //     // Span [-5, 560] on the 5 walled sides (avoiding z-fighting and wall gaps)
        //     // while keeping the open front boundary flush with the Cornell box opening at z = 0.
        //     scene->Add(std::make_shared<Box>(
        //         Vector3f(277.5f, 277.5f, 280.0f),
        //         Vector3f(565.0f, 565.0f, 560.0f),
        //         Transform(),
        //         nullptr, // boundary-only medium volume
        //         1,       // interior: smokeMedium
        //         -1));    // exterior: air (camera is outside at z = -800)
        // }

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
        // "Dark Side of the Moon" composition (16:9 for video):
        //  - an equilateral flint prism, apex up, in a pitch-black chamber filled with thin haze;
        //  - ONE narrow white beam enters the left face near minimum deviation;
        //  - it disperses inside the glass and leaves the right face as a single clean spectrum fan,
        //    visible in the haze via spectral photon beams, landing on a matte screen on the right.
        constexpr float kAspect = 16.0f / 9.0f;
        CameraParams camParams = {
            kAspect,
            960,
            25.0f,
            Vector3f(1.30f, 0.30f, 17.0f),
            Vector3f(1.30f, -1.05f, 0.0f),
            Vector3f(0.0f, 1.0f, 0.0f),
            0.0f,
            15.0f,
            -1
        };
        auto camera = std::make_unique<Camera>();
        camera->Create(camParams);

        auto integrator = std::make_unique<Integrator>(camera->image_width, camera->image_height, Integrator::AllThreads, 16);
        CausticConfig caustics;
        caustics.enabled = true;
        caustics.photons_per_iteration = 24000;
        caustics.max_beams_per_iteration = 12000;
        caustics.beam_radius = 0.05f;
        caustics.surface_radius = 0.06f;
        caustics.radius_alpha = 0.72f;
        caustics.default_medium_id = 0;
        caustics.enable_surface_caustics = true;
        caustics.enable_volume_beams = true;
        integrator->SetCausticConfig(caustics);

        auto sampler = std::make_unique<Sampler>(FilterType::GAUSSIAN);
        auto scene = std::make_unique<Scene>();
        scene->SetBackgroundColor(Vector3f(0.0f));

        // 1. Thin haze filling the chamber (medium 0). Only lit by the beam itself -> background stays black.
        auto haze = std::make_shared<HomogeneousMedium>(Vector3f(0.045f), Vector3f(0.002f),
                                                        std::make_shared<HenyeyGreensteinPhase>(0.25f), 1.0f);
        scene->AddMedium(haze);
        scene->Add(std::make_shared<Box>(Vector3f(0.0f), Vector3f(40.0f, 24.0f, 8.0f), Transform(), nullptr, 0, -1));

        // 2. Dense flint glass interior (medium 1) with faint Tyndall scatter to reveal the beam inside the prism.
        constexpr float kIor = 1.62f;
        constexpr float kAbbe = 6.0f;
        auto flint = std::make_shared<HomogeneousMedium>(Vector3f(0.05f), Vector3f(0.002f),
                                                         std::make_shared<IsotropicPhase>(), kIor, 1.0f, kAbbe);
        scene->AddMedium(flint);

        OpenPBRParameters prism_params;
        prism_params.transmission_weight = 1.0f;
        prism_params.specular_roughness = 0.0f;
        prism_params.specular_ior = kIor;
        prism_params.transmission_dispersion_scale = 1.0f;
        prism_params.transmission_dispersion_abbe_number = kAbbe;
        auto prism_mat = std::make_shared<OpenPBR>(prism_params);

        // Equilateral cross-section, centroid at origin. Builder makes apex point -X; rotate -90 deg about Z -> apex up.
        constexpr float kHalfBase = 1.15f;
        const float tri_h = std::sqrt(3.0f) * kHalfBase;
        MeshData prism_data = BuildTriangularPrismMesh(-tri_h * 2.0f / 3.0f, tri_h / 3.0f, kHalfBase, 1.3f);
        const Vector3f prism_pos(-1.6f, 0.0f, 0.0f);
        Transform prism_xf = Transform::Translate(prism_pos) *
                             Transform::Rotate(Vector3f(0.0f, -14.0f, 0.0f)) *
                             Transform::Rotate(Vector3f(0.0f, 0.0f, -90.0f));
        scene->Add(std::make_shared<Mesh>(std::move(prism_data), MeshMaterialBindings{prism_mat, {}, false},
                                          prism_xf, 1, 0));

        // 3. Matte projection screen on the right, tilted to face the prism: catches the spectrum as a sharp band.
        // Normal = cross(u, v) ~ (-0.75, 0, 0.66): faces both the prism and the camera.
        auto screen_mat = DiffuseSurface(Vector3f(0.60f));
        const Vector3f screen_center(4.8f, -2.75f, 0.2f);
        const Vector3f screen_u = 4.2f * glm::normalize(Vector3f(0.66f, 0.0f, 0.75f));
        const Vector3f screen_v(0.0f, 4.0f, 0.0f);
        scene->Add(std::make_shared<Quad>(
            screen_center - 0.5f * screen_u - 0.5f * screen_v,
            screen_u,
            screen_v,
            Transform(),
            screen_mat));

        // 4. Single narrow white beam rising ~24 deg from the lower left onto the prism's left face (near min. deviation).
        const float rise = glm::radians(24.0f);
        const Vector3f beam_dir(std::cos(rise), std::sin(rise), 0.0f);
        const Vector3f beam_perp(-beam_dir.y, beam_dir.x, 0.0f);
        const Vector3f left_face_mid = prism_pos + Vector3f(-0.5f * kHalfBase, tri_h / 6.0f, 0.0f);
        const Vector3f aim = left_face_mid + Vector3f(-0.06f, -0.10f, 0.0f);
        const Vector3f beam_start = aim - 9.0f * beam_dir;
        constexpr float kBeamWidth = 0.16f;
        constexpr float kBeamDepth = 0.90f;
        // CollimatedBeamLight direction = normalize(cross(u, v)) = cross(beam_perp, +Z) = beam_dir.
        auto slit_beam = std::make_shared<CollimatedBeamLight>(
            beam_start - 0.5f * kBeamWidth * beam_perp - Vector3f(0.0f, 0.0f, 0.5f * kBeamDepth),
            kBeamWidth * beam_perp,
            Vector3f(0.0f, 0.0f, kBeamDepth),
            Vector3f(900.0f));
        scene->AddLights(slit_beam);

        // 5. Very dim softbox behind the camera (outside the haze box): gives the glass faces and edges a faint
        //    reflection so the prism body reads against the black, without lifting the haze noticeably.
        auto front_card = std::make_shared<Quad>(
            Vector3f(-7.0f, 7.0f, 19.0f),
            Vector3f(16.0f, 0.0f, 0.0f),
            Vector3f(0.0f, -7.0f, 0.0f),
            Transform(),
            EmissiveSurface(Vector3f(0.10f)));
        scene->Add(front_card);
        auto front_light = std::make_shared<QuadAreaLight>(front_card);
        front_light->SetCastsCaustics(false);
        scene->AddLights(front_light);

        scene->BuildBVH();
        scene->BuildLightTable();
        return {std::move(camera), std::move(integrator), std::move(sampler), std::move(scene)};
    }

    RenderSetup DispersiveMonkey()
    {
        // Studio "crystal under a spotlight" shot (dark stage, single hard key):
        //  - one small spotlight low behind-left of Suzanne -> elliptical light pool with soft radial falloff,
        //    long shadow thrown toward the camera, and the glass head focusing the key into a white-hot
        //    caustic with dispersed rainbow filaments fanning toward the lens;
        //  - pitch-black surroundings so glass edges pick up crisp dark outlines (no grey bounce cards);
        //  - a very dim overhead fill only to lift the shadow to a readable charcoal.
        const Vector3f monkey_center(0.0f, 1.0f, 0.0f);

        CameraParams camParams = {
            1.0f,
            600,
            36.0f,
            Vector3f(1.35f, 4.05f, 5.20f),
            Vector3f(1.05f, 0.50f, 1.05f),
            Vector3f(0.0f, 1.0f, 0.0f),
            0.0f,
            5.0f,
            -1
        };
        auto camera = std::make_unique<Camera>();
        camera->Create(camParams);

        auto integrator = std::make_unique<Integrator>(camera->image_width, camera->image_height, Integrator::AllThreads, 24);
        CausticConfig caustics;
        caustics.enabled = true;
        caustics.photons_per_iteration = 300000;
        caustics.surface_radius = 0.042f;
        caustics.radius_alpha = 0.68f;
        caustics.enable_surface_caustics = true;
        caustics.enable_volume_beams = false;
        integrator->SetCausticConfig(caustics);

        auto sampler = std::make_unique<Sampler>(FilterType::GAUSSIAN);
        auto scene = std::make_unique<Scene>();
        scene->SetBackgroundColor(Vector3f(0.0f));

        // Large seamless white stage floor: the visible "edge" in frame comes from the spotlight cone, not geometry.
        auto floor_mat = DiffuseSurface(Vector3f(0.80f, 0.80f, 0.80f));
        scene->Add(std::make_shared<Quad>(
            Vector3f(-30.0f, 0.0f, -30.0f),
            Vector3f(0.0f, 0.0f, 60.0f),
            Vector3f(60.0f, 0.0f, 0.0f),
            Transform(),
            floor_mat));

        // Clear high-dispersion crystal Suzanne facing the camera, chin resting on the floor.
        OpenPBRParameters crystal;
        crystal.transmission_weight = 1.0f;
        crystal.specular_roughness = 0.0f;
        crystal.specular_ior = 1.55f;
        crystal.transmission_dispersion_scale = 1.0f;
        crystal.transmission_dispersion_abbe_number = 7.0f;
        auto crystal_mat = std::make_shared<OpenPBR>(crystal);

        const auto& fm = FileManager::Instance();
        Transform monkey_xf = Transform::Translate(Vector3f(0.0f, 0.0f, 0.0f)) *
                              Transform::Rotate(Vector3f(-18.0f, 180.0f, 0.0f));
        scene->Add(std::make_shared<Mesh>(fm.getModelPath("suzanne.obj"), monkey_xf, crystal_mat));

        // Key spotlight: low (~30 deg elevation) behind-left, so the shadow runs toward camera-right.
        const Vector3f to_light = glm::normalize(Vector3f(-0.62f, 0.0f, -0.78f));
        const float elevation = glm::radians(34.0f);
        const float light_dist = 9.0f;
        const Vector3f light_pos = monkey_center +
                                   light_dist * (to_light * std::cos(elevation) + Vector3f(0.0f, std::sin(elevation), 0.0f));
        const Vector3f spot_target(1.0f, 0.0f, 1.4f);
        auto key_spot = std::make_shared<SpotLight>(light_pos, spot_target, Vector3f(520.0f), 21.0f, 9.0f);
        key_spot->SetPhotonCone(monkey_center, 11.0f);
        scene->AddLights(key_spot);

        // Very dim overhead fill canopy (also visible to glass as a faint dark-grey reflection).
        auto fill_panel = std::make_shared<Quad>(
            Vector3f(-12.0f, 14.0f, -12.0f),
            Vector3f(24.0f, 0.0f, 0.0f),
            Vector3f(0.0f, 0.0f, 24.0f),
            Transform(),
            EmissiveSurface(Vector3f(0.035f)));
        scene->Add(fill_panel);
        auto fill_light = std::make_shared<QuadAreaLight>(fill_panel);
        fill_light->SetCastsCaustics(false);
        scene->AddLights(fill_light);

        scene->BuildBVH();
        scene->BuildLightTable();
        return {std::move(camera), std::move(integrator), std::move(sampler), std::move(scene)};
    }

    RenderSetup WaterCornellBox()
    {
        CameraParams camParams = {
            16.0f / 9.0f,
            960,
            34.0f,
            Vector3f(278.0f, 272.0f, -545.0f),
            Vector3f(278.0f, 268.0f, 0.0f),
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

    RenderSetup SoapBubbles()
    {
        // Outdoor sunlit soap bubble macro photography (16:9):
        //  - Thin-walled soap spheres (air n=1.0 -> soap film n=1.333 -> air n=1.0) with exact
        //    spectral Airy thin-film interference & Marangoni swirl;
        //  - Shot with a macro telephoto lens (shallow DoF) against real sunlit outdoor foliage
        //    (spaichingen_hill_4k.hdr), so the bubbles are crystal-clear translucent with pastel
        //    iridescent cyan/magenta/emerald swirls and crisp sun catchlights.
        CameraParams camParams = {
            16.0f / 9.0f,
            960,
            26.0f,
            Vector3f(0.0f, 1.35f, -5.20f),
            Vector3f(0.0f, 0.05f, 0.0f),
            Vector3f(0.0f, 1.0f, 0.0f),
            0.72f,
            5.35f,
            -1
        };
        auto camera = std::make_unique<Camera>();
        camera->Create(camParams);

        auto integrator = std::make_unique<Integrator>(camera->image_width, camera->image_height, Integrator::AllThreads, 24);
        auto sampler = std::make_unique<Sampler>(FilterType::GAUSSIAN);
        auto scene = std::make_unique<Scene>();
        scene->SetBackgroundColor(Vector3f(0.003f, 0.004f, 0.007f));

        // 3D value noise for seam-free spherical Marangoni flow patterns.
        auto hash3 = [](int ix, int iy, int iz) -> float {
            uint32_t h = static_cast<uint32_t>(ix) * 374761393u +
                         static_cast<uint32_t>(iy) * 668265263u +
                         static_cast<uint32_t>(iz) * 2147483647u;
            h = (h ^ (h >> 13)) * 1274126177u;
            return static_cast<float>((h ^ (h >> 16)) & 0x00FFFFFFu) * (1.0f / 16777216.0f);
        };
        auto vnoise3 = [hash3](const Vector3f& p) -> float {
            const float fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z);
            const int ix = static_cast<int>(fx), iy = static_cast<int>(fy), iz = static_cast<int>(fz);
            float tx = p.x - fx, ty = p.y - fy, tz = p.z - fz;
            tx = tx * tx * (3.0f - 2.0f * tx);
            ty = ty * ty * (3.0f - 2.0f * ty);
            tz = tz * tz * (3.0f - 2.0f * tz);
            auto c = [&](int dx, int dy, int dz) { return hash3(ix + dx, iy + dy, iz + dz); };
            const float x00 = glm::mix(c(0, 0, 0), c(1, 0, 0), tx);
            const float x10 = glm::mix(c(0, 1, 0), c(1, 1, 0), tx);
            const float x01 = glm::mix(c(0, 0, 1), c(1, 0, 1), tx);
            const float x11 = glm::mix(c(0, 1, 1), c(1, 1, 1), tx);
            return glm::mix(glm::mix(x00, x10, ty), glm::mix(x01, x11, ty), tz);
        };
        auto fbm3 = [vnoise3](const Vector3f& p, int octaves) -> float {
            float sum = 0.0f, amp = 0.5f, freq = 1.0f, norm = 0.0f;
            for (int i = 0; i < octaves; ++i) {
                sum += amp * vnoise3(p * freq);
                norm += amp;
                freq *= 2.04f;
                amp *= 0.5f;
            }
            return sum / norm;
        };

        auto make_bubble_mat = [fbm3](float seed, float base_thick_um, float swirl_amp) {
            auto thick_tex = std::make_shared<ProceduralTexture>(
                [fbm3, seed, base_thick_um, swirl_amp](float u, float v) {
                    const float phi = u * 2.0f * PI;
                    const float theta = v * PI;
                    const Vector3f dir(std::sin(theta) * std::cos(phi),
                                       std::cos(theta),
                                       std::sin(theta) * std::sin(phi));
                    // Domain-warped Marangoni convection eddies across the sphere
                    const Vector3f s_off(seed * 7.3f, seed * 3.1f, seed * 5.7f);
                    const Vector3f warp(
                        fbm3(dir * 2.1f + s_off + Vector3f(1.3f, 0.0f, 0.0f), 3) - 0.5f,
                        fbm3(dir * 2.1f + s_off + Vector3f(0.0f, 2.7f, 0.0f), 3) - 0.5f,
                        fbm3(dir * 2.1f + s_off + Vector3f(0.0f, 0.0f, 4.1f), 3) - 0.5f);
                    const float eddy = fbm3(dir * 2.6f + 1.85f * warp + s_off, 4);
                    // Gravity drainage: thinner near the crown (dir.y -> +1), thicker near base (dir.y -> -1)
                    const float gravity = 0.5f * (1.0f - dir.y);
                    const float thickness_um = glm::clamp(
                        base_thick_um + 0.34f * gravity + swirl_amp * (eddy - 0.5f),
                        0.14f, 1.05f);
                    return Vector3f(thickness_um);
                });
            OpenPBRParameters p;
            p.geometry_thin_walled = true;
            p.base_weight = 0.0f;
            p.transmission_weight = 1.0f;
            p.specular_weight = 1.0f;
            p.specular_ior = 1.0f;      // Air inside the bubble
            p.specular_roughness = 0.0f;
            p.thin_film_weight = 1.0f;
            p.thin_film_ior = 1.333f;   // Soap-water refractive index
            p.thin_film_thickness.value = 1.0f;
            p.thin_film_thickness.texture = thick_tex;
            p.thin_film_thickness.channel = 0;
            return std::make_shared<OpenPBR>(p);
        };

        // Hero outdoor double-bubble cluster (large main bubble + smaller bubble nestled on top,
        // matching real soap-bubble macro photography) plus subtle floating satellites.
        struct BubbleSpec { Vector3f pos; float r; float seed; float base_t; float amp; };
        const BubbleSpec bubbles[] = {
            {Vector3f(-0.04f, -0.14f,  0.00f), 0.96f, 1.4f, 0.22f, 0.62f}, // Main hero bubble
            {Vector3f( 0.14f,  0.76f,  0.38f), 0.56f, 3.1f, 0.26f, 0.58f}, // Upper companion bubble
            {Vector3f(-1.58f,  0.22f,  1.20f), 0.34f, 5.2f, 0.24f, 0.55f}, // Distant-left bokeh bubble
            {Vector3f( 1.68f, -0.35f,  1.45f), 0.42f, 7.6f, 0.28f, 0.55f}, // Distant-right bokeh bubble
            {Vector3f(-1.12f, -0.72f, -1.05f), 0.22f, 9.2f, 0.20f, 0.56f}, // Foreground-left bokeh
        };
        for (const auto& b : bubbles) {
            scene->Add(std::make_shared<Sphere>(
                b.pos, b.r, Transform(), make_bubble_mat(b.seed, b.base_t, b.amp)));
        }

        // Real sunlit outdoor nature HDRI: looking slightly downward frames lush shaded green
        // foliage in creamy bokeh behind the crystal-clear iridescent bubbles, while the real
        // sky and sun overhead give authentic specular catchlights & pastel spectral sheen.
        const auto& fm = FileManager::Instance();
        scene->AddEnvLight(std::make_shared<InfiniteAreaLight>(
            std::make_shared<HDRTexture>(fm.getEnvBGPath("spaichingen_hill_4k.hdr")), 0.85f));

        scene->BuildBVH();
        scene->BuildLightTable();
        return {std::move(camera), std::move(integrator), std::move(sampler), std::move(scene)};
    }

    namespace {
    // High-resolution revolved jewelry wedding band with a mirror-cylindrical inner wall
    // (for a razor-sharp cardioid/nephroid caustic) and smoothly beveled rims + comfort-fit outer dome.
    MeshData BuildGoldRingMesh(float inner_r, float outer_r, float height, float bevel, int radial_segs = 180)
    {
        struct ProfPt { float r, y, nr, ny; };
        const float mid_r = 0.5f * (inner_r + outer_r);
        const float r_in_b = inner_r + bevel;
        const float r_out_b = outer_r - bevel;
        const float r_dome = outer_r + 0.035f * (outer_r - inner_r);
        // Closed profile traversed so cross(d_phi, d_prof) points OUTWARD from solid metal.
        // In right-handed Y-up: p(phi) = (r*cos(phi), y, r*sin(phi)), dp/dphi = (-sin, 0, cos).
        // For outer wall (nr = +1, ny = 0): cross(dp/dphi, dp/dprof) = cross((-s,0,c), (dr*c, dy, dr*s))
        //   = (-dy*c, dr*(s^2+c^2), -dy*s) -> points (-c, 0, -s) when dy > 0!
        // So going DOWN (dy < 0) on outer wall gives outward (+c, 0, +s), and going UP (dy > 0) on inner wall gives inward (-c, 0, -s)!
        const std::vector<ProfPt> prof = {
            // Inner wall going UP (inward normal -r)
            {inner_r, bevel,          -1.0f,  0.0f},
            {inner_r, height - bevel, -1.0f,  0.0f},
            // Top-inner bevel
            {inner_r, height - bevel, -0.707f, 0.707f},
            {r_in_b,  height,         -0.707f, 0.707f},
            // Top rim
            {r_in_b,  height,          0.0f,  1.0f},
            {r_out_b, height,          0.0f,  1.0f},
            // Top-outer bevel
            {r_out_b, height,          0.707f, 0.707f},
            {outer_r, height - bevel,  0.707f, 0.707f},
            // Gently domed outer wall going DOWN (outward normal +r)
            {outer_r, height - bevel,  0.98f,  0.18f},
            {r_dome,  0.5f * height,   1.0f,   0.0f},
            {outer_r, bevel,           0.98f, -0.18f},
            // Bottom-outer bevel
            {outer_r, bevel,           0.707f, -0.707f},
            {r_out_b, 0.0f,            0.707f, -0.707f},
            // Flat bottom resting on table (y = 0)
            {r_out_b, 0.0f,            0.0f, -1.0f},
            {r_in_b,  0.0f,            0.0f, -1.0f},
            // Bottom-inner bevel
            {r_in_b,  0.0f,           -0.707f, -0.707f},
            {inner_r, bevel,          -0.707f, -0.707f},
        };

        MeshData data;
        data.slots.push_back({"gold_ring", Vector3f(1.0f), ""});
        const int nprof = static_cast<int>(prof.size());
        for (int s = 0; s < radial_segs; ++s) {
            const float phi = (2.0f * PI * float(s)) / float(radial_segs);
            const float c = std::cos(phi), sn = std::sin(phi);
            for (int k = 0; k < nprof; ++k) {
                const auto& pt = prof[k];
                data.vertices.emplace_back(pt.r * c, pt.y, pt.r * sn);
                data.normals.emplace_back(glm::normalize(Vector3f(pt.nr * c, pt.ny, pt.nr * sn)));
            }
        }
        for (int s = 0; s < radial_segs; ++s) {
            const int s_next = (s + 1) % radial_segs;
            for (int k = 0; k + 1 < nprof; ++k) {
                // Skip zero-length duplicate crease vertices
                if (std::abs(prof[k].r - prof[k + 1].r) < 1e-6f &&
                    std::abs(prof[k].y - prof[k + 1].y) < 1e-6f)
                    continue;
                const int i00 = s * nprof + k;
                const int i01 = s * nprof + (k + 1);
                const int i10 = s_next * nprof + k;
                const int i11 = s_next * nprof + (k + 1);
                data.indices.emplace_back(i00, i10, i11);
                data.indices.emplace_back(i00, i11, i01);
                data.material_slots.push_back(0);
                data.material_slots.push_back(0);
            }
        }
        (void)mid_r;
        return data;
    }
    } // namespace

    RenderSetup CardioidRing()
    {
        // Macro jewelry caustic showcase (16:9):
        //  - A polished 18K gold wedding band resting on dark textured slate under a low-angle
        //    warm studio spotlight, focusing light off its cylindrical inner wall into a textbook
        //    glowing golden cardioid/nephroid heart-shaped caustic via SPPM surface photon mapping.
        CameraParams camParams = {
            16.0f / 9.0f,
            960,
            28.0f,
            Vector3f(0.0f, 4.15f, -4.15f),
            Vector3f(0.0f, 0.14f, 0.08f),
            Vector3f(0.0f, 1.0f, 0.0f),
            0.20f,
            5.85f,
            -1
        };
        auto camera = std::make_unique<Camera>();
        camera->Create(camParams);

        auto integrator = std::make_unique<Integrator>(camera->image_width, camera->image_height, Integrator::AllThreads, 16);
        CausticConfig caustics;
        caustics.enabled = true;
        caustics.photons_per_iteration = 320000;
        caustics.surface_radius = 0.022f;
        caustics.radius_alpha = 0.70f;
        caustics.enable_surface_caustics = true;
        caustics.enable_volume_beams = false;
        integrator->SetCausticConfig(caustics);

        auto sampler = std::make_unique<Sampler>(FilterType::GAUSSIAN);
        auto scene = std::make_unique<Scene>();

        // Subtle studio HDRI so the outer gold band reflects realistic studio highlights while
        // keeping the dark slate moody so the golden heart caustic glows brilliantly.
        const auto& fm = FileManager::Instance();
        scene->AddEnvLight(std::make_shared<InfiniteAreaLight>(
            std::make_shared<HDRTexture>(fm.getEnvBGPath("studio.hdr")), 0.24f));

        // Dark textured matte slate table using real scanned 2K micro-texture maps
        const std::string asphalt_dir = fm.getTexturePath("asphalt_pit_lane/");
        auto slate_diff = std::make_shared<ImageTexture>(asphalt_dir + "asphalt_pit_lane_diffuse_2k.png",
                                                         ImageTexture::Encoding::SRGB);
        auto slate_norm = std::make_shared<ImageTexture>(asphalt_dir + "asphalt_pit_lane_nor_gl_2k.png",
                                                         ImageTexture::Encoding::Linear);
        auto slate_color_tex = std::make_shared<ProceduralTexture>(
            [slate_diff](float u, float v) {
                const Vector3f c = slate_diff->GetColor(u * 4.5f, v * 4.5f);
                return c * Vector3f(0.20f, 0.21f, 0.24f);
            });
        auto slate_norm_tex = std::make_shared<ProceduralTexture>(
            [slate_norm](float u, float v) {
                const Vector3f s = slate_norm->GetColor(u * 4.5f, v * 4.5f);
                return glm::mix(Vector3f(0.5f, 0.5f, 1.0f), s, 0.45f);
            });
        OpenPBRParameters table_p;
        table_p.base_color = {Vector3f(1.0f), slate_color_tex};
        table_p.base_diffuse_roughness = 0.85f;
        table_p.specular_weight = 0.22f;
        table_p.specular_roughness = 0.58f;
        table_p.geometry_normal = slate_norm_tex;
        auto table_mat = std::make_shared<OpenPBR>(table_p);

        scene->Add(std::make_shared<Quad>(
            Vector3f(-15.0f, 0.0f, -15.0f),
            Vector3f(0.0f, 0.0f, 30.0f),
            Vector3f(30.0f, 0.0f, 0.0f),
            Transform(),
            table_mat));

        // Mirror-polished 18K warm gold wedding band (r_in = 1.05, r_out = 1.24, height = 0.72).
        // specular_roughness = 0.0f marks the metal as a delta specular reflector for SPPM caustics.
        OpenPBRParameters gold;
        gold.base_color = Vector3f(1.00f, 0.78f, 0.34f);
        gold.base_metalness = 1.0f;
        gold.specular_roughness = 0.0f;
        auto gold_mat = std::make_shared<OpenPBR>(gold);

        MeshData ring_mesh = BuildGoldRingMesh(1.05f, 1.24f, 0.56f, 0.045f, 180);
        scene->Add(std::make_shared<Mesh>(std::move(ring_mesh), MeshMaterialBindings{gold_mat, {}, false}));

        // Low-angle (~14 deg) warm key spotlight behind the ring (+Z) shining toward the camera (-Z):
        // rays clear the back rim, illuminate the full front inner cylinder, and reflect into a
        // textbook glowing golden heart-shaped caustic (nephroid/cardioid) inside the ring!
        const Vector3f light_pos(0.0f, 2.25f, 8.80f);
        auto key_spot = std::make_shared<SpotLight>(
            light_pos, Vector3f(0.0f, 0.12f, 0.0f),
            Vector3f(1180.0f, 1020.0f, 810.0f), 19.0f, 8.0f);
        key_spot->SetPhotonCone(Vector3f(0.0f, 0.28f, 0.0f), 11.0f);
        scene->AddLights(key_spot);

        scene->BuildBVH();
        scene->BuildLightTable();
        return {std::move(camera), std::move(integrator), std::move(sampler), std::move(scene)};
    }

    namespace {
    // Watertight, flat-shaded 57-facet Tolkowsky Round Brilliant Cut diamond (unit girdle radius R = 1).
    // Every triangle is wound so its geometric normal strictly points outward from the diamond center.
    MeshData BuildRoundBrilliantDiamondMesh()
    {
        MeshData data;
        data.slots.push_back({"diamond", Vector3f(1.0f), ""});

        const Vector3f interior_ref(0.0f, -0.05f, 0.0f);
        auto add_tri = [&](const Vector3f& a, const Vector3f& b, const Vector3f& c) {
            Vector3f p0 = a, p1 = b, p2 = c;
            Vector3f n = glm::cross(p1 - p0, p2 - p0);
            if (glm::dot(n, (p0 + p1 + p2) * (1.0f / 3.0f) - interior_ref) < 0.0f) {
                std::swap(p1, p2);
                n = -n;
            }
            n = glm::normalize(n);
            const int base = static_cast<int>(data.vertices.size());
            data.vertices.push_back(p0);
            data.vertices.push_back(p1);
            data.vertices.push_back(p2);
            for (int i = 0; i < 3; ++i)
                data.normals.push_back(n);
            data.indices.emplace_back(base, base + 1, base + 2);
            data.material_slots.push_back(0);
        };
        auto add_quad = [&](const Vector3f& a, const Vector3f& b, const Vector3f& c, const Vector3f& d) {
            add_tri(a, b, c);
            add_tri(a, c, d);
        };

        auto ring_pt = [](float r, float y, float deg) -> Vector3f {
            const float rad = glm::radians(deg);
            return Vector3f(r * std::cos(rad), y, r * std::sin(rad));
        };

        // Tolkowsky ideal proportions (girdle radius = 1.0, crown angle ~34.5 deg, pavilion ~40.75 deg)
        const float r_table = 0.56f;
        const float y_table = 0.324f;
        const float r_star = 0.785f;
        const float y_star = 0.172f;
        const float y_gt = 0.022f;
        const float y_gb = -0.022f;
        const float r_lg = 0.23f;
        const float y_lg = -0.665f;
        const Vector3f table_center(0.0f, y_table, 0.0f);
        const Vector3f culet(0.0f, -0.862f, 0.0f);

        Vector3f T[8], S[8], GT[16], GB[16], LG[8];
        for (int k = 0; k < 8; ++k) {
            T[k]  = ring_pt(r_table, y_table, k * 45.0f);
            S[k]  = ring_pt(r_star,  y_star,  (k + 0.5f) * 45.0f);
            LG[k] = ring_pt(r_lg,    y_lg,    (k + 0.5f) * 45.0f);
        }
        for (int m = 0; m < 16; ++m) {
            GT[m] = ring_pt(1.0f, y_gt, m * 22.5f);
            GB[m] = ring_pt(1.0f, y_gb, m * 22.5f);
        }

        // 1. Octagonal table (8 coplanar triangles)
        for (int k = 0; k < 8; ++k)
            add_tri(table_center, T[k], T[(k + 1) % 8]);

        // 2. Crown: 8 star facets + 8 bezel kites + 16 upper girdle facets
        for (int k = 0; k < 8; ++k) {
            const int kn = (k + 1) % 8;
            const int kp = (k + 7) % 8;
            const int g0 = (2 * k) % 16;
            const int g1 = (2 * k + 1) % 16;
            const int g2 = (2 * k + 2) % 16;
            add_tri(T[k], T[kn], S[k]);               // Star facet
            add_quad(T[k], S[k], GT[g0], S[kp]);      // Bezel / Kite facet
            add_tri(S[k], GT[g0], GT[g1]);            // Upper girdle A
            add_tri(S[k], GT[g1], GT[g2]);            // Upper girdle B
        }

        // 3. Girdle (16 thin vertical facets)
        for (int m = 0; m < 16; ++m) {
            const int mn = (m + 1) % 16;
            add_quad(GT[m], GT[mn], GB[mn], GB[m]);
        }

        // 4. Pavilion: 8 main pavilion kites + 16 lower girdle facets
        for (int k = 0; k < 8; ++k) {
            const int kp = (k + 7) % 8;
            const int g0 = (2 * k) % 16;
            const int g1 = (2 * k + 1) % 16;
            const int g2 = (2 * k + 2) % 16;
            add_quad(culet, LG[k], GB[g0], LG[kp]);   // Pavilion main facet
            add_tri(LG[k], GB[g0], GB[g1]);           // Lower girdle A
            add_tri(LG[k], GB[g1], GB[g2]);           // Lower girdle B
        }

        return data;
    }
    } // namespace

    RenderSetup DiamondFire()
    {
        // High-jewelry spectral dispersion showcase (16:9):
        //  - Exact 57-facet Tolkowsky Round Brilliant Cut diamonds (IOR = 2.418, Cauchy dispersion)
        //    resting on dark matte charcoal slate/velvet under crisp pin-point studio lights;
        //  - Direct optical fire inside the facets + SPPM rainbow starburst caustics across the floor.
        CameraParams camParams = {
            16.0f / 9.0f,
            960,
            26.0f,
            Vector3f(0.18f, 2.85f, -5.65f),
            Vector3f(0.12f, 0.38f, 0.12f),
            Vector3f(0.0f, 1.0f, 0.0f),
            0.22f,
            6.15f,
            -1
        };
        auto camera = std::make_unique<Camera>();
        camera->Create(camParams);

        auto integrator = std::make_unique<Integrator>(camera->image_width, camera->image_height, Integrator::AllThreads, 18);
        CausticConfig caustics;
        caustics.enabled = true;
        caustics.photons_per_iteration = 90000;
        caustics.surface_radius = 0.030f;
        caustics.radius_alpha = 0.70f;
        caustics.enable_surface_caustics = true;
        caustics.enable_volume_beams = false;
        integrator->SetCausticConfig(caustics);

        auto sampler = std::make_unique<Sampler>(FilterType::GAUSSIAN);
        auto scene = std::make_unique<Scene>();

        // Subtle studio HDRI adds authentic silvery-white brilliance/scintillation inside the
        // facets while keeping the dark stage deep so spectral rainbow fire & caustics pop.
        const auto& fm = FileManager::Instance();
        scene->AddEnvLight(std::make_shared<InfiniteAreaLight>(
            std::make_shared<HDRTexture>(fm.getEnvBGPath("studio.hdr")), 0.10f));

        // Dark textured matte charcoal velvet/slate stage
        const std::string asphalt_dir = fm.getTexturePath("asphalt_pit_lane/");
        auto stage_diff = std::make_shared<ImageTexture>(asphalt_dir + "asphalt_pit_lane_diffuse_2k.png",
                                                         ImageTexture::Encoding::SRGB);
        auto stage_norm = std::make_shared<ImageTexture>(asphalt_dir + "asphalt_pit_lane_nor_gl_2k.png",
                                                         ImageTexture::Encoding::Linear);
        auto stage_color_tex = std::make_shared<ProceduralTexture>(
            [stage_diff](float u, float v) {
                return stage_diff->GetColor(u * 5.0f, v * 5.0f) * Vector3f(0.16f, 0.16f, 0.19f);
            });
        auto stage_norm_tex = std::make_shared<ProceduralTexture>(
            [stage_norm](float u, float v) {
                return glm::mix(Vector3f(0.5f, 0.5f, 1.0f),
                                stage_norm->GetColor(u * 5.0f, v * 5.0f), 0.35f);
            });
        OpenPBRParameters stage_p;
        stage_p.base_color = {Vector3f(1.0f), stage_color_tex};
        stage_p.base_diffuse_roughness = 0.90f;
        stage_p.specular_weight = 0.12f;
        stage_p.specular_roughness = 0.65f;
        stage_p.geometry_normal = stage_norm_tex;
        auto stage_mat = std::make_shared<OpenPBR>(stage_p);

        scene->Add(std::make_shared<Quad>(
            Vector3f(-18.0f, 0.0f, -18.0f),
            Vector3f(0.0f, 0.0f, 36.0f),
            Vector3f(36.0f, 0.0f, 0.0f),
            Transform(),
            stage_mat));

        // True physical diamond optics (IOR = 2.418, dispersion enabled)
        OpenPBRParameters dia;
        dia.transmission_weight = 1.0f;
        dia.specular_roughness = 0.0f;
        dia.specular_ior = 2.418f;
        dia.transmission_dispersion_scale = 1.0f;
        dia.transmission_dispersion_abbe_number = 24.0f;
        auto diamond_mat = std::make_shared<OpenPBR>(dia);

        // Hero diamond resting tilted naturally on a pavilion facet (crown facing ~42 deg toward camera)
        MeshData d1_mesh = BuildRoundBrilliantDiamondMesh();
        const Transform d1_xf = Transform::Translate(Vector3f(-0.22f, 0.65f, 0.0f)) *
                                Transform::Rotate(Vector3f(-46.0f, 18.0f, -12.0f)) *
                                Transform::Scale(1.05f);
        scene->Add(std::make_shared<Mesh>(std::move(d1_mesh), MeshMaterialBindings{diamond_mat, {}, false}, d1_xf));

        // Smaller companion diamond resting behind-right in subtle macro bokeh
        MeshData d2_mesh = BuildRoundBrilliantDiamondMesh();
        const Transform d2_xf = Transform::Translate(Vector3f(1.38f, 0.42f, 0.72f)) *
                                Transform::Rotate(Vector3f(-48.0f, -34.0f, 15.0f)) *
                                Transform::Scale(0.68f);
        scene->Add(std::make_shared<Mesh>(std::move(d2_mesh), MeshMaterialBindings{diamond_mat, {}, false}, d2_xf));

        // Crisp high-jewelry studio pin-lights (small intense sources trigger maximum spectral fire
        // and rainbow starburst caustics without washing out the dark stage).
        auto key_spot = std::make_shared<SpotLight>(
            Vector3f(-4.2f, 6.2f, 2.8f),
            Vector3f(0.15f, 0.35f, 0.10f),
            Vector3f(620.0f, 600.0f, 580.0f), 26.0f, 10.0f);
        key_spot->SetPhotonCone(Vector3f(0.15f, 0.45f, 0.15f), 14.0f);
        scene->AddLights(key_spot);

        auto rim_spot = std::make_shared<SpotLight>(
            Vector3f(5.0f, 5.4f, 3.6f),
            Vector3f(0.15f, 0.35f, 0.10f),
            Vector3f(420.0f, 440.0f, 490.0f), 24.0f, 10.0f);
        rim_spot->SetPhotonCone(Vector3f(0.15f, 0.45f, 0.15f), 14.0f);
        scene->AddLights(rim_spot);

        // Tiny bright overhead jewelry pin-card so the crown facets catch sharp sparkle highlights
        auto pin_card = std::make_shared<Quad>(
            Vector3f(-0.45f, 5.5f, -2.6f),
            Vector3f(0.90f, 0.0f, 0.0f),
            Vector3f(0.0f, 0.0f, 0.90f),
            Transform(),
            EmissiveSurface(Vector3f(36.0f, 36.0f, 38.0f)));
        scene->Add(pin_card);
        auto pin_light = std::make_shared<QuadAreaLight>(pin_card);
        pin_light->SetCastsCaustics(false);
        scene->AddLights(pin_light);

        scene->BuildBVH();
        scene->BuildLightTable();
        return {std::move(camera), std::move(integrator), std::move(sampler), std::move(scene)};
    }

    RenderSetup PhysicalRainbow()
    {
        // Physically simulated 42-deg primary + 51-deg secondary rainbow (16:9):
        //  - 6,500 spherical water droplets (IOR = 1.333, water Abbe = 55.8, Cauchy dispersion)
        //    distributed across a thick rain curtain in front of the camera;
        //  - A bright finite-area sun disc (~2.2 deg) behind the camera illuminates the curtain;
        //    rays refracting into droplets, undergoing 1 internal reflection (42 deg primary)
        //    or 2 internal reflections (51 deg secondary), and exiting toward the sun form a
        //    100% physically emergent spectral rainbow arch with Alexander's dark band!
        CameraParams camParams = {
            16.0f / 9.0f,
            960,
            56.0f,
            Vector3f(0.0f, 0.0f, 0.0f),
            Vector3f(0.0f, 5.2f, 20.0f),
            Vector3f(0.0f, 1.0f, 0.0f),
            0.85f,
            100.0f,
            -1
        };
        auto camera = std::make_unique<Camera>();
        camera->Create(camParams);

        auto integrator = std::make_unique<Integrator>(camera->image_width, camera->image_height, Integrator::AllThreads, 12);
        auto sampler = std::make_unique<Sampler>(FilterType::GAUSSIAN);
        auto scene = std::make_unique<Scene>();

        // Dark stormy blue-grey sky backdrop so the emergent 42-deg primary + 51-deg secondary
        // spectral rainbow arches and Alexander's dark band stand out cleanly.
        scene->SetBackgroundColor(Vector3f(0.014f, 0.020f, 0.034f));

        // Pure dispersive water droplet material (exact water IOR = 1.333, Abbe = 55.8)
        OpenPBRParameters water;
        water.transmission_weight = 1.0f;
        water.specular_roughness = 0.0f;
        water.specular_ior = 1.333f;
        water.transmission_dispersion_scale = 1.0f;
        water.transmission_dispersion_abbe_number = 55.8f;
        auto droplet_mat = std::make_shared<OpenPBR>(water);

        // Dense mist of 36,000 tiny spherical raindrops covering the 16:9 frustum
        constexpr int kNumDroplets = 36000;
        for (int i = 0; i < kNumDroplets; ++i) {
            const uint32_t h1 = hash_pixel(i * 13 + 7, 101);
            const uint32_t h2 = hash_pixel(i * 29 + 19, 313);
            const uint32_t h3 = hash_pixel(i * 47 + 31, 709);
            const float u1 = float(h1 & 0xFFFFu) * (1.0f / 65536.0f);
            const float u2 = float(h2 & 0xFFFFu) * (1.0f / 65536.0f);
            const float u3 = float(h3 & 0xFFFFu) * (1.0f / 65536.0f);

            const float az = glm::radians(-50.0f + 100.0f * u1);
            const float el = glm::radians(-10.0f + 54.0f * u2);
            const float dist = 16.0f + 18.0f * u3;
            const Vector3f pos(dist * std::cos(el) * std::sin(az),
                               dist * std::sin(el),
                               dist * std::cos(el) * std::cos(az));
            const float radius = 0.048f + 0.018f * float((h1 >> 16) & 0xFFu) * (1.0f / 255.0f);
            scene->Add(std::make_shared<Sphere>(pos, radius, Transform(), droplet_mat));
        }

        // Blazing finite-area Sun disc behind the camera at elevation +12.7 deg (antisolar point at -12.7 deg ->
        // 42 deg primary rainbow apex at +29.3 deg, 51 deg secondary apex at +38.3 deg!).
        // Quad normal = cross(sun_up, sun_right) = +sun_fwd (facing into the rain curtain!).
        const Vector3f sun_center(0.0f, 18.0f, -80.0f);
        const Vector3f sun_fwd = glm::normalize(Vector3f(0.0f, 0.0f, 0.0f) - sun_center);
        const Vector3f sun_right = glm::normalize(glm::cross(sun_fwd, Vector3f(0.0f, 1.0f, 0.0f)));
        const Vector3f sun_up = glm::cross(sun_right, sun_fwd);
        const float sun_size = 7.2f;
        auto sun_quad = std::make_shared<Quad>(
            sun_center - 0.5f * sun_size * sun_right - 0.5f * sun_size * sun_up,
            sun_size * sun_up,
            sun_size * sun_right,
            Transform(),
            EmissiveSurface(Vector3f(14000.0f, 13400.0f, 12600.0f)));
        scene->Add(sun_quad);
        scene->AddLights(std::make_shared<QuadAreaLight>(sun_quad));

        scene->BuildBVH();
        scene->BuildLightTable();
        return {std::move(camera), std::move(integrator), std::move(sampler), std::move(scene)};
    }

    RenderSetup TyndallGodrays()
    {
        // Volumetric Tyndall morning sunlight slicing through real 3D Venetian blinds in the
        // Breakfast Room (Morgan McGuire Archive / Wig42, CC-BY) into subtle indoor dust/mist (16:9).
        // Camera looks along -Z toward the marble dining table, chairs, ceramic cups, pendant lamps,
        // and wall artwork while the 3D Venetian-blind window wall sits on the left/right (X = +5.2).
        CameraParams camParams = {
            16.0f / 9.0f,
            960,
            40.0f,
            Vector3f(-2.35f, 1.90f, 6.85f),
            Vector3f(0.45f, 1.80f, -1.60f),
            Vector3f(0.0f, 1.0f, 0.0f),
            0.06f,
            8.90f,
            0 // Camera sits inside the sunlit dust/mist medium (medium_id = 0)
        };
        auto camera = std::make_unique<Camera>();
        camera->Create(camParams);

        auto integrator = std::make_unique<Integrator>(camera->image_width, camera->image_height, Integrator::AllThreads, 14);
        auto sampler = std::make_unique<Sampler>(FilterType::GAUSSIAN);
        auto scene = std::make_unique<Scene>();

        // Subtle cool sky fill outside the blinds (low intensity so golden Tyndall beams dominate)
        const auto& fm = FileManager::Instance();
        scene->AddEnvLight(std::make_shared<InfiniteAreaLight>(
            std::make_shared<HDRTexture>(fm.getEnvBGPath("spaichingen_hill_4k.hdr")), 0.06f));

        // Forward-scattering morning dust/mist filling the room (medium_id = 0)
        auto mist = std::make_shared<HomogeneousMedium>(
            Vector3f(0.028f, 0.026f, 0.023f),
            Vector3f(0.002f, 0.002f, 0.003f),
            std::make_shared<HenyeyGreensteinPhase>(0.78f),
            1.0f);
        scene->AddMedium(mist);

        // Load real 3D Breakfast Room interior (marble table, chairs, ceramics, artwork, 3D blinds)
        auto room_data = LoadOBJ(fm.getModelPath("breakfast_room/breakfast_room.obj"));
        auto artwork_img = std::make_shared<ImageTexture>(fm.getModelPath("breakfast_room/picture3.jpg"));
        MeshMaterialBindings bindings;
        std::vector<bool> used(room_data.slots.size(), false);
        for (size_t slot : room_data.material_slots) used[slot] = true;
        for (size_t i = 0; i < room_data.slots.size(); ++i) {
            if (!used[i]) continue;
            const auto& slot = room_data.slots[i];
            std::shared_ptr<Texture> color = std::make_shared<SolidTexture>(slot.diffuse_color);
            if (!slot.diffuse_texture_path.empty()) {
                auto image = std::make_shared<ImageTexture>(slot.diffuse_texture_path);
                if (image->IsLoaded())
                    color = std::make_shared<ScaledTexture>(image, slot.diffuse_color);
            }
            OpenPBRParameters surface;
            surface.base_color = {Vector3f(1.0f), color};
            if (slot.name.find("Artwork") != std::string::npos && artwork_img->IsLoaded()) {
                surface.base_color = {Vector3f(0.85f), artwork_img};
                surface.specular_roughness = 0.25f;
            } else if (slot.name.find("Chrome") != std::string::npos) {
                surface.base_color = Vector3f(0.86f, 0.87f, 0.90f);
                surface.base_metalness = 1.0f;
                surface.specular_roughness = 0.06f;
            } else if (slot.name.find("Gold") != std::string::npos) {
                surface.base_color = Vector3f(0.96f, 0.76f, 0.34f);
                surface.base_metalness = 1.0f;
                surface.specular_roughness = 0.14f;
            } else if (slot.name.find("Frosted_Glass") != std::string::npos) {
                surface.transmission_weight = 0.85f;
                surface.specular_roughness = 0.22f;
                surface.specular_ior = 1.50f;
            } else if (slot.name.find("White_Marble") != std::string::npos) {
                surface.base_color = {Vector3f(0.72f), color};
                surface.specular_roughness = 0.12f;
                surface.coat_weight = 0.8f;
                surface.coat_roughness = 0.06f;
            } else if (slot.name.find("Ceramic") != std::string::npos) {
                surface.base_color = {Vector3f(0.78f), color};
                surface.specular_roughness = 0.10f;
                surface.coat_weight = 1.0f;
                surface.coat_roughness = 0.05f;
            } else if (slot.name.find("Floor_Tiles") != std::string::npos) {
                surface.base_color = {Vector3f(0.45f), color};
                surface.specular_roughness = 0.24f;
            } else if (slot.name.find("Paint___White_Matt") != std::string::npos) {
                // Moody dark architectural plaster walls so golden Tyndall shafts blaze in contrast
                surface.base_color = Vector3f(0.11f, 0.12f, 0.13f);
                surface.base_diffuse_roughness = 0.85f;
                surface.specular_weight = 0.12f;
                surface.specular_roughness = 0.68f;
            } else if (slot.name.find("Black") != std::string::npos) {
                surface.base_color = Vector3f(0.04f, 0.04f, 0.05f);
                surface.specular_roughness = 0.32f;
            } else {
                surface.base_color = {Vector3f(0.72f), color};
                surface.specular_roughness = 0.35f;
            }
            bindings.overrides[slot.name] = std::make_shared<OpenPBR>(surface);
        }
        scene->Add(std::make_shared<Mesh>(std::move(room_data), bindings));

        // Seal the exterior wall above the Venetian-blind window header (Y >= 6.80) so no stray
        // sunlight leaks over the top of the room mesh and creates a stray header shadow bar.
        auto seal_mat = DiffuseSurface(Vector3f(0.05f));
        scene->Add(std::make_shared<Box>(
            Vector3f(5.55f, 9.40f, 2.50f),
            Vector3f(0.40f, 5.20f, 18.0f),
            Transform(),
            seal_mat));

        // High-angle (~37 deg) golden morning Sun SpotLight so the shadow plane passing through
        // the camera lens lies above the top of the window (Y > 6.86), preventing any single blind
        // slat from being viewed edge-on as an isolated dark line through the mist!
        const Vector3f sun_pos(14.0f, 13.2f, -0.3f);
        auto sun_spot = std::make_shared<SpotLight>(
            sun_pos, Vector3f(-0.5f, 1.0f, -1.0f),
            Vector3f(24000.0f, 18200.0f, 11000.0f), 28.0f, 9.0f);
        sun_spot->SetCastsCaustics(false);
        scene->AddLights(sun_spot);

        scene->BuildBVH();
        scene->BuildLightTable();
        return {std::move(camera), std::move(integrator), std::move(sampler), std::move(scene)};
    }
}
