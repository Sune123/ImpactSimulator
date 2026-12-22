#include "scenario.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <algorithm>

static const double G_CONST = 6.67408e-11;
static const double R_EARTH = 6.371e6;
static const double M_EARTH = 5.972e24;
static const double R_MOON = 1.7374e6;
static const double M_MOON = 7.342e22;
static const double PI_D = 3.14159265358979323846;

// ---------------------------------------------------------------------------
// Materials
// ---------------------------------------------------------------------------
const MatParams* getMaterials() {
    static MatParams mats[MAT_COUNT];
    static bool init = false;
    if (!init) {
        init = true;
        const double vM = 4.0 / 3.0 * PI_D * R_MOON * R_MOON * R_MOON;
        const float rhoM = (float)(M_MOON / vM);
        // Tillotson parameters: granite, iron, basalt, ice (after Benz & Asphaug / Melosh)
        MatParams granite = {2680.0f, 1.8e10f, 1.8e10f, 1.6e7f, 0.5f, 1.3f, 5.0f, 5.0f, 3.5e6f, 1.8e7f,
                             1000.0f, 5.0e7f, 0.8f, 2.5e9f, 2.5e10f, 0.5f, 0.63f, 0.56f, 0.49f};
        MatParams iron = {7800.0f, 1.28e11f, 1.05e11f, 9.5e6f, 0.5f, 1.5f, 5.0f, 5.0f, 2.4e6f, 8.67e6f,
                          450.0f, 1.0e8f, 0.5f, 3.0e9f, 7.0e10f, 0.6f, 0.46f, 0.52f, 0.62f};
        MatParams basalt = {2700.0f, 2.67e10f, 2.67e10f, 4.87e8f, 0.5f, 1.5f, 5.0f, 5.0f, 4.72e6f, 1.82e7f,
                            1000.0f, 5.0e7f, 0.8f, 2.5e9f, 2.5e10f, 0.5f, 0.38f, 0.36f, 0.35f};
        MatParams ice = {917.0f, 9.47e9f, 9.47e9f, 1.0e7f, 0.3f, 0.1f, 10.0f, 5.0f, 7.73e5f, 3.04e6f,
                         2000.0f, 1.0e6f, 0.5f, 1.0e8f, 3.5e9f, 0.5f, 0.72f, 0.86f, 0.95f};
        // Earth mantle: granite EOS with upper-mantle reference density (3300 kg/m^3).
        // Deep mantle particles are compressed to 4400-5500 kg/m^3 by their initial u.
        MatParams earth = granite;
        earth.rho0 = 3300.0f;
        earth.cr = 0.56f; earth.cg = 0.50f; earth.cb = 0.45f;
        MatParams moon = granite;
        moon.rho0 = rhoM;
        moon.cr = 0.70f; moon.cg = 0.68f; moon.cb = 0.64f;
        mats[MAT_GRANITE] = granite;
        mats[MAT_IRON] = iron;
        mats[MAT_BASALT] = basalt;
        mats[MAT_ICE] = ice;
        mats[MAT_EARTH] = earth;
        mats[MAT_MOON] = moon;
    }
    return mats;
}

// ---------------------------------------------------------------------------
// Presets
// ---------------------------------------------------------------------------
const PresetDef* getPresets() {
    static const PresetDef presets[SCEN_COUNT] = {
        {"Chicxulub (10 km stony)", "10 km diameter stony asteroid at 20 km/s, 45 degrees, into granite. Regional model: 140 km wide, 50 km deep block of Earth's surface under Earth gravity.", SCEN_CHICXULUB, 5000.0f, MAT_GRANITE, MAT_GRANITE, 20000.0f, 45.0f, 200000},
        {"Stony asteroid (1 km)", "1 km diameter stony asteroid at 20 km/s, 45 degrees into granite. Regional model: 14 km wide, 5 km deep block of Earth's surface.", SCEN_ASTEROID_1KM, 500.0f, MAT_GRANITE, MAT_GRANITE, 20000.0f, 45.0f, 200000},
        {"Iron asteroid (100 m)", "100 m diameter iron asteroid at 20 km/s, 45 degrees into granite. Regional model: 1.4 km wide, 0.5 km deep block. (Real objects of this size break up in the atmosphere; this simulates a ground impact.)", SCEN_IRON_100M, 50.0f, MAT_IRON, MAT_GRANITE, 20000.0f, 45.0f, 200000},
        {"Moon into Earth", "The Moon (1737 km radius) hits Earth (6371 km radius) at 11 km/s, 45 degrees. Earth has an iron core (0.546 R) and a silicate mantle, with a hydrostatic density, pressure and temperature profile (hot, high-pressure core). Global self-gravitating model. Coarse but physically complete.", SCEN_MOON_EARTH, (float)R_MOON, MAT_MOON, MAT_GRANITE, 11000.0f, 45.0f, 200000},
    };
    return presets;
}

