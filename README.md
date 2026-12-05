# HoRenderer-CPU

A physically based offline renderer with supports for path tracing, volume rendering, and a unified OpenPBR material system.

## Main Features

🎯 **Core Rendering Features**

Path Tracing Integrator  
Volume Rendering  
Multiple Importance Sampling  
BVH Accelerator  
Multi-Threaded Rendering

🎨 **Material System**

OpenPBR 1.1.1 in linear RGB
Diffuse, metal, dielectric transmission, coat, fuzz and emission
Subsurface scattering, thin film and RGB dispersion
Texture controls, base/coat normals and tangents
Measured-metal eta/k conversion through `MetalOptics`

🔺 **Geometry Support**

Base Geometries: Sphere, Quad, Cube  
Transformations  
Normal Maps 

💡 **Lighting System**

Area Light: Quad area light  
Spherical Light: Spherical area light  
Ambient Light: Supports HDR environment maps

🌫️ **Volume Rendering**

Homogeneous Media  
Heterogeneous Media  
Phase Functions  
Multiple Scattering 

🎲 **Sampling System**

Sobol Sequence  
Importance Sampling  
Filters: Uniform, Gaussian, and Tent filters

🖼️ **Texture System**

Solid Color Textures  
Image Textures  
HDR Textures

📷 **Camera System**

Perspective Camera  
Depth of Field

📝 **TODO List**
 
Spectrum Sampling ❎

## Requirements📝

**Language:** C++23  
**Project Builder:** Xmake  
**Mathematical Library:** GLM  
**Window Manager:** GLFW  
**Graphics API:** OpenGL (GLAD)  
**Parallel Computing:** OpenMP  
**JSON Parser:** nlohmann_json (optional)  
**Ray Tracing Accelerator:** Embree (optional)

## Quick Start

Install Xmake first. On macOS also install `brew install libomp open-image-denoise`. On other platforms Xmake builds Open Image Denoise with the CPU device and RT filter weights (Git LFS required). The renderer periodically denoises a separate linear HDR display image; sampling continues against unfiltered radiance.

```
# Clone the repository
git clone https://github.com/yourusername/HoRenderer-CPU.git
cd HoRenderer-CPU/HoRenderer

# Configure Project
xmake f -m release

# Compile
xmake

# Run the default scene (selected in HoRenderer/src/main.cpp)
xmake run HoRenderer
```

### Benchmark and regression check

`HoBench` renders the built-in scenes headlessly through the production integrator, reports timing and writes the mean radiance as PFM. Sampling is deterministic, so passing `--baseline` with a previous output directory verifies that an optimization leaves images unchanged.

```
cd HoRenderer
xmake build HoBench
./build/macosx/arm64/release/HoBench --out build/bench/before            # all scenes
./build/macosx/arm64/release/HoBench --out build/bench/after --baseline build/bench/before cornell
```

Options: `--spp N`, `--threads T` (default: all cores), scenes `cornell mclaren hill bunny`.



## Gallery

![Cornell Box](examples/CornellBox.png)



![Cornell Box](examples/CornellBox_smoke.png)

## 📚 References

- [Ray Tracing in One Weekend Book Series](https://github.com/RayTracing/raytracing.github.io/tree/release)
- [DreamRender](https://github.com/GraphicsEnthusiast/DreamRender/tree/stage-3)
- [UCSD CSE 272: Advanced Image Synthesis (Winter 2024)](https://cseweb.ucsd.edu/~tzli/cse272/wi2024/)

