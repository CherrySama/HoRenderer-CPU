// Standalone: link with Medium.cpp, AABB.cpp, Sampler.cpp and Filter.cpp.
#include "../src/Core/Medium.hpp"
#include "../src/Core/Ray.hpp"
#include "../src/Core/Sampler.hpp"

int main() {
    const Ray ray(Vector3f(1, 2, 3), glm::normalize(Vector3f(1, -2, 3)));
    const HomogeneousMedium absorber(Vector3f(0), Vector3f(0, 0.5f, 2), nullptr);
    Sampler sampler(FilterType::UNIFORM), control(FilterType::UNIFORM);
    for (int i = 0; i < 16; ++i) {
        sampler.SetCurrentSample(i);
        control.SetCurrentSample(i);
        for (float d : {0.0f, 0.25f, 3.0f, Infinity}) {
            const auto sample = absorber.Sample(ray, d, sampler);
            const Vector3f expected(1, std::exp(-0.5f * d), std::exp(-2.0f * d));
            if (sample.scattered || sample.t != d || sample.position != ray.at(d) ||
                sample.weight != expected || sampler.random_float() != control.random_float()) {
                std::cerr << "Absorption mismatch at distance " << d << ", sample " << i << '\n';
                return 1;
            }
        }
    }

    const HomogeneousMedium vacuum(Vector3f(0), Vector3f(0), nullptr);
    const auto empty = vacuum.Sample(ray, 2, sampler);
    if (empty.scattered || empty.t != Infinity || empty.position != Vector3f(0) ||
        empty.weight != Vector3f(1) || sampler.random_float() != control.random_float()) {
        std::cerr << "Vacuum escape changed\n";
        return 1;
    }

    const HomogeneousMedium scatterer(Vector3f(1), Vector3f(0), nullptr);
    const auto collision = scatterer.Sample(ray, Infinity, sampler);
    if (!collision.scattered || !std::isfinite(collision.t) ||
        glm::length(collision.weight - Vector3f(1)) > 1e-6f) {
        std::cerr << "Scattering mismatch\n";
        return 1;
    }
    std::cout << "Homogeneous absorption regression passed\n";
}
