/*
    Created by Yinghao He on 2025-05-18
*/
#include "Scene.hpp"
#include "Shape.hpp"
#include "Embree.hpp"
#include "Light.hpp"
#include "Sampler.hpp"
#include <queue>

namespace {

struct LightCategoryProbabilities {
    float finite;
    float environment;
};

LightCategoryProbabilities GetLightCategoryProbabilities(bool has_finite_lights,
                                                         bool has_environment_light)
{
    if (has_finite_lights && has_environment_light) {
        return {0.5f, 0.5f};
    }
    if (has_finite_lights) {
        return {1.0f, 0.0f};
    }
    if (has_environment_light) {
        return {0.0f, 1.0f};
    }
    return {0.0f, 0.0f};
}

} // namespace


AliasTable1D::AliasTable1D(const std::vector<float>& distrib) {
	std::queue<Element> greater, lesser;

	sumDistrib = 0.0f;
	for (auto i : distrib) {
		sumDistrib += i;
	}

	for (int i = 0; i < distrib.size(); i++) {
		float scaledPdf = distrib[i] * distrib.size();
		(scaledPdf >= sumDistrib ? greater : lesser).push(Element(i, scaledPdf));
	}

	table.resize(distrib.size(), Element(-1, 0.0f));

	while (!greater.empty() && !lesser.empty()) {
		auto [l, pl] = lesser.front();
		lesser.pop();
		auto [g, pg] = greater.front();
		greater.pop();

		table[l] = Element(g, pl);

		pg += pl - sumDistrib;
		(pg < sumDistrib ? lesser : greater).push(Element(g, pg));
	}

	while (!greater.empty()) {
		auto [g, pg] = greater.front();
		greater.pop();
		table[g] = Element(g, pg);
	}

	while (!lesser.empty()) {
		auto [l, pl] = lesser.front();
		lesser.pop();
		table[l] = Element(l, pl);
	}
}

int AliasTable1D::Sample(const Vector2f& sample) const {
	if (table.empty() || sumDistrib <= 0.0f) {
		return -1;
	}

	int rx = sample.x * table.size();
	if (rx == table.size()) {
		rx--;
	}
	float ry = sample.y;

	return (ry <= table[rx].second / sumDistrib) ? rx : table[rx].first;
}

AliasTable2D::AliasTable2D(const std::vector<float>& source_weights, int w, int h) : width(w), height(h)
{
    if (width <= 0 || height <= 0 || source_weights.size() != static_cast<size_t>(width * height)) {
        width = 0;
        height = 0;
        return;
    }

    weights = source_weights;
    rows.resize(height);
    std::vector<float> row_sums(height);
    
    for (int y = 0; y < height; y++) {
        std::vector<float> row_weights(width);
        for (int x = 0; x < width; x++) {
            row_weights[x] = weights[y * width + x];
        }
        rows[y] = AliasTable1D(row_weights);
        row_sums[y] = rows[y].Sum();
    }
    
    marginal = AliasTable1D(row_sums);
    total_sum = marginal.Sum();
}

Vector2i AliasTable2D::Sample(const Vector2f &sample, Vector2f &marginal_sample) const
{
    int y = marginal.Sample(Vector2f(sample.y, marginal_sample.y));
    if (y < 0 || y >= rows.size()) {
        return Vector2i(-1);
    }

    int x = rows[y].Sample(Vector2f(sample.x, marginal_sample.x));
    if (x < 0 || x >= width) {
        return Vector2i(-1);
    }

    return Vector2i(x, y);
}

float AliasTable2D::Pdf(int x, int y) const
{
    if (x < 0 || x >= width || y < 0 || y >= height || total_sum <= 0.0f)
        return 0.0f;

    return weights[y * width + x] * width * height / total_sum;
}

void Scene::Clean()
{
    ReleaseEmbree();
    hit_objects.clear();
    lights.clear();
    media.clear();
    environment_light.reset();
    background_color = Vector3f(0.05f);
    lightTable = AliasTable1D();
    causticLightTable = AliasTable1D();
    light_power.clear();
    caustic_light_power.clear();
    light_shapes.clear();
    environment_power = 0.0f;
}

void Scene::Add(std::shared_ptr<Hittable> object)
{
    hit_objects.push_back(object);
}