void loadPresetIntoParams(int presetIdx, SimParams& p) {
    if (presetIdx < 0 || presetIdx >= SCEN_COUNT) presetIdx = 0;
    const PresetDef& d = getPresets()[presetIdx];
    p.scenario = d.scenario;
    p.impactorRadius = d.radius;
    p.earthRadius = (float)R_EARTH;
    p.targetWidthR = 28.0f;
    p.impactorMat = d.impMat;
    p.targetMat = d.tgtMat;
    p.impactSpeed = d.speed;
    p.impactAngleDeg = d.angle;
    p.particleCount = d.defaultCount;
    p.gravityAccuracy = 1;
}

// ---------------------------------------------------------------------------
// Host-side Tillotson EOS (mirror of device code in sim_cuda.cu)
// ---------------------------------------------------------------------------
static float tillotsonP(float rho, float u, const MatParams& m) {
    float eta = rho / m.rho0;
    if (eta < 0.02f) eta = 0.02f;
    if (u < 0.0f) u = 0.0f;
    float mu = eta - 1.0f;
    float omega = u / (m.E0 * eta * eta) + 1.0f;
    if (eta >= 1.0f) {
        return (m.a + m.b / omega) * rho * u + m.A * mu + m.B * mu * mu;
    }
    float invEtaM1 = 1.0f / eta - 1.0f;
    float cold = m.A * mu * expf(-m.beta * invEtaM1);
    if (u < m.Eiv) {
        return (m.a + m.b / omega) * rho * u + cold;
    }
    if (u > m.Ecv) {
        return (m.a + m.b / omega) * rho * u + cold * expf(-m.alpha * invEtaM1 * invEtaM1);
    }
    float w1 = m.Eiv / (m.E0 * eta * eta) + 1.0f;
    float p1 = (m.a + m.b / w1) * rho * m.Eiv + cold;
    float p2 = (m.a + m.b / omega) * rho * m.Ecv + cold * expf(-m.alpha * invEtaM1 * invEtaM1);
    float t = (u - m.Eiv) / (m.Ecv - m.Eiv);
    return p1 + t * (p2 - p1);
}

// Invert P(rho, u) = Ptarget for u >= 0 (P is monotonic in u).
static float solveU(float rho, double Ptarget, const MatParams& m) {
    float p0 = tillotsonP(rho, 0.0f, m);
    if ((double)p0 >= Ptarget) return 0.0f;
    float lo = 0.0f, hi = 1.0e9f;
    for (int it = 0; it < 70; ++it) {
        float mid = 0.5f * (lo + hi);
        if ((double)tillotsonP(rho, mid, m) < Ptarget) lo = mid; else hi = mid;
    }
    return 0.5f * (lo + hi);
}

// ---------------------------------------------------------------------------
// Small deterministic RNG for lattice jitter
// ---------------------------------------------------------------------------
static inline float jitter(int i, int j, int k, int seed) {
    unsigned int h = (unsigned int)(i * 374761393u + j * 668265263u + k * 2147483647u + (unsigned)seed * 1274126177u);
    h = (h ^ (h >> 13)) * 1274126177u;
    h = h ^ (h >> 16);
    return ((float)(h & 0xFFFFFFu) / (float)0xFFFFFFu) * 2.0f - 1.0f;
}

// ---------------------------------------------------------------------------
// Lattice sphere particle generator
// ---------------------------------------------------------------------------
struct SphereSpec {
    float cx, cy, cz;
    float vx, vy, vz;
    float R, rho0;
    int mat;
    int Nreq;
    bool hydrostatic;    // compute hydrostatic u0 for a uniform sphere
    double centralMass;  // for hydrostatic u0 (self gravity of the sphere itself)
    const MatParams* mp;
};

static inline float hostKernelW(float q) {
    if (q >= 2.0f) return 0.0f;
    if (q < 1.0f) return 1.0f - 1.5f * q * q + 0.75f * q * q * q;
    float t = 2.0f - q;
    return 0.25f * t * t * t;
}

