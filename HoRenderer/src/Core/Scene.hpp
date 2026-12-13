/*
    Created by Yinghao He on 2025-05-18
*/
#pragma once

#include "Util.hpp"
#include "Hittable.hpp"
#include <unordered_map>

class Light;
class InfiniteAreaLight;

struct EnvLightEval {
    SampledSpectrum radiance{0.0f};
    Vector3f rgb{0.0f};
    float pdf = 0.0f;
};


class AliasTable1D {
public:
	AliasTable1D() = default;
	AliasTable1D(const std::vector<float>& distrib);

	int Sample(const Vector2f& sample) const;
	inline float Sum() const { return sumDistrib; }
	inline std::vector<std::pair<int, float>> GetTable() const { return table; }

private:
    typedef std::pair<int, float> Element;
    std::vector<Element> table;
    float sumDistrib = 0.0f;
};

class AliasTable2D {
public:
    AliasTable2D() = default;
    AliasTable2D(const std::vector<float>& weights, int width, int height);
    
    Vector2i Sample(const Vector2f& sample, Vector2f& marginal_sample) const;
    float Pdf(int x, int y) const;
    float Sum() const { return total_sum; }

private:
    int width = 0;
    int height = 0;
    float total_sum = 0.0f;
    std::vector<float> weights;
    std::vector<AliasTable1D> rows;  
    AliasTable1D marginal;           
};

//  A class that stores a list of class Hittable
class Scene : public Hittable {
public:
    Scene() {}
    Scene(std::shared_ptr<Hittable> object) { Add(std::move(object)); }
    ~Scene() { Clean(); }
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;

    void Clean();
    void Add(std::shared_ptr<Hittable> object);
    void AddLights(std::shared_ptr<Light> light);
    void AddMedium(std::shared_ptr<Medium> medium);
    void AddEnvLight(std::shared_ptr<InfiniteAreaLight> env_light);
    void SetBackgroundColor(const Vector3f& rgb);
    const std::vector<std::shared_ptr<Hittable>> GetObjects() const;
    const std::vector<std::shared_ptr<Light>> &GetLights() const;
    const std::shared_ptr<Medium>& GetMedium(int medium_id) const;

    // Builds the scene-level Embree acceleration structure: meshes are
    // shared, analytic shapes become user geometry. Call after adding objects.
    void BuildBVH();
    // Caches light powers and shapes for sampling; call after all lights are added.
    void BuildLightTable();
    bool isHit(const Ray &r, Vector2f t_interval, Hit_Payload &rec) const override;
    // Any-hit query on (t_interval.x, t_interval.y]; `ignore` is skipped (e.g. the target light).
    bool Occluded(const Ray &r, Vector2f t_interval, const Hittable* ignore = nullptr) const;
    // True if every surface is opaque to shadow rays (no cutouts, no material-free
    // medium boundaries), so shadow rays outside media reduce to an occlusion test.
    bool HasOnlyOpaqueSurfaces() const { return embree_scene && only_opaque_surfaces; }
    AABB getBoundingBox() const override;

    SampledSpectrum SampleLights(const Ray &r_in, const Hit_Payload &rec, const SampledWavelengths &lambda,
                                 Vector3f &light_direction, float &light_distance, float &pdf, bool &is_delta_light,
                                 Sampler &sampler, const Hittable*& sampled_light_shape) const;
    const Light* SampleCausticLight(Sampler &sampler, float &selection_pdf) const;
    SampledSpectrum EvaluateLights(const Ray &light_ray, const Hit_Payload &light_rec, const SampledWavelengths &lambda, float &pdf) const;
    SampledSpectrum SampleEnvLight(const Ray &ray, const SampledWavelengths &lambda) const;
    SampledSpectrum EvaluateEnvLight(const Ray &ray, const SampledWavelengths &lambda, float &pdf) const;
    EnvLightEval EvaluateEnvLightFull(const Ray &ray, const SampledWavelengths &lambda, bool need_pdf, bool need_rgb) const;
    Vector3f SampleEnvLightRGB(const Ray &ray) const;

    // Media Management
    int UpdateMediumId(const Ray &ray, const Hit_Payload &hit, int current_medium_id) const;
    
private:
    void ReleaseEmbree();

    std::vector<std::shared_ptr<Hittable>> hit_objects;
    // Scene-level Embree scene; geometry IDs index the tables below.
    RTCDevice embree_device = nullptr;
    RTCScene embree_scene = nullptr;
    std::vector<const Hittable*> geometry_objects;
    std::vector<const Mesh*> geometry_meshes; // null for user geometry
    bool only_opaque_surfaces = false;
    std::vector<std::shared_ptr<Light>> lights;
    std::vector<std::shared_ptr<Medium>> media;
    std::shared_ptr<InfiniteAreaLight> environment_light = nullptr;
    AliasTable1D lightTable;
    AliasTable1D causticLightTable;
    // Per-light selection data cached by BuildLightTable (GetPower is expensive).
    std::vector<float> light_power;
    std::vector<float> caustic_light_power;
    std::vector<const Hittable*> light_shapes;
    std::unordered_map<const Hittable*, size_t> light_shape_to_index;
    bool unique_light_shapes = true;
    float environment_power = 0.0f;
    Vector3f background_color{0.05f};
    RGBIlluminantSpectrum background_spec{};
    bool background_spec_ready = false;
};