void Scene::AddLights(std::shared_ptr<Light> light)
{
    lights.push_back(light);
    auto shape = light->GetShape();
    if (shape) 
        hit_objects.push_back(shape);
}

void Scene::AddMedium(std::shared_ptr<Medium> medium)
{
    media.push_back(medium);
}

void Scene::AddEnvLight(std::shared_ptr<InfiniteAreaLight> env_light)
{
    environment_light = env_light;
}

const std::vector<std::shared_ptr<Hittable>> Scene::GetObjects() const
{
    return hit_objects;        
}

const std::vector<std::shared_ptr<Light>> &Scene::GetLights() const
{
    return lights;
}

const std::shared_ptr<Medium>& Scene::GetMedium(int medium_id) const
{
    static const std::shared_ptr<Medium> vacuum;
    if (medium_id >= 0 && medium_id < media.size())
        return media[medium_id];
    return vacuum;
}

namespace {

// Query contexts extend Embree's context; callbacks recover them by casting.
struct IntersectContext {
    RTCRayQueryContext base;
    Hit_Payload user_hit;                       // payload of the accepted user-geometry hit
    unsigned int user_geometry = RTC_INVALID_GEOMETRY_ID;
};

struct OcclusionContext {
    RTCRayQueryContext base;
    const Hittable* ignore = nullptr;
};

Ray RayFromEmbree(const RTCRay& ray)
{
    return Ray(Vector3f(ray.org_x, ray.org_y, ray.org_z), Vector3f(ray.dir_x, ray.dir_y, ray.dir_z));
}

RTCRay EmbreeRay(const Ray& r, Vector2f t_interval)
{
    RTCRay ray{};
    ray.org_x = r.origin().x;
    ray.org_y = r.origin().y;
    ray.org_z = r.origin().z;
    ray.dir_x = r.direction().x;
    ray.dir_y = r.direction().y;
    ray.dir_z = r.direction().z;
    ray.tnear = t_interval.x;
    ray.tfar = t_interval.y;
    ray.mask = 0xFFFFFFFF;
    return ray;
}

void UserBounds(const RTCBoundsFunctionArguments* args)
{
    const AABB box = static_cast<const Hittable*>(args->geometryUserPtr)->getBoundingBox();
    args->bounds_o->lower_x = box.min().x;
    args->bounds_o->lower_y = box.min().y;
    args->bounds_o->lower_z = box.min().z;
    args->bounds_o->upper_x = box.max().x;
    args->bounds_o->upper_y = box.max().y;
    args->bounds_o->upper_z = box.max().z;
}

// Analytic shapes keep their own isHit; Embree only orders the candidates.
void UserIntersect(const RTCIntersectFunctionNArguments* args)
{
    if (args->N != 1 || !args->valid[0]) return;
    auto* context = reinterpret_cast<IntersectContext*>(args->context);
    auto* rayhit = reinterpret_cast<RTCRayHit*>(args->rayhit);
    Hit_Payload hit;
    const auto* object = static_cast<const Hittable*>(args->geometryUserPtr);
    if (!object->isHit(RayFromEmbree(rayhit->ray), Vector2f(rayhit->ray.tnear, rayhit->ray.tfar), hit))
        return;
    rayhit->ray.tfar = hit.t;
    rayhit->hit.Ng_x = hit.geometric_normal.x;
    rayhit->hit.Ng_y = hit.geometric_normal.y;
    rayhit->hit.Ng_z = hit.geometric_normal.z;
    rayhit->hit.u = hit.uv.x;
    rayhit->hit.v = hit.uv.y;
    rayhit->hit.primID = args->primID;
    rayhit->hit.geomID = args->geomID;
    rayhit->hit.instID[0] = args->context->instID[0];
    context->user_hit = hit;
    context->user_geometry = args->geomID;
}

void UserOccluded(const RTCOccludedFunctionNArguments* args)
{
    if (args->N != 1 || !args->valid[0]) return;
    const auto* context = reinterpret_cast<const OcclusionContext*>(args->context);
    const auto* object = static_cast<const Hittable*>(args->geometryUserPtr);
    if (object == context->ignore) return;
    auto* ray = reinterpret_cast<RTCRay*>(args->ray);
    Hit_Payload hit;
    if (object->isHit(RayFromEmbree(*ray), Vector2f(ray->tnear, ray->tfar), hit))
        ray->tfar = -Infinity;
}

} // namespace