static int addSphere(const SphereSpec& s, SimInitData& out) {
    double V = 4.0 / 3.0 * PI_D * (double)s.R * s.R * s.R;
    float spacing = (float)cbrt(V / (double)s.Nreq);
    int n = (int)ceil(s.R / spacing) + 1;
    // Generate lattice points first so mass and h use the actual count.
    // Hydrostatic bodies use a clean lattice (no random jitter) so the SPH density
    // stays close to rho0; jitter creates density/pressure noise that heats the core.
    float jitAmp = s.hydrostatic ? 0.0f : 0.06f;
    std::vector<float> lx, ly, lz;
    size_t est = (size_t)((double)s.Nreq * 1.3) + 64;
    lx.reserve(est); ly.reserve(est); lz.reserve(est);
    for (int i = -n; i <= n; ++i) {
        for (int j = -n; j <= n; ++j) {
            for (int k = -n; k <= n; ++k) {
                float x = (i + jitAmp * jitter(i, j, k, 1)) * spacing;
                float y = (j + jitAmp * jitter(i, j, k, 2)) * spacing;
                float z = (k + jitAmp * jitter(i, j, k, 3)) * spacing;
                if (x * x + y * y + z * z > s.R * s.R) continue;
                lx.push_back(x); ly.push_back(y); lz.push_back(z);
            }
        }
    }
    int cnt = (int)lx.size();
    if (cnt <= 0) return 0;
    float mPart = (float)((double)s.rho0 * V / (double)cnt);
    float h = (float)cbrt(V / (double)cnt);
    float visR = 0.62f * h;

    // Hydrostatic bodies: compute the SPH density each particle actually sees
    // (same cubic-spline sum with the uniform h as the device density kernel).
    // Then choose u0 so the resulting pressure equals the smooth analytic
    // hydrostatic pressure at that radius. Without this, pressure noise from the
    // lattice / jitter drives artificial heating in the deep interior.
    std::vector<float> rhoSph;
    if (s.hydrostatic) {
        rhoSph.assign(cnt, (float)s.rho0);
        float minx = 1e30f, miny = 1e30f, minz = 1e30f, maxx = -1e30f, maxy = -1e30f, maxz = -1e30f;
        for (int q = 0; q < cnt; ++q) {
            minx = std::min(minx, lx[q]); maxx = std::max(maxx, lx[q]);
            miny = std::min(miny, ly[q]); maxy = std::max(maxy, ly[q]);
            minz = std::min(minz, lz[q]); maxz = std::max(maxz, lz[q]);
        }
        float cell = 2.0f * h;
        float x0 = minx - cell, y0 = miny - cell, z0 = minz - cell;
        int gx = (int)((maxx - minx) / cell) + 3;
        int gy = (int)((maxy - miny) / cell) + 3;
        int gz = (int)((maxz - minz) / cell) + 3;
        std::vector<int> head((size_t)gx * gy * gz, -1);
        std::vector<int> next(cnt, -1);
        std::vector<int> cidx(cnt, 0);
        for (int q = 0; q < cnt; ++q) {
            int ix = std::min(gx - 1, std::max(0, (int)((lx[q] - x0) / cell)));
            int iy = std::min(gy - 1, std::max(0, (int)((ly[q] - y0) / cell)));
            int iz = std::min(gz - 1, std::max(0, (int)((lz[q] - z0) / cell)));
            int c = ix + gx * (iy + gy * iz);
            cidx[q] = c;
            next[q] = head[c];
            head[c] = q;
        }
        const float invPiH3 = 1.0f / (3.14159265358979f * h * h * h);
        for (int q = 0; q < cnt; ++q) {
            int ix = cidx[q] % gx;
            int iy = (cidx[q] / gx) % gy;
            int iz = cidx[q] / (gx * gy);
            float rho = 0.0f;
            for (int dz = -1; dz <= 1; ++dz) {
                int zz = iz + dz; if (zz < 0 || zz >= gz) continue;
                for (int dy = -1; dy <= 1; ++dy) {
                    int yy = iy + dy; if (yy < 0 || yy >= gy) continue;
                    for (int dx = -1; dx <= 1; ++dx) {
                        int xx = ix + dx; if (xx < 0 || xx >= gx) continue;
                        for (int j = head[xx + gx * (yy + gy * zz)]; j >= 0; j = next[j]) {
                            float rx = lx[q] - lx[j], ry = ly[q] - ly[j], rz = lz[q] - lz[j];
                            float r = sqrtf(rx * rx + ry * ry + rz * rz);
                            float qq = r / h;
                            if (qq >= 2.0f) continue;
                            rho += mPart * hostKernelW(qq) * invPiH3;
                        }
                    }
                }
            }
            rhoSph[q] = std::max(rho, 1.0f);
        }
    }

    out.px.reserve(out.px.size() + cnt); out.py.reserve(out.py.size() + cnt); out.pz.reserve(out.pz.size() + cnt);
    out.vx.reserve(out.vx.size() + cnt); out.vy.reserve(out.vy.size() + cnt); out.vz.reserve(out.vz.size() + cnt);
    out.mass.reserve(out.mass.size() + cnt); out.h.reserve(out.h.size() + cnt); out.visR.reserve(out.visR.size() + cnt);
    out.u0.reserve(out.u0.size() + cnt); out.mat.reserve(out.mat.size() + cnt); out.fixed.reserve(out.fixed.size() + cnt);
    for (int q = 0; q < cnt; ++q) {
        float x = lx[q], y = ly[q], z = lz[q];
        out.px.push_back(s.cx + x);
        out.py.push_back(s.cy + y);
        out.pz.push_back(s.cz + z);
        out.vx.push_back(s.vx);
        out.vy.push_back(s.vy);
        out.vz.push_back(s.vz);
        out.mass.push_back(mPart);
        out.h.push_back(h);
        out.visR.push_back(visR);
        out.mat.push_back(s.mat);
        out.fixed.push_back(0);
        float u0 = 0.0f;
        if (s.hydrostatic) {
            // Uniform sphere: P(r) = (2*pi/3) G rho^2 (R^2 - r^2)
            double r2 = (double)x * x + (double)y * y + (double)z * z;
            double P = (2.0 * PI_D / 3.0) * G_CONST * (double)s.rho0 * s.rho0 *
                       ((double)s.R * s.R - r2);
            u0 = solveU(rhoSph[q], P, *s.mp);
        }
        out.u0.push_back(u0);
    }
    return cnt;
}

