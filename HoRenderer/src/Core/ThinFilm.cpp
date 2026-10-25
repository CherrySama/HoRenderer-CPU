/*
    Created by Yinghao He on 2025-06-22
*/
#include "ThinFilm.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace ThinFilm {
namespace {
using Complex = std::complex<double>;
constexpr double Pi = 3.1415926535897932384626433832795;

// q = n*cos(theta) is the normal wavevector divided by the vacuum wavenumber.
// The principal square root gives the outgoing/decaying solution for n+i*k.
Complex NormalWavevector(Complex n, double tangential_squared)
{
    return std::sqrt(n*n - tangential_squared);
}

double BareReflectance(double q0, double n0, Complex q2, Complex n2)
{
    const Complex s = (q0-q2)/(q0+q2);
    const Complex p = (n2*n2*q0-n0*n0*q2)/(n2*n2*q0+n0*n0*q2);
    return 0.5*(std::norm(s)+std::norm(p));
}

// Airy's amplitude sum, expressed without dividing by the film wavevector.
// sin(delta)/q has a finite limit at the film's critical angle, where the
// direct (r01+r12*exp(2i*delta))/(1+r01*r12*exp(2i*delta)) becomes 0/0.
// Retaining cos(delta), rather than dividing through by it, also avoids the
// complex-tangent pole at exact quarter-wave optical thicknesses.
Complex Amplitude(Complex a, Complex b, Complex q, double optical_scale,
                  double film_ior_squared, bool parallel)
{
    const Complex delta = optical_scale*q;
    Complex cosine, sine_over_q;
    if (std::abs(delta) < 1e-4) {
        const Complex delta2=delta*delta;
        cosine=std::cos(delta);
        sine_over_q=optical_scale*(1.0-delta2/6.0+delta2*delta2/120.0);
    } else if (delta.imag() > 20.0) {
        // Thick evanescent film: tan(i*x) -> i without overflowing sinh/cosh.
        cosine=1.0;
        sine_over_q=Complex(0,1)/q;
    } else {
        cosine=std::cos(delta);
        sine_over_q=std::sin(delta)/q;
    }
    // s admittance is q; p admittance is q/n^2. The sign of the p amplitude
    // differs from the electric-field convention but its power is identical.
    const double scale=parallel ? film_ior_squared : 1.0;
    const Complex t=Complex(0,1)*sine_over_q;
    const Complex sum=(a+b)*cosine-t*(q*q/scale+a*b*scale);
    const Complex difference=(a-b)*cosine+t*(q*q/scale-a*b*scale);
    return difference/sum;
}
}

Power Evaluate(double cosine, double wavelength, double thickness,
               double n0, double n1, Complex n2)
{
    if (!std::isfinite(cosine) || cosine<0 || cosine>1 ||
        !std::isfinite(wavelength) || wavelength<=0 ||
        !std::isfinite(thickness) || thickness<0 ||
        !std::isfinite(n0) || n0<=0 || !std::isfinite(n1) || n1<=0 ||
        !std::isfinite(n2.real()) || n2.real()<=0 ||
        !std::isfinite(n2.imag()) || n2.imag()<0)
        throw std::invalid_argument("ThinFilm: invalid cosine, wavelength, thickness or refractive index");

    // No optical interface, including the exactly grazing limit.
    if (n2==Complex(n0,0) && (thickness==0 || n1==n0)) return {0,1};
    if (cosine==0) return {1,0};
    const double tangential_squared=n0*n0*(1.0-cosine*cosine);
    const double q0=n0*cosine;
    const Complex q2=NormalWavevector(n2,tangential_squared);
    // A lossless semi-infinite substrate supports no outgoing power above its
    // critical angle. This remains true with a propagating or evanescent film.
    if (n2.imag()==0 && q2.real()==0) return {1,0};
    double reflection;
    if (thickness==0 || n1==n0 || n2==Complex(n1,0)) {
        reflection=BareReflectance(q0,n0,q2,n2);
    } else {
        const Complex q1=NormalWavevector(Complex(n1,0),tangential_squared);
        const double optical_scale=2.0*Pi*(thickness/wavelength);
        if (!std::isfinite(optical_scale))
            throw std::invalid_argument("ThinFilm: optical thickness overflows");
        const Complex s=Amplitude(q0,q2,q1,optical_scale,n1*n1,false);
        const Complex p=Amplitude(q0/(n0*n0),q2/(n2*n2),q1,optical_scale,n1*n1,true);
        reflection=0.5*(std::norm(s)+std::norm(p));
    }
    reflection=std::clamp(reflection,0.0,1.0);
    // Lossless film: power conservation includes absorption inside a conductor.
    // Radiance eta^2 conversion belongs to the transport/sampling layer.
    return {reflection,1.0-reflection};
}
}
