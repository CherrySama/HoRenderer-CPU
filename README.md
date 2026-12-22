<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/logo-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="assets/logo-light.svg" />
    <img alt="HoRenderer-CPU" src="assets/logo-light.svg" width="540" />
  </picture>
</p>

A physically based **spectral CPU path tracer** written in C++23, featuring Hero Wavelength spectral transport, SPPM surface & volumetric caustics, heterogeneous media, a unified OpenPBR 1.1.1 material system, and live Intel Open Image Denoise (OIDN) preview.

![McLaren on Rain-Soaked Shanghai International Circuit (960 spp, OIDN)](assets/examples/mclaren.png)

## Key Features

### Spectral Transport & Caustics
- **Hero Wavelength Spectral Path Tracing**: 4-wavelength stratified spectral sampling with CIE XYZ integration and sRGB conversion
- **SPPM Caustics**: Progressive photon mapping for sharp refractive/reflective surface caustics and volumetric photon beams
- **Multiple Importance Sampling (MIS)** across BSDF, area/spot lights, and HDR environment maps
- **Intel OIDN Denoising**: Asynchronous live denoising in the interactive viewer (toggleable without affecting accumulation) and offline denoising in `HoBench`

### Material System (OpenPBR 1.1.1)
- Diffuse, conductor metal (measured $\eta/k$ via `MetalOptics`), dielectric transmission, clearcoat, fuzz, and emission
- **Physical Wavelength Dispersion** (Cauchy dispersion driven by Abbe number)
- **Airy Thin-Film Interference** (supports soap bubbles and wet-asphalt oil slicks)
- Subsurface scattering, base/coat normal maps, and tangent-space shading

### Geometry, Lighting, Volumes & Camera
- **Geometry**: Embree-accelerated BVH for Spheres, Quads, Boxes, and multi-material OBJ meshes (`tinyobjloader`)
- **Lighting**: Quad area lights, spherical lights, focused `SpotLight` (with caustic photon cones), and importance-sampled HDR `InfiniteAreaLight`
- **Volumes**: Homogeneous media and OpenVDB heterogeneous density fields with Henyey–Greenstein phase functions and multiple scattering
- **Textures**: Constant, image (sRGB/linear), HDR, and procedural textures (normal maps, thin-film thickness, roughness modulation)
- **Sampling & Camera**: Sobol low-discrepancy sequences, Uniform/Gaussian/Tent pixel filters, perspective camera with thin-lens depth of field

---

## Built-in Scenes

| Scene | Description |
|---|---|
| `mclaren-rain` | McLaren on the rain-soaked Shanghai International Circuit main straight with wet asphalt puddles, oil-slick thin-film interference, and shallow DoF |
| `prism` | "Dark Side of the Moon" dispersive glass prism splitting white light into a spectral beam |
| `monkey` | High-dispersion crystal Suzanne under a spotlight casting chromatic lens caustics |
| `water` | 16:9 underwater Cornell box with rippled water surface caustics and volumetric scattering |
| `soap-bubbles` | Sunlit outdoor soap bubbles with 3D Marangoni thin-film interference and meadow bokeh |
| `cardioid` | Beveled 18K gold ring casting a symmetrical golden cardioid reflection caustic |
| `diamond` | Procedurally generated watertight 57-facet Tolkowsky Round Brilliant Cut diamonds with Cauchy fire |
| `rainbow` | 36,000 dispersive water droplets forming a physical 42° rainbow arch |
| `godrays` | 270k-triangle Breakfast Room interior with volumetric Venetian-blind sunlight shafts |
| `mclaren` | Studio McLaren showcase |
| `cornell` | Classic Cornell box |
| `bunny` | OpenVDB heterogeneous smoke bunny |
| `hill` | Outdoor HDRI environment showcase |

---

## Requirements

- **Language**: C++23
- **Build System**: [Xmake](https://xmake.io/)
- **Core Dependencies**: Embree, OpenVDB, GLM, OpenMP, Intel Open Image Denoise (OIDN), `tinyobjloader`, `nlohmann_json`
- **Interactive Viewer**: GLFW, OpenGL (GLAD)

---

## Quick Start

Install Xmake first. On macOS, install OpenMP and OIDN via Homebrew:

```bash
brew install libomp open-image-denoise
```

On Windows/Linux, Xmake fetches and builds OIDN automatically (Git LFS is required for the original bundled HDRIs).

```bash
# Clone the repository
git clone https://github.com/CherrySama/HoRenderer-CPU.git
cd HoRenderer-CPU/HoRenderer

# Configure and build (Release)
xmake f -m release
xmake build -a

# Run an interactive scene (default: water)
xmake run HoRenderer mclaren-rain
xmake run HoRenderer diamond --width 1280
```

### Interactive CLI Options & Controls

- **Options**: `HoRenderer [scene] [--width W] [--retina] [--no-save]`
- **Controls**:
  - `S` — Save current render as a 16-bit PNG to `HoRenderer/output/`
  - `D` — Toggle live OIDN denoised display
  - `ESC` — Save and quit

---

## Headless Benchmark & Regression Check (`HoBench`)

`HoBench` renders built-in scenes headlessly through the production integrator, reports timing/throughput, and writes mean radiance as PFM (plus optional PNG and OIDN output). Deterministic sampling enables exact before/after regression checks via `--baseline`.

```bash
cd HoRenderer
xmake build HoBench

# Render a single scene to PNG with OIDN denoising
./build/macosx/arm64/release/HoBench --spp 128 --oidn --png --out build/bench/preview mclaren-rain

# Regression check against a previous baseline
./build/macosx/arm64/release/HoBench --out build/bench/before cornell water
./build/macosx/arm64/release/HoBench --out build/bench/after --baseline build/bench/before cornell water
```

**Options**: `--spp N`, `--threads T` (default: all cores), `--repeat K`, `--out <dir>`, `--baseline <dir>`, `--oidn`, `--png`, followed by one or more scene names (omit to run all scenes).

---

## Gallery

| Volumetric Smoke Cornell Box | Rain-Soaked Shanghai F1 Track | Dispersive Crystal Monkey |
|---|---|---|
| ![Cornell Box](assets/examples/cornell.png) | ![McLaren](assets/examples/mclaren.png) | ![Monkey](assets/examples/monkey.png) |

---

## References

- [Physically Based Rendering: From Theory to Implementation (PBRT v4)](https://pbr-book.org/)
- [OpenPBR Surface Specification (1.1.1)](https://academysoftwarefoundation.github.io/OpenPBR/)
- [Ray Tracing in One Weekend Book Series](https://github.com/RayTracing/raytracing.github.io/tree/release)
- [DreamRender](https://github.com/GraphicsEnthusiast/DreamRender/tree/stage-3)
- [UCSD CSE 272: Advanced Image Synthesis](https://cseweb.ucsd.edu/~tzli/cse272/wi2024/)