// ---------------------------------------------------------------------------
// Layered Earth (iron core + silicate mantle) for the global Moon-Earth preset.
// Radial profiles: density (kg/m^3), temperature (K), hydrostatic pressure (Pa).
// Core: r < 0.546 R, density 12800 -> 11000, T 6000 -> 4200 K (iron EOS).
// Mantle: density 5500 -> 3300, T 4200 -> 300 K (silicate EOS).
// ---------------------------------------------------------------------------
struct EarthProfile {
    static const int NR = 2048;
    double Re = 0.0, Rc = 0.0, dr = 0.0, mass = 0.0;
    double rho[NR + 1], P[NR + 1], T[NR + 1];

    void build(double Re_, double targetMass) {
        Re = Re_;
        Rc = 0.546 * Re;
        dr = Re / (double)NR;
        double M[NR + 1];
        M[0] = 0.0;
        for (int i = 0; i <= NR; ++i) {
            double r = dr * (double)i;
            if (r <= Rc) {
                double f = r / Rc;
                rho[i] = 12800.0 - (12800.0 - 11000.0) * f;
                T[i] = 6000.0 - (6000.0 - 4200.0) * f;
            } else {
                double f = (r - Rc) / (Re - Rc);
                if (f > 1.0) f = 1.0;
                rho[i] = 5500.0 - (5500.0 - 3300.0) * f;
                T[i] = 4200.0 - (4200.0 - 300.0) * f;
            }
            P[i] = 0.0;
            if (i > 0) {
                double r0 = dr * (double)(i - 1);
                double dV = (4.0 * PI_D / 3.0) * (r * r * r - r0 * r0 * r0);
                M[i] = M[i - 1] + dV * 0.5 * (rho[i - 1] + rho[i]);
            }
        }
        double g[NR + 1];
        g[0] = 0.0;
        for (int i = 1; i <= NR; ++i) {
            double r = dr * (double)i;
            g[i] = G_CONST * M[i] / (r * r);
        }
        for (int i = NR - 1; i >= 0; --i) {
            P[i] = P[i + 1] + dr * 0.5 * (rho[i] * g[i] + rho[i + 1] * g[i + 1]);
        }
        // Scale density so the total mass equals targetMass (pressure scales as k^2).
        double k = (M[NR] > 0.0) ? targetMass / M[NR] : 1.0;
        for (int i = 0; i <= NR; ++i) {
            rho[i] *= k;
            P[i] *= k * k;
        }
        mass = M[NR] * k;
    }

    void sample(double r, double& rhoOut, double& POut, double& TOut) const {
        if (r < 0.0) r = 0.0;
        if (r > Re) r = Re;
        double f = r / dr;
        int i = (int)f;
        if (i >= NR) { rhoOut = rho[NR]; POut = P[NR]; TOut = T[NR]; return; }
        double w = f - (double)i;
        rhoOut = rho[i] + (rho[i + 1] - rho[i]) * w;
        POut = P[i] + (P[i + 1] - P[i]) * w;
        TOut = T[i] + (T[i + 1] - T[i]) * w;
    }
};