void Scene::ReleaseEmbree()
{
    if (embree_scene) rtcReleaseScene(embree_scene);
    if (embree_device) rtcReleaseDevice(embree_device);
    embree_scene = nullptr;
    embree_device = nullptr;
    geometry_objects.clear();
    geometry_meshes.clear();
    only_opaque_surfaces = false;
}

void Scene::BuildBVH()
{
    ReleaseEmbree();
    embree_device = AcquireEmbreeDevice();
    embree_scene = rtcNewScene(embree_device);
    if (!embree_scene) throw std::runtime_error("Failed to create the Embree scene");
    only_opaque_surfaces = true;

    for (const auto& object : hit_objects) {
        RTCGeometry geometry;
        const Mesh* mesh = dynamic_cast<const Mesh*>(object.get());
        if (mesh) {
            // The same committed triangle geometry, attached to this scene too.
            geometry = mesh->GetEmbreeGeometry();
            rtcRetainGeometry(geometry);
        } else {
            geometry = rtcNewGeometry(embree_device, RTC_GEOMETRY_TYPE_USER);
            rtcSetGeometryUserPrimitiveCount(geometry, 1);
            rtcSetGeometryUserData(geometry, object.get());
            rtcSetGeometryBoundsFunction(geometry, UserBounds, nullptr);
            rtcSetGeometryIntersectFunction(geometry, UserIntersect);
            rtcSetGeometryOccludedFunction(geometry, UserOccluded);
        }
        if (!mesh) rtcCommitGeometry(geometry);
        const unsigned int id = rtcAttachGeometry(embree_scene, geometry);
        rtcReleaseGeometry(geometry);
        if (geometry_objects.size() <= id) {
            geometry_objects.resize(id + 1, nullptr);
            geometry_meshes.resize(id + 1, nullptr);
        }
        geometry_objects[id] = object.get();
        geometry_meshes[id] = mesh;
        only_opaque_surfaces = only_opaque_surfaces && !object->HasNonOpaqueSurfaces();
    }
    rtcCommitScene(embree_scene);
    if (rtcGetDeviceError(embree_device) != RTC_ERROR_NONE)
        throw std::runtime_error("Failed to build the Embree scene");
}

void Scene::SetBackgroundColor(const Vector3f& rgb)
{
    background_color = glm::max(rgb, Vector3f(0.0f));
    if (glm::compMax(background_color) > 0.0f) {
        background_spec = RGBIlluminantSpectrum(background_color);
        background_spec_ready = true;
    } else {
        background_spec = RGBIlluminantSpectrum{};
        background_spec_ready = true;
    }
}

void Scene::BuildLightTable()
{
    if (!background_spec_ready)
        SetBackgroundColor(background_color);
    lightTable = AliasTable1D();
    environment_power = environment_light ? environment_light->GetPower() : 0.0f;
    light_power.resize(lights.size());
    caustic_light_power.resize(lights.size());
    light_shapes.resize(lights.size());
    light_shape_to_index.clear();
    light_shape_to_index.reserve(lights.size());
    unique_light_shapes = true;
    for (size_t i = 0; i < lights.size(); i++) {
        light_power[i] = lights[i]->GetPower();
        caustic_light_power[i] = lights[i]->CastsCaustics() ? light_power[i] : 0.0f;
        light_shapes[i] = lights[i]->GetShape().get();
        if (light_shapes[i]) {
            if (!light_shape_to_index.emplace(light_shapes[i], i).second)
                unique_light_shapes = false;
        }
    }
    if (!lights.empty()) {
        lightTable = AliasTable1D(light_power);
        causticLightTable = AliasTable1D(caustic_light_power);
    }
}

