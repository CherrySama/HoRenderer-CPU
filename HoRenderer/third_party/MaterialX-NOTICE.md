# MaterialX-derived formulas

`src/Core/SurfaceLobes.cpp` adapts the EON diffuse functions and the Zeltner
LTC sheen fits from MaterialX's `mx_microfacet_diffuse.glsl` and
`mx_microfacet_sheen.glsl` into CPU C++. Changes include stable grazing-angle
evaluation, explicit normalized densities, and integration with local frames.

Source: https://github.com/AcademySoftwareFoundation/MaterialX
Revision: 2be000deb849df2f6a410647f7b4f3956fc191f4
License: Apache-2.0, reproduced in `MaterialX-LICENSE`.

The LTC fits originate from Zeltner et al., *Practical Multiple-Scattering
Sheen Using Linearly Transformed Cosines* (2022), https://github.com/tizian/ltc-sheen.

Material model reference: OpenPBR Surface 1.1.1,
https://academysoftwarefoundation.github.io/OpenPBR/,
revision f8d6d947dfae4c9b599965a86c22826ea7a8dbfb.
