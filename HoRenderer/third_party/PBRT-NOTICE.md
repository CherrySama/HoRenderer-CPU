# pbrt spectral data

`src/Core/FilmColorimetry.inl` contains CIE 1931 and D65 data from
`src/pbrt/util/spectrum.cpp` in pbrt-v4, transformed into normalized linear-sRGB
integration weights and resampled at 5 nm intervals.

pbrt is Copyright(c) 1998-2020 Matt Pharr, Wenzel Jakob, and Greg Humphreys.
The pbrt source code is licensed under the Apache License, Version 2.0.
The license text is reproduced in `MaterialX-LICENSE` (the same Apache-2.0 license).

Source: https://github.com/mmp/pbrt-v4
Revision: b4ce9687e6c695f5582997c61b0c66cf064bdb4a

The Airy solver, numerical quadrature, effective conductor fit, and angular
interpolation are local implementations; no pbrt transport code is included.