static int addLayeredEarth(const EarthProfile& prof, int Nreq, SimInitData& out) {
    const MatParams* mats = getMaterials();
    double V = 4.0 / 3.0 * PI_D * prof.Re * prof.Re * prof.Re;
    float spacing = (float)cbrt(V / (double)Nreq);
    int n = (int)ceil(prof.Re / spacing) + 1;
    float R = (float)prof.Re;
    std::vector<float> lx, ly, lz;
    size_t est = (size_t)((double)Nreq * 1.3) + 64;
    lx.reserve(est); ly.reserve(est); lz.reserve(est);
    for (int i = -n; i <= n; ++i) {
        for (int j = -n; j <= n; ++j) {
            for (int k = -n; k <= n; ++k) {
                float x = (float)i * spacing, y = (float)j * spacing, z = (float)k * spacing;
                if (x * x + y * y + z * z > R * R) continue;
                lx.push_back(x); ly.push_back(y); lz.push_back(z);
            }
        }
    }
    int cnt = (int)lx.size();
    if (cnt <= 0) return 0;
    float h = (float)cbrt(V / (double)cnt);
    float visR = 0.62f * h;
    // Masses from the radial density profile, renormalised so the sum is exact.
    std::vector<float> mass(cnt, 0.0f);
    double cellVol = V / (double)cnt;
    double sumM = 0.0;
    for (int q = 0; q < cnt; ++q) {
        double r = sqrt((double)lx[q] * lx[q] + (double)ly[q] * ly[q] + (double)lz[q] * lz[q]);
        double rho = 0.0, P = 0.0, T = 0.0;
        prof.sample(r, rho, P, T);
        mass[q] = (float)(rho * cellVol);
        sumM += mass[q];
    }
    float mScale = (float)(prof.mass / (sumM > 0.0 ? sumM : 1.0));
    for (int q = 0; q < cnt; ++q) mass[q] *= mScale;

    // SPH density each particle sees (same cubic-spline sum with uniform h as the device kernel).
    std::vector<float> rhoSph(cnt, 0.0f);
    {
        float minx = 1e30f, miny = 1e30f, minz = 1e30f, maxx = -1e30f, maxy = -1e30f, maxz = -1e30f;
        for (int q = 0; q < cnt; ++q) {
            minx = std::min(minx, lx[q]); maxx = std::max(maxx, lx[q]);
            miny = std::min(miny, ly[q]); maxy = std::max(maxy, ly[q]);
            minz = std::min(minz, lz[q]); maxz = std::max(maxz, lz[q]);
        }
        float cell = 2.0f * h;
        float x0 = minx - cell, y0 = miny - cell, z0 = minz - cell;
        int gx = (int)((maxx - minx) / cell) + 3;
        int gy = (int)((maxy - miny) / cell) + 3;
        int gz = (int)((maxz - minz) / cell) + 3;
        std::vector<int> head((size_t)gx * gy * gz, -1);
        std::vector<int> next(cnt, -1);
        std::vector<int> cidx(cnt, 0);
        for (int q = 0; q < cnt; ++q) {
            int ix = std::min(gx - 1, std::max(0, (int)((lx[q] - x0) / cell)));
            int iy = std::min(gy - 1, std::max(0, (int)((ly[q] - y0) / cell)));
            int iz = std::min(gz - 1, std::max(0, (int)((lz[q] - z0) / cell)));
            int c = ix + gx * (iy + gy * iz);
            cidx[q] = c;
            next[q] = head[c];
            head[c] = q;
        }
        const float invPiH3 = 1.0f / (3.14159265358979f * h * h * h);
        for (int q = 0; q < cnt; ++q) {
            int ix = cidx[q] % gx;
            int iy = (cidx[q] / gx) % gy;
            int iz = cidx[q] / (gx * gy);
            float rho = 0.0f;
            for (int dz = -1; dz <= 1; ++dz) {
                int zz = iz + dz; if (zz < 0 || zz >= gz) continue;
                for (int dy = -1; dy <= 1; ++dy) {
                    int yy = iy + dy; if (yy < 0 || yy >= gy) continue;
                    for (int dx = -1; dx <= 1; ++dx) {
                        int xx = ix + dx; if (xx < 0 || xx >= gx) continue;
                        for (int j = head[xx + gx * (yy + gy * zz)]; j >= 0; j = next[j]) {
                            float rx = lx[q] - lx[j], ry = ly[q] - ly[j], rz = lz[q] - lz[j];
                            float r = sqrtf(rx * rx + ry * ry + rz * rz);
                            float qq = r / h;
                            if (qq >= 2.0f) continue;
                            rho += mass[j] * hostKernelW(qq) * invPiH3;
                        }
                    }
                }
            }
            rhoSph[q] = std::max(rho, 1.0f);
        }
    }

    // Material: iron core below Rc, silicate mantle above.
    // Internal energy u gives the target hydrostatic pressure; u0 is offset so that
    // the displayed temperature T = 300 + (u - u0)/cv equals the profile temperature.
    out.px.reserve(out.px.size() + cnt); out.py.reserve(out.py.size() + cnt); out.pz.reserve(out.pz.size() + cnt);
    out.vx.reserve(out.vx.size() + cnt); out.vy.reserve(out.vy.size() + cnt); out.vz.reserve(out.vz.size() + cnt);
    out.mass.reserve(out.mass.size() + cnt); out.h.reserve(out.h.size() + cnt); out.visR.reserve(out.visR.size() + cnt);
    out.u0.reserve(out.u0.size() + cnt); out.temp0.reserve(out.temp0.size() + cnt);
    out.mat.reserve(out.mat.size() + cnt); out.fixed.reserve(out.fixed.size() + cnt);
    for (int q = 0; q < cnt; ++q) {
        float x = lx[q], y = ly[q], z = lz[q];
        double r = sqrt((double)x * x + (double)y * y + (double)z * z);
        double rho = 0.0, P = 0.0, T = 0.0;
        prof.sample(r, rho, P, T);
        int mat = (r <= prof.Rc) ? MAT_IRON : MAT_EARTH;
        const MatParams& mp = mats[mat];
        float u = solveU(rhoSph[q], P, mp);
        out.px.push_back(x); out.py.push_back(y); out.pz.push_back(z);
        out.vx.push_back(0.0f); out.vy.push_back(0.0f); out.vz.push_back(0.0f);
        out.mass.push_back(mass[q]);
        out.h.push_back(h);
        out.visR.push_back(visR);
        out.u0.push_back(u);
        out.temp0.push_back((float)T);
        out.mat.push_back(mat);
        out.fixed.push_back(0);
    }
    return cnt;
}

