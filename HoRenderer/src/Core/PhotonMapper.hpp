/*
    Spectral Caustic Photon Mapper & Volumetric Photon Beams (pbrt-v4 SPPM + Jarosz et al. 2011)
*/
#pragma once

#include "Util.hpp"
#include "Ray.hpp"
#include "Scene.hpp"
#include "Spectrum.hpp"

struct CausticConfig {
    bool enabled = false;
    int photons_per_iteration = 80000;
    int max_beams_per_iteration = 20000;
    float surface_radius = 2.0f;
    float beam_radius = 1.5f;
    float radius_alpha = 0.67f;
    int max_photon_bounces = 16;
    int default_medium_id = -1;
    bool enable_surface_caustics = true;
    bool enable_volume_beams = false;
};

struct SurfacePhoton {
    Vector3f position{0.0f};
    Vector3f wi{0.0f};     // unit direction from hit point toward incoming photon origin
    Vector3f normal{0.0f}; // face-forward geometric normal at hit
    SampledWavelengths lambda;
    SampledSpectrum flux{0.0f}; // divided by photons_per_iteration
};

// Cache-line packed volumetric photon beam: precomputes linear-sRGB scattered power
// and effective extinction during BuildIteration so ray queries run with zero virtual calls.
struct alignas(64) PhotonBeam {
    Vector3f p0{0.0f};
    float length = 0.0f;
    Vector3f dir{0.0f};
    int medium_id = -1;
    Vector3f scatter_power_rgb{0.0f}; // LinearSRGB((flux * sigma_s).ToXYZ(lambda))
    float sigma_t_eff = 0.0f;         // ActiveAverage(sigma_t) at beam wavelengths
};

class PhotonMapper {
public:
    PhotonMapper() = default;
    ~PhotonMapper();
    PhotonMapper(const PhotonMapper&) = delete;
    PhotonMapper& operator=(const PhotonMapper&) = delete;

    // Traces one iteration's caustic photons and builds the surface spatial hash + Embree beam BVH.
    void BuildIteration(const Scene& world,
                        const CausticConfig& config,
                        int sample_index,
                        int num_threads);

    bool HasSurfacePhotons() const { return !surface_photons.empty(); }
    bool HasBeams() const { return beam_scene != nullptr && !beams.empty(); }
    float CurrentSurfaceRadius() const { return active_surface_radius; }
    float CurrentBeamRadius() const { return active_beam_radius; }

    // Evaluates caustic surface radiance L(p, wo) in linear sRGB using exact per-photon wavelengths.
    Vector3f EstimateSurfaceCausticRGB(const Ray& r_in,
                                       const Hit_Payload& rec,
                                       float radius_scale = 1.0f) const;

    // Evaluates in-scattered volumetric caustic beam radiance along [0, t_max] in linear sRGB.
    Vector3f EstimateBeamRadianceRGB(const Ray& cam_ray,
                                     float t_max,
                                     int medium_id,
                                     const Medium* medium) const;

    void Clear();

private:
    void BuildSurfaceGrid();
    void BuildBeamBVH();
    void ReleaseBeamScene();

private:
    float active_surface_radius = 1.0f;
    float active_beam_radius = 1.0f;

    std::vector<SurfacePhoton> surface_photons;
    std::vector<std::vector<SurfacePhoton>> thread_photons;
    std::vector<std::vector<PhotonBeam>> thread_beams;
    uint32_t hash_mask = 0;
    float inv_cell_size = 1.0f;
    std::vector<int> cell_offsets;
    std::vector<int> sorted_photon_indices;

    struct BeamSegment {
        uint32_t beam_idx = 0;
        float s0 = 0.0f;
        float s1 = 0.0f;
    };
    struct BeamBVHData {
        const PhotonBeam* beams = nullptr;
        const BeamSegment* segments = nullptr;
        float radius = 1.0f;
    };
    std::vector<PhotonBeam> beams;
    std::vector<BeamSegment> beam_segments;
    BeamBVHData beam_bvh_data{};
    RTCDevice embree_device = nullptr;
    RTCScene beam_scene = nullptr;
};