bool Scene::isHit(const Ray &r, Vector2f t_interval, Hit_Payload &rec) const
{
    if (embree_scene) {
        IntersectContext context;
        rtcInitRayQueryContext(&context.base);
        RTCIntersectArguments args;
        rtcInitIntersectArguments(&args);
        args.context = &context.base;

        RTCRayHit rayhit{};
        rayhit.ray = EmbreeRay(r, t_interval);
        rayhit.hit.geomID = RTC_INVALID_GEOMETRY_ID;
        rayhit.hit.instID[0] = RTC_INVALID_GEOMETRY_ID;
        rtcIntersect1(embree_scene, &rayhit, &args);
        if (rayhit.hit.geomID == RTC_INVALID_GEOMETRY_ID)
            return false;

        const unsigned int top = rayhit.hit.geomID;
        if (const Mesh* mesh = geometry_meshes[top]) {
            mesh->FillHit(r, rayhit.ray.tfar, rayhit.hit.primID, rayhit.hit.u, rayhit.hit.v,
                          Vector3f(rayhit.hit.Ng_x, rayhit.hit.Ng_y, rayhit.hit.Ng_z), rec);
        } else if (context.user_geometry == top) {
            rec = context.user_hit; // the last accepted user hit is the closest one
        } else {
            return geometry_objects[top]->isHit(r, t_interval, rec); // not expected; stay correct
        }
        return true;
    }
    
    Hit_Payload temp_rec;
    bool isHit = false;
    auto closest_t = t_interval.y;

    for (const auto &object:hit_objects) {
        if (object->isHit(r, Vector2f(t_interval.x, closest_t), temp_rec))
        {
            isHit = true;
            closest_t = temp_rec.t;
            rec = temp_rec;
        }
    }

    return isHit;
}

bool Scene::Occluded(const Ray &r, Vector2f t_interval, const Hittable* ignore) const
{
    OcclusionContext context;
    rtcInitRayQueryContext(&context.base);
    context.ignore = ignore;
    RTCOccludedArguments args;
    rtcInitOccludedArguments(&args);
    args.context = &context.base;
    RTCRay ray = EmbreeRay(r, t_interval);
    rtcOccluded1(embree_scene, &ray, &args);
    return ray.tfar < 0.0f;
}

AABB Scene::getBoundingBox() const
{
    if (hit_objects.empty()) return AABB();

    AABB output_box = hit_objects[0]->getBoundingBox();
    for (size_t i = 1; i < hit_objects.size(); i++) {
        output_box = calculateSurroundingBox(output_box, hit_objects[i]->getBoundingBox());
    }
    return output_box;
}

SampledSpectrum Scene::SampleLights(const Ray& r_in, const Hit_Payload& rec, const SampledWavelengths& lambda,
                                    Vector3f& light_direction, float& light_distance, float& pdf, bool& is_delta_light,
                                    Sampler& sampler, const Hittable*& sampled_light_shape) const
{
    sampled_light_shape = nullptr;
    light_distance = Infinity;
    is_delta_light = false;
    const bool has_finite_lights = !lights.empty() && lightTable.Sum() > 0.0f;
    const bool has_environment_light = environment_light && environment_power > 0.0f;
    const LightCategoryProbabilities category_probabilities =
        GetLightCategoryProbabilities(has_finite_lights, has_environment_light);

    if (!has_finite_lights && !has_environment_light) {
        pdf = 0.0f;
        return SampledSpectrum(0.0f);
    }

    if (sampler.random_float() < category_probabilities.environment) {
        SampledSpectrum radiance = environment_light->Sample(r_in, rec, lambda, light_direction, light_distance, pdf, sampler);
        pdf *= category_probabilities.environment;
        return radiance;
    } else if (has_finite_lights) {
        int index = lightTable.Sample(sampler.get_2d_sample());
        if (index < 0 || index >= lights.size()) {
            pdf = 0.0f;
            return SampledSpectrum(0.0f);
        }
        const Light& light = *lights[index];
        sampled_light_shape = light_shapes[index];
        is_delta_light = light.IsDeltaLight();

        float light_pdf = 0.0f;
        SampledSpectrum radiance = light.Sample(r_in, rec, lambda, light_direction, light_distance, light_pdf, sampler);

        float light_selection_pdf = light_power[index] / lightTable.Sum();
        pdf = light_pdf * light_selection_pdf * category_probabilities.finite;

        return radiance;
    }

    pdf = 0.0f;
    return SampledSpectrum(0.0f);
}

const Light* Scene::SampleCausticLight(Sampler& sampler, float& selection_pdf) const
{
    selection_pdf = 0.0f;
    if (lights.empty() || causticLightTable.Sum() <= 0.0f)
        return nullptr;
    const int index = causticLightTable.Sample(sampler.get_2d_sample());
    if (index < 0 || index >= static_cast<int>(lights.size()) || !(caustic_light_power[index] > 0.0f))
        return nullptr;
    selection_pdf = caustic_light_power[index] / causticLightTable.Sum();
    return lights[index].get();
}

