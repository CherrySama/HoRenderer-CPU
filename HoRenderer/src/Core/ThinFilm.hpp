/*
    Created by Yinghao He on 2025-06-22
*/
#pragma once

#include <complex>

// Monochromatic, unpolarized power at a smooth, nonabsorbing film. All indices
// are absolute; the incident medium and film are lossless. The substrate uses
// n + i*k (k >= 0). Wavelength and thickness are both in micrometers.
// For an absorbing semi-infinite substrate, 1-R is power entering/absorbed by
// the substrate, not a BTDF that can be transported as a refracted ray.
namespace ThinFilm {
struct Power {
    double reflection;
    double transmission;
};

Power Evaluate(double incident_cosine, double wavelength, double thickness,
               double incident_ior, double film_ior,
               std::complex<double> substrate_ior);
}
