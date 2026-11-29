// Pass a nonblack HDR environment map as argv[1].
#include "../src/Core/Integrator.hpp"
#include "../src/Core/OpenPBR.hpp"
#include "../src/Core/Shape.hpp"
#include "../src/Core/Light.hpp"
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    Scene world;
    auto hdr = std::make_shared<HDRTexture>(argv[1]);
    world.AddEnvLight(std::make_shared<InfiniteAreaLight>(hdr, 1.0f));
    OpenPBRParameters emitter;
    emitter.geometry_thin_walled = true;
    emitter.base_weight = emitter.specular_weight = 0.0f;
    emitter.emission_color = Vector3f(2);
    emitter.emission_luminance = 1.0f;
    world.Add(std::make_shared<Sphere>(Vector3f(0), 10.0f, Transform(), std::make_shared<OpenPBR>(emitter)));
    OpenPBRParameters diffuse;
    diffuse.specular_weight = 0.0f;
    diffuse.base_color = Vector3f(0.7f);
    world.Add(std::make_shared<Quad>(Vector3f(-1,-1,0), Vector3f(2,0,0), Vector3f(0,2,0),
                                     Transform(), std::make_shared<OpenPBR>(diffuse)));
    world.BuildBVH();
    world.BuildLightTable();
    Integrator integrator(1, 1);
    Sampler sampler(FilterType::UNIFORM);
    const Ray ray(Vector3f(0,0,1), Vector3f(0,0,-1));
    Vector3d sum(0);
    constexpr int samples = 4096;
    for (int i = 0; i < samples; ++i) {
        sampler.SetCurrentSample(i);
        sum += Vector3d(integrator.VolumeIntegrator(ray, 2, world, sampler, -1));
    }
    // The shell fills the entire reflection hemisphere. L_o = albedo * L_e.
    const auto mean = sum / double(samples);
    std::cout << "reflected RGB: " << mean.x << ' ' << mean.y << ' ' << mean.z << " (expected 1.4)\n";
    return glm::compMax(glm::abs(mean - Vector3d(1.4))) < 1e-4 ? 0 : 1;
}