SampledSpectrum Scene::EvaluateLights(const Ray &light_ray, const Hit_Payload &light_rec, const SampledWavelengths &lambda, float &pdf) const
{
    const bool has_finite_lights = !lights.empty() && lightTable.Sum() > 0.0f;
    const bool has_environment_light = environment_light && environment_power > 0.0f;
    const LightCategoryProbabilities category_probabilities =
        GetLightCategoryProbabilities(has_finite_lights, has_environment_light);

    if (!has_finite_lights && !has_environment_light) {
        pdf = 0.0f;
        return SampledSpectrum(0.0f);
    }

    SampledSpectrum radiance(0.0f);
    pdf = 0.0f;

    if (has_finite_lights) {
        if (unique_light_shapes) {
            const auto it = light_shape_to_index.find(light_rec.hit_object);
            if (it != light_shape_to_index.end()) {
                const size_t i = it->second;
                float light_pdf = 0.0f;
                SampledSpectrum light_radiance = lights[i]->Evaluate(light_ray, light_rec, lambda, light_pdf);
                if (light_pdf > 0.0f) {
                    const float light_prob = light_power[i] / lightTable.Sum();
                    pdf = light_pdf * light_prob * category_probabilities.finite;
                    return light_radiance;
                }
            }
            return radiance;
        }
        for (size_t i = 0; i < lights.size(); i++) {
            if (light_shapes[i] != light_rec.hit_object) {
                continue;
            }
            float light_pdf = 0.0f;

            SampledSpectrum light_radiance = lights[i]->Evaluate(light_ray, light_rec, lambda, light_pdf);

            if (light_pdf > 0.0f) {
                float light_prob = light_power[i] / lightTable.Sum();

                light_pdf *= light_prob * category_probabilities.finite;
                radiance = light_radiance;
                pdf = light_pdf;
                return radiance;
            }
        }
    }

    // A ray ending on geometry can only compete with a sampler for that emitter.
    // Environment sampling competes on escape, handled by EvaluateEnvLight.
    return radiance;
}

EnvLightEval Scene::EvaluateEnvLightFull(const Ray &ray, const SampledWavelengths &lambda, bool need_pdf, bool need_rgb) const
{
    EnvLightEval out;
    if (environment_light) {
        const bool has_finite_lights = !lights.empty() && lightTable.Sum() > 0.0f;
        const bool has_environment_light = environment_power > 0.0f;
        const LightCategoryProbabilities category_probabilities =
            GetLightCategoryProbabilities(has_finite_lights, has_environment_light);
        out.radiance = environment_light->EvaluateFull(ray, lambda, need_pdf, need_rgb ? &out.rgb : nullptr, out.pdf);
        if (need_pdf)
            out.pdf *= category_probabilities.environment;
        return out;
    }
    if (need_rgb)
        out.rgb = background_color;
    if (glm::compMax(background_color) <= 0.0f)
        return out;
    out.radiance = background_spec_ready ? background_spec.Sample(lambda)
                                         : RGBIlluminantSpectrum(background_color).Sample(lambda);
    return out;
}

SampledSpectrum Scene::SampleEnvLight(const Ray &ray, const SampledWavelengths &lambda) const
{
    return EvaluateEnvLightFull(ray, lambda, false, false).radiance;
}

SampledSpectrum Scene::EvaluateEnvLight(const Ray &ray, const SampledWavelengths &lambda, float &pdf) const
{
    const EnvLightEval eval = EvaluateEnvLightFull(ray, lambda, true, false);
    pdf = eval.pdf;
    return eval.radiance;
}

Vector3f Scene::SampleEnvLightRGB(const Ray &ray) const
{
    if (environment_light)
        return environment_light->EvaluateRGB(ray);
    return background_color;
}

// Update the medium ID
int Scene::UpdateMediumId(const Ray &, const Hit_Payload &hit, int current_medium_id) const
{
    if (hit.interior_medium_id != hit.exterior_medium_id) {
        // Medium Boundary Transition
        return hit.front_face ? hit.interior_medium_id : hit.exterior_medium_id;
    }
    // No media conversion
    return current_medium_id;
}