static bool buildRegional(const SimParams& p, SimInitData& out, char* err, int errLen) {
    const MatParams* mats = getMaterials();
    const PresetDef* presets = getPresets();
    int presetIdx = -1;
    for (int i = 0; i < SCEN_COUNT; ++i) if (presets[i].scenario == p.scenario) presetIdx = i;
    (void)presetIdx;

    if (p.impactorRadius < 2.0f || p.impactorRadius > 60000.0f) { snprintf(err, errLen, "Impactor radius out of range (2 m .. 60 km)."); return false; }
    if (p.impactSpeed < 100.0f || p.impactSpeed > 150000.0f) { snprintf(err, errLen, "Impact speed out of range."); return false; }
    int impMat = p.impactorMat;
    int tgtMat = p.targetMat;
    if (impMat < 0 || impMat >= MAT_COUNT || impMat == MAT_EARTH || impMat == MAT_MOON) impMat = MAT_GRANITE;
    if (tgtMat < 0 || tgtMat >= MAT_COUNT || tgtMat == MAT_EARTH || tgtMat == MAT_MOON) tgtMat = MAT_GRANITE;

    float R = p.impactorRadius;
    float ratio = p.targetWidthR;
    if (!(ratio >= 10.0f && ratio <= 60.0f)) ratio = 28.0f;
    float W = ratio * R;
    float D = W * (10.0f / 28.0f);
    int N = std::max(20000, std::min(p.particleCount, 10000000));

    const MatParams& mt = mats[tgtMat];
    float rhoT = mt.rho0;
    // Target grid and impactor particle count. The impactor is built with a
    // smoothing length of 0.6 * h_target so both bodies stay comparable in
    // resolution and the time step stays practical.
    int NiReq = 400, NtReq = N - NiReq;
    int nx = 2, nz = 2, Nt = 4;
    float dx = 1.0f, dy = 1.0f, dz = 1.0f, hT = 1.0f;
    double Vi = 4.0 / 3.0 * PI_D * (double)R * R * R;
    for (int iter = 0; iter < 4; ++iter) {
        NtReq = N - NiReq;
        if (NtReq < 1000) NtReq = 1000;
        float sT = (float)cbrt((double)W * W * D / (double)NtReq);
        nx = std::max(2, (int)llround(W / sT));
        nz = std::max(2, (int)llround(D / sT));
        Nt = nx * nx * nz;
        dx = W / nx; dy = W / nx; dz = D / nz;
        hT = (float)cbrt((double)dx * dy * dz);
        double hi = 0.6 * (double)hT;
        int ni = (int)llround(Vi / (hi * hi * hi));
        if (ni < 120) ni = 120;
        if (ni > N / 3) ni = N / 3;
        if (ni == NiReq) break;
        NiReq = ni;
    }
    float mT = (float)((double)rhoT * W * W * D / (double)Nt);

    out.px.clear(); out.py.clear(); out.pz.clear();
    out.vx.clear(); out.vy.clear(); out.vz.clear();
    out.mass.clear(); out.h.clear(); out.visR.clear(); out.u0.clear(); out.temp0.clear();
    out.mat.clear(); out.fixed.clear();
    size_t total = (size_t)Nt + (size_t)NiReq + 100000;
    out.px.reserve(total); out.py.reserve(total); out.pz.reserve(total);
    out.vx.reserve(total); out.vy.reserve(total); out.vz.reserve(total);
    out.mass.reserve(total); out.h.reserve(total); out.visR.reserve(total);
    out.u0.reserve(total); out.mat.reserve(total); out.fixed.reserve(total);

    // Target block: x,y in [-W/2, W/2], z in [-D, 0], surface at z = 0.
    for (int k = 0; k < nz; ++k) {
        for (int j = 0; j < nx; ++j) {
            for (int i = 0; i < nx; ++i) {
                float x = -0.5f * W + (i + 0.5f + 0.10f * jitter(i, j, k, 11)) * dx;
                float y = -0.5f * W + (j + 0.5f + 0.10f * jitter(i, j, k, 12)) * dy;
                float z = -(k + 0.5f + (k == 0 ? 0.0f : 0.10f * jitter(i, j, k, 13))) * dz;
                double P_hydro = (double)rhoT * G_CONST * M_EARTH * (1.0 / (R_EARTH + z) - 1.0 / R_EARTH);
                float u0 = solveU(rhoT, P_hydro, mt);
                out.px.push_back(x); out.py.push_back(y); out.pz.push_back(z);
                out.vx.push_back(0.0f); out.vy.push_back(0.0f); out.vz.push_back(0.0f);
                out.mass.push_back(mT);
                out.h.push_back(hT);
                out.visR.push_back(0.62f * hT);
                out.u0.push_back(u0);
                out.mat.push_back(tgtMat);
                out.fixed.push_back((k >= nz - 2) ? 1 : 0); // bottom two layers are held fixed
            }
        }
    }
    double targetMass = (double)mT * Nt;

    // Impactor sphere
    float theta = p.impactAngleDeg * (float)(PI_D / 180.0);
    if (theta > 1.45f) theta = 1.45f; // max ~83 deg
    float centerZ = 2.6f * R;
    float startX = tanf(theta) * centerZ;
    // keep the trajectory inside the block
    float maxX = 0.42f * W - R;
    if (startX > maxX) startX = maxX;
    // adjust direction so it lands near x = 0
    float vx = -startX / centerZ * p.impactSpeed * 0.98f;
    float vz = -p.impactSpeed;
    {
        float sp = sqrtf(vx * vx + vz * vz);
        vx *= p.impactSpeed / sp;
        vz *= p.impactSpeed / sp;
    }

    const MatParams& mi = mats[impMat];
    SphereSpec spec;
    spec.cx = startX; spec.cy = 0.0f; spec.cz = centerZ;
    spec.vx = vx; spec.vy = 0.0f; spec.vz = vz;
    spec.R = R;
    spec.rho0 = mi.rho0;
    spec.mat = impMat;
    spec.Nreq = NiReq;
    spec.hydrostatic = false;
    spec.centralMass = 0.0;
    spec.mp = &mi;
    int NiAct = addSphere(spec, out);
    if (NiAct <= 0) { snprintf(err, errLen, "Failed to create impactor particles."); return false; }
    double impactorMass = 0.0;
    {
        double V = 4.0 / 3.0 * PI_D * (double)R * R * R;
        impactorMass = (double)mi.rho0 * V;
    }

    out.globalMode = false;
    out.centralMass = M_EARTH;
    out.centralZ = -R_EARTH;
    out.planetRadius = R_EARTH;
    out.planetMass = M_EARTH;
    out.blockW = W;
    out.blockD = D;
    out.surfaceZ = 0.0f;
    out.domainCenter[0] = 0.0f; out.domainCenter[1] = 0.0f; out.domainCenter[2] = -0.5f * D;
    out.domainRadius = 0.5f * sqrtf(2.0f * W * W + D * D);
    out.camTarget[0] = 0.0f; out.camTarget[1] = 0.0f; out.camTarget[2] = -0.34f * D;
    out.camDistance = 1.72f * out.domainRadius;
    out.camAzimuthDeg = 62.0f;
    out.camElevationDeg = 16.0f;
    out.vRef = std::max(30000.0f, 1.35f * p.impactSpeed);
    out.impactorMass = impactorMass;
    out.impactorSpeed = p.impactSpeed;
    out.targetMass = targetMass;
    return true;
}

