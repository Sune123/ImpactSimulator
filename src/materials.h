// Material table shared by host (scenario.cpp) and device (sim_cuda.cu).
// EOS: Tillotson (1962) parameters; strength: simplified von Mises plasticity.
#pragma once

enum MatId {
    MAT_GRANITE = 0,
    MAT_IRON = 1,
    MAT_BASALT = 2,
    MAT_ICE = 3,
    MAT_EARTH = 4, // granite EOS with rest density = mean Earth density
    MAT_MOON = 5,  // granite EOS with rest density = mean Moon density
    MAT_COUNT = 6
};

struct MatParams {
    // Tillotson equation of state
    float rho0;   // rest density [kg/m^3]
    float A, B;   // [Pa]
    float E0;     // [J/kg]
    float a, b;   // dimensionless
    float alpha, beta;
    float Eiv, Ecv; // incipient / complete vaporization energy [J/kg]
    // Thermal + strength
    float cv;     // specific heat used for the temperature estimate [J/kg/K]
    float Y0;     // cohesive strength [Pa]
    float muF;    // friction coefficient (pressure dependent strength)
    float Ymax;   // strength cap [Pa]
    float G;      // shear modulus [Pa]
    float epsF;   // plastic strain at complete failure at that particle
    // Display color (intact material view)
    float cr, cg, cb;
};
