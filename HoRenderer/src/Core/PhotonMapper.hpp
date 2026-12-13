/*
    Spectral Caustic Photon Mapper & Volumetric Photon Beams (pbrt-v4 SPPM + Jarosz et al. 2011)
*/
#pragma once

#include "Util.hpp"
#include "Ray.hpp"
#include "Scene.hpp"
#include "Spectrum.hpp"

class VertexBSDF;
class Medium;

// Deferred exact spectral throughput product along a non-dispersive specular camera prefix (E -> S* -> D/V).
// Evaluated per-photon at exact photon wavelengths so caustic colors project directly to CIE XYZ without RGB gamut clipping.
struct SpecularSpectralPrefix {
    static constexpr int kMaxFactors = 8;

    enum class FactorKind : uint8_t {
        HomogeneousAttenuation,
        AlbedoTint,
    };

    struct Factor {
        FactorKind kind = FactorKind::HomogeneousAttenuation;
        const Medium* medium = nullptr;
        float distance = 0.0f;
        RGBAlbedoSpectrum tint{};
    };

    float scalar = 1.0f;
    int count = 0;
    std::array<Factor, kMaxFactors> factors{};
    bool valid = true;

    void MultiplyScalar(float s) { scalar *= s; }
    bool AddHomogeneousSegment(const Medium* m, float dist, float segment_pdf);
    bool AddTint(const Vector3f& rgb_tint);
    bool IsScalarOnly() const { return count == 0; }
    SampledSpectrum Evaluate(const SampledWavelengths& wl) const;
};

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

// Spectral volumetric photon beam: stores per-wavelength extinction and pre-weighted
// per-lane CIE XYZ scattered power so ray queries evaluate exact Beer-Lambert spectral
// attenuation exp(-sigma_t[i] * dist) without CIE table lookups.
struct PhotonBeam {
    Vector3f p0{0.0f};
    float length = 0.0f;
    Vector3f dir{0.0f};
    int medium_id = -1;
    SampledWavelengths lambda;
    SampledSpectrum sigma_t{0.0f};
    std::array<Vector3f, NSpectrumSamples> lane_xyz{};
    uint8_t active_lanes = NSpectrumSamples;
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

    bool HasSurfacePhotons() const { return !sorted_photon_geom.empty(); }
    bool HasBeams() const { return !medium_beam_scenes.empty() && !beams.empty(); }
    float CurrentSurfaceRadius() const { return active_surface_radius; }
    float CurrentBeamRadius() const { return active_beam_radius; }

    // Evaluates caustic surface radiance L(p, wo) in linear sRGB using exact per-photon wavelengths.
    // When `vertex_bsdf` is provided, reuses the prebuilt vertex closure instead of reconstructing ShadingPoint per photon.
    // When `prefix` is provided, evaluates the deferred spectral camera prefix at each photon's wavelengths before XYZ projection.
    Vector3f EstimateSurfaceCausticRGB(const Ray& r_in,
                                       const Hit_Payload& rec,
                                       float radius_scale = 1.0f,
                                       const VertexBSDF* vertex_bsdf = nullptr,
                                       const SpecularSpectralPrefix* prefix = nullptr) const;

    // Evaluates in-scattered volumetric caustic beam radiance along [0, t_max] in linear sRGB.
    Vector3f EstimateBeamRadianceRGB(const Ray& cam_ray,
                                     float t_max,
                                     int medium_id,
                                     const Medium* medium,
                                     const SpecularSpectralPrefix* prefix = nullptr) const;

    void Clear();

private:
    void BuildSurfaceGrid();
    void BuildBeamBVH();
    void ReleaseBeamScene();

private:
    float active_surface_radius = 1.0f;
    float active_beam_radius = 1.0f;

    struct SurfacePhotonGeom {
        Vector3f position{0.0f};
        Vector3f normal{0.0f};
    };
    struct SurfacePhotonData {
        Vector3f wi{0.0f};
        SampledWavelengths lambda;
        SampledSpectrum flux{0.0f};
    };

    std::vector<SurfacePhotonGeom> sorted_photon_geom;
    std::vector<SurfacePhotonData> sorted_photon_data;
    std::vector<std::vector<SurfacePhoton>> thread_photons;
    std::vector<std::vector<PhotonBeam>> thread_beams;
    uint32_t hash_mask = 0;
    float inv_cell_size = 1.0f;
    std::vector<int> cell_offsets;
    std::vector<int> build_cursor;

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
    struct MediumBeamScene {
        int medium_id = -1;
        std::vector<BeamSegment> segments;
        BeamBVHData bvh_data{};
        RTCScene scene = nullptr;
    };
    std::vector<PhotonBeam> beams;
    std::vector<MediumBeamScene> medium_beam_scenes;
    RTCDevice embree_device = nullptr;
};