static bool buildGlobalMoonEarth(const SimParams& p, SimInitData& out, char* err, int errLen) {
    (void)err; (void)errLen;
    const MatParams* mats = getMaterials();
    int N = std::max(30000, std::min(p.particleCount, 10000000));
    double Re = p.earthRadius;
    if (!(Re >= 4.0e6 && Re <= 1.0e7)) Re = R_EARTH;
    double Rm = p.impactorRadius;
    if (!(Rm >= 5.0e5 && Rm <= 3.5e6)) Rm = R_MOON;
    double massE = M_EARTH * (Re / R_EARTH) * (Re / R_EARTH) * (Re / R_EARTH);
    double massM = (double)mats[MAT_MOON].rho0 * 4.0 / 3.0 * PI_D * Rm * Rm * Rm;
    int NEreq = (int)(0.82f * N);
    int NMreq = N - NEreq;
    if (NMreq < 4000) NMreq = 4000;

    out.px.clear(); out.py.clear(); out.pz.clear();
    out.vx.clear(); out.vy.clear(); out.vz.clear();
    out.mass.clear(); out.h.clear(); out.visR.clear(); out.u0.clear(); out.temp0.clear();
    out.mat.clear(); out.fixed.clear();

    double theta = (double)p.impactAngleDeg * PI_D / 180.0;
    if (theta > 1.40) theta = 1.40;

    // Earth: layered iron core + silicate mantle, hydrostatic pressure and hot interior.
    EarthProfile ep;
    ep.build(Re, massE);
    int NE = addLayeredEarth(ep, NEreq, out);

    // Moon: position so the impact angle at contact equals theta
    double L = Re + Rm + 0.8 * Rm;
    double b = (Re + Rm) * sin(theta);
    double D0 = sqrt(std::max(0.0, L * L - b * b));
    double dvx = -sin(theta), dvz = -cos(theta);
    double perpx = -cos(theta), perpz = sin(theta);
    double x0 = b * perpx - dvx * D0;
    double z0 = b * perpz - dvz * D0;

    SphereSpec m;
    m.cx = (float)x0; m.cy = 0.0f; m.cz = (float)z0;
    m.vx = (float)(p.impactSpeed * dvx); m.vy = 0.0f; m.vz = (float)(p.impactSpeed * dvz);
    m.R = (float)Rm;
    m.rho0 = mats[MAT_MOON].rho0;
    m.mat = MAT_MOON;
    m.Nreq = NMreq;
    m.hydrostatic = true;
    m.centralMass = M_MOON;
    m.mp = &mats[MAT_MOON];
    int NM = addSphere(m, out);

    out.globalMode = true;
    out.centralMass = 0.0; // global mode: only self-gravity
    out.centralZ = 0.0;
    out.planetRadius = Re;
    out.planetMass = massE;
    out.blockW = 0.0f; out.blockD = 0.0f;
    out.surfaceZ = (float)Re;
    out.domainCenter[0] = 0.0f; out.domainCenter[1] = 0.0f; out.domainCenter[2] = 0.12f * (float)Re;
    out.domainRadius = (float)std::max(1.85 * Re, L + Rm);
    out.camTarget[0] = 0.0f; out.camTarget[1] = 0.0f; out.camTarget[2] = 0.30f * (float)Re;
    out.camDistance = 2.27f * out.domainRadius;
    out.camAzimuthDeg = 58.0f;
    out.camElevationDeg = 14.0f;
    out.vRef = std::max(30000.0f, 1.35f * p.impactSpeed);
    out.impactorMass = massM;
    out.impactorSpeed = p.impactSpeed;
    out.targetMass = massE;
    (void)NE; (void)NM;
    return true;
}

bool buildScenario(const SimParams& p, SimInitData& out, char* err, int errLen) {
    char tmp[256];
    if (!err) { err = tmp; errLen = sizeof(tmp); }
    if (errLen > 0) err[0] = 0;
    if (p.scenario == SCEN_MOON_EARTH) return buildGlobalMoonEarth(p, out, err, errLen);
    if (p.scenario >= 0 && p.scenario < SCEN_COUNT) return buildRegional(p, out, err, errLen);
    snprintf(err, errLen, "Unknown scenario.");
    return false;
}
