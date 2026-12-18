// CUDA SPH impact simulator: density, Tillotson EOS, artificial viscosity,
// von Mises strength with damage, dense-level Barnes-Hut self-gravity, stats.
#include <cuda_runtime.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <vector>
#include <string>
#include <algorithm>
#include "sim.h"

#define CUDA_CHECK(call) do { cudaError_t e__ = (call); if (e__ != cudaSuccess) { char b__[256]; snprintf(b__, sizeof(b__), "%s:%d CUDA error: %s", __FILE__, __LINE__, cudaGetErrorString(e__)); if (!err.empty()) err = b__; return false; } } while (0)
#define CUDA_CHECK_V(call) do { cudaError_t e__ = (call); if (e__ != cudaSuccess) { fprintf(stderr, "CUDA error %s at %s:%d\n", cudaGetErrorString(e__), __FILE__, __LINE__); } } while (0)

#define PI_F 3.14159265358979f
#define INV_PI 0.31830988618379f
#define G_F 6.67408e-11f
#define AV_ALPHA 1.5f
#define AV_BETA 2.0f
#define CFL_FACTOR 0.30f
static const double G_CONST = 6.67408e-11;
static const int MAX_CELLS_DIM = 64;
static const int MAX_CELLS = MAX_CELLS_DIM * MAX_CELLS_DIM * MAX_CELLS_DIM;
static const int MAX_GRAV_DEPTH = 8;
static const int GRAV_CELLS = 19173961; // sum_{l=0..8} 8^l

__constant__ MatParams c_mat[MAT_COUNT];

struct Particle {
    float x, y, z;
    float vx, vy, vz;
    float ax, ay, az;
    float gx, gy, gz;      // gravity acceleration (self + central)
    float mass, rho, u, u0, du, P, cs, h, visR, damage;
    float sxx, syy, szz, sxy, sxz, syz;
    float phiSelf, phiCent;
    int mat;
    int fixed;
};

struct Grid {
    float xmin, ymin, zmin, cell, invCell;
    int nx, ny, nz, ncell;
};

struct GravityParams {
    float rootMinX, rootMinY, rootMinZ, rootSize, invRootSize;
    float theta, eps;
    float GMcentral, cx, cy, cz;
    int depth;
    int doTree;
    int offset[MAX_GRAV_DEPTH + 2];
};

struct DevStats {
    double ke, ie, peSelf, peCent, momx, momy, momz, ejected, escaped, mass, time;
    unsigned long long steps;
    int maxT, maxP, maxV, maxRho;
    double slab[6];
    double pad0, pad1, pad2, pad3, pad4, pad5;
};

// ---------------------------------------------------------------------------
// EOS and kernel helpers (device)
// ---------------------------------------------------------------------------
__device__ __forceinline__ float tillotsonP(float rho, float u, const MatParams& m) {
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

__device__ __forceinline__ float soundSpeed(float rho, float u, float P, const MatParams& m) {
    float dr = rho * 1.0e-3f + 1.0e-3f;
    float dPdr = (tillotsonP(rho + dr, u, m) - tillotsonP(fmaxf(rho - dr, 1.0f), u, m)) / (rho + dr - fmaxf(rho - dr, 1.0f));
    float du = fmaxf(fabsf(u) * 1.0e-3f, 1.0f);
    float uHi = u + du;
    float uLo = fmaxf(u - du, 0.0f);
    float dPdu = (tillotsonP(rho, uHi, m) - tillotsonP(rho, uLo, m)) / (uHi - uLo);
    float c2 = dPdr + P / (rho * rho) * dPdu;
    return sqrtf(fmaxf(c2, 1.0f));
}

__device__ __forceinline__ float strengthY(float P, float u, float damage, const MatParams& m) {
    float Pt = fmaxf(P, 0.0f);
    float Y = m.Y0 + m.muF * Pt;
    if (Y > m.Ymax) Y = m.Ymax;
    float uS = 0.35f * m.Eiv, uL = 0.85f * m.Eiv;
    float therm = 1.0f - (u - uS) / (uL - uS);
    if (therm > 1.0f) therm = 1.0f;
    if (therm < 0.02f) therm = 0.02f;
    return (1.0f - damage) * Y * therm;
}

__device__ __forceinline__ float kernelW(float q) {
    if (q >= 2.0f) return 0.0f;
    if (q < 1.0f) return 1.0f - 1.5f * q * q + 0.75f * q * q * q;
    float t = 2.0f - q;
    return 0.25f * t * t * t;
}

__device__ __forceinline__ float kernelDwdq(float q) {
    if (q >= 2.0f) return 0.0f;
    if (q < 1.0f) return -3.0f * q + 2.25f * q * q;
    float t = 2.0f - q;
    return -0.75f * t * t;
}

// ---------------------------------------------------------------------------
// Neighbor grid kernels
// ---------------------------------------------------------------------------
__global__ void bboxKernel(const Particle* p, int N, float* bbox) {
    __shared__ float mnx[256], mny[256], mnz[256], mxx[256], mxy[256], mxz[256];
    int tid = threadIdx.x;
    float lx0 = 3.4e38f, ly0 = 3.4e38f, lz0 = 3.4e38f;
    float lx1 = -3.4e38f, ly1 = -3.4e38f, lz1 = -3.4e38f;
    for (int i = tid; i < N; i += blockDim.x) {
        float x = p[i].x, y = p[i].y, z = p[i].z;
        lx0 = fminf(lx0, x); ly0 = fminf(ly0, y); lz0 = fminf(lz0, z);
        lx1 = fmaxf(lx1, x); ly1 = fmaxf(ly1, y); lz1 = fmaxf(lz1, z);
    }
    mnx[tid] = lx0; mny[tid] = ly0; mnz[tid] = lz0;
    mxx[tid] = lx1; mxy[tid] = ly1; mxz[tid] = lz1;
    __syncthreads();
    for (int s = blockDim.x / 2; s > 0; s >>= 1) {
        if (tid < s) {
            mnx[tid] = fminf(mnx[tid], mnx[tid + s]); mny[tid] = fminf(mny[tid], mny[tid + s]); mnz[tid] = fminf(mnz[tid], mnz[tid + s]);
            mxx[tid] = fmaxf(mxx[tid], mxx[tid + s]); mxy[tid] = fmaxf(mxy[tid], mxy[tid + s]); mxz[tid] = fmaxf(mxz[tid], mxz[tid + s]);
        }
        __syncthreads();
    }
    if (tid == 0) {
        bbox[0] = mnx[0]; bbox[1] = mny[0]; bbox[2] = mnz[0];
        bbox[3] = mxx[0]; bbox[4] = mxy[0]; bbox[5] = mxz[0];
    }
}

__global__ void gridSetupKernel(const float* bbox, float Hmax, Grid* g) {
    if (threadIdx.x != 0 || blockIdx.x != 0) return;
    float cell = 2.0f * Hmax;
    float xmin = bbox[0] - 1.0e-3f * cell, ymin = bbox[1] - 1.0e-3f * cell, zmin = bbox[2] - 1.0e-3f * cell;
    float ex = bbox[3] - xmin, ey = bbox[4] - ymin, ez = bbox[5] - zmin;
    int nx = (int)ceilf(ex / cell), ny = (int)ceilf(ey / cell), nz = (int)ceilf(ez / cell);
    if (nx < 1) nx = 1; if (ny < 1) ny = 1; if (nz < 1) nz = 1;
    if (nx > MAX_CELLS_DIM) nx = MAX_CELLS_DIM;
    if (ny > MAX_CELLS_DIM) ny = MAX_CELLS_DIM;
    if (nz > MAX_CELLS_DIM) nz = MAX_CELLS_DIM;
    g->xmin = xmin; g->ymin = ymin; g->zmin = zmin;
    g->cell = cell; g->invCell = 1.0f / cell;
    g->nx = nx; g->ny = ny; g->nz = nz;
    g->ncell = nx * ny * nz;
}

__device__ __forceinline__ int cellOf(const Grid& g, float x, float y, float z) {
    int ix = (int)((x - g.xmin) * g.invCell);
    int iy = (int)((y - g.ymin) * g.invCell);
    int iz = (int)((z - g.zmin) * g.invCell);
    if (ix < 0) ix = 0; if (ix >= g.nx) ix = g.nx - 1;
    if (iy < 0) iy = 0; if (iy >= g.ny) iy = g.ny - 1;
    if (iz < 0) iz = 0; if (iz >= g.nz) iz = g.nz - 1;
    return ix + g.nx * (iy + g.ny * iz);
}

__global__ void zeroCountsKernel(int* counts, const Grid* g) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    int n = g->ncell;
    if (i < n) counts[i] = 0;
}

__global__ void countKernel(const Particle* p, int N, const Grid* g, int* counts) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= N) return;
    int c = cellOf(*g, p[i].x, p[i].y, p[i].z);
    atomicAdd(&counts[c], 1);
}

// Exclusive scan of counts with one block (1024 threads), chunked Hillis-Steele.
__global__ void prefixKernel(const int* counts, int* starts, int* cursor, const Grid* g) {
    __shared__ int sh[1024];
    int tid = threadIdx.x;
    int n = g->ncell;
    int running = 0;
    for (int base = 0; base < n; base += 1024) {
        int pos = base + tid;
        int c = (pos < n) ? counts[pos] : 0;
        sh[tid] = c;
        __syncthreads();
        for (int off = 1; off < 1024; off <<= 1) {
            int v = (tid >= off) ? sh[tid - off] : 0;
            __syncthreads();
            sh[tid] += v;
            __syncthreads();
        }
        int excl = running + sh[tid] - c;
        if (pos < n) { starts[pos] = excl; cursor[pos] = excl; }
        running += sh[1023];
        __syncthreads();
    }
}

__global__ void scatterKernel(const Particle* p, int N, const Grid* g, int* cursor, int* sortedIdx) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= N) return;
    int c = cellOf(*g, p[i].x, p[i].y, p[i].z);
    int pos = atomicAdd(&cursor[c], 1);
    sortedIdx[pos] = i;
}

// ---------------------------------------------------------------------------
// Density + EOS kernel
// ---------------------------------------------------------------------------
__global__ void densityKernel(Particle* p, const int* sortedIdx, const int* starts, const int* counts, const Grid* g, int N) {
    int idx = blockIdx.x * blockDim.x + threadIdx.x;
    if (idx >= N) return;
    int i = sortedIdx[idx];
    Particle pi = p[i];
    int cix = (int)((pi.x - g->xmin) * g->invCell);
    int ciy = (int)((pi.y - g->ymin) * g->invCell);
    int ciz = (int)((pi.z - g->zmin) * g->invCell);
    if (cix < 0) cix = 0; if (cix >= g->nx) cix = g->nx - 1;
    if (ciy < 0) ciy = 0; if (ciy >= g->ny) ciy = g->ny - 1;
    if (ciz < 0) ciz = 0; if (ciz >= g->nz) ciz = g->nz - 1;
    float rho = 0.0f;
    for (int dz = -1; dz <= 1; ++dz) {
        int zz = ciz + dz; if (zz < 0 || zz >= g->nz) continue;
        for (int dy = -1; dy <= 1; ++dy) {
            int yy = ciy + dy; if (yy < 0 || yy >= g->ny) continue;
            for (int dx = -1; dx <= 1; ++dx) {
                int xx = cix + dx; if (xx < 0 || xx >= g->nx) continue;
                int c = xx + g->nx * (yy + g->ny * zz);
                int s = starts[c], e = s + counts[c];
                for (int k = s; k < e; ++k) {
                    int j = sortedIdx[k];
                    float rx = pi.x - p[j].x, ry = pi.y - p[j].y, rz = pi.z - p[j].z;
                    float r2 = rx * rx + ry * ry + rz * rz;
                    float h = 0.5f * (pi.h + p[j].h);
                    float q = sqrtf(r2) / h;
                    if (q >= 2.0f) continue;
                    float w = kernelW(q) * INV_PI / (h * h * h);
                    rho += p[j].mass * w;
                }
            }
        }
    }
    if (rho < 1.0f) rho = 1.0f;
    const MatParams& m = c_mat[pi.mat];
    float P = tillotsonP(rho, pi.u, m);
    if (P < 0.0f) {
        float Y = strengthY(0.0f, pi.u, pi.damage, m);
        float floorP = -fminf(Y, 1.0e6f);
        if (P < floorP) P = floorP;
    }
    pi.rho = rho;
    pi.P = P;
    pi.cs = soundSpeed(rho, pi.u, P, m);
    p[i] = pi;
}

// ---------------------------------------------------------------------------
// SPH force kernel (pressure + artificial viscosity + strength + heating)
// ---------------------------------------------------------------------------
__global__ void forceKernel(Particle* p, const int* sortedIdx, const int* starts, const int* counts, const Grid* g, int N, const float* dtDev) {
    int idx = blockIdx.x * blockDim.x + threadIdx.x;
    if (idx >= N) return;
    float dt = *dtDev;
    int i = sortedIdx[idx];
    Particle pi = p[i];
    if (pi.fixed) {
        pi.ax = 0.0f; pi.ay = 0.0f; pi.az = 0.0f; pi.du = 0.0f;
        p[i] = pi;
        return;
    }
    int cix = (int)((pi.x - g->xmin) * g->invCell);
    int ciy = (int)((pi.y - g->ymin) * g->invCell);
    int ciz = (int)((pi.z - g->zmin) * g->invCell);
    if (cix < 0) cix = 0; if (cix >= g->nx) cix = g->nx - 1;
    if (ciy < 0) ciy = 0; if (ciy >= g->ny) ciy = g->ny - 1;
    if (ciz < 0) ciz = 0; if (ciz >= g->nz) ciz = g->nz - 1;

    float ax = 0.0f, ay = 0.0f, az = 0.0f, du = 0.0f;
    float Lxx = 0, Lxy = 0, Lxz = 0, Lyx = 0, Lyy = 0, Lyz = 0, Lzx = 0, Lzy = 0, Lzz = 0;
    const float rhoi = pi.rho, Pi = pi.P, ci = pi.cs, hi = pi.h;
    const float invRhoi2 = 1.0f / (rhoi * rhoi);
    const float sixx = pi.sxx * invRhoi2, siyy = pi.syy * invRhoi2, sizz = pi.szz * invRhoi2;
    const float sixy = pi.sxy * invRhoi2, sixz = pi.sxz * invRhoi2, siyz = pi.syz * invRhoi2;

    for (int dz = -1; dz <= 1; ++dz) {
        int zz = ciz + dz; if (zz < 0 || zz >= g->nz) continue;
        for (int dy = -1; dy <= 1; ++dy) {
            int yy = ciy + dy; if (yy < 0 || yy >= g->ny) continue;
            for (int dx = -1; dx <= 1; ++dx) {
                int xx = cix + dx; if (xx < 0 || xx >= g->nx) continue;
                int c = xx + g->nx * (yy + g->ny * zz);
                int s = starts[c], e = s + counts[c];
                for (int k = s; k < e; ++k) {
                    int j = sortedIdx[k];
                    if (j == i) continue;
                    Particle pj = p[j];
                    float rx = pi.x - pj.x, ry = pi.y - pj.y, rz = pi.z - pj.z;
                    float r2 = rx * rx + ry * ry + rz * rz;
                    if (r2 < 1.0e-12f) continue;
                    float h = 0.5f * (hi + pj.h);
                    float q2 = r2 / (h * h);
                    if (q2 >= 4.0f) continue;
                    float r = sqrtf(r2);
                    float q = r / h;
                    float invH = 1.0f / h;
                    float invH3 = invH * invH * invH;
                    float invH4 = invH3 * invH;
                    float fac = kernelDwdq(q) * INV_PI * invH4 / r;
                    float gxw = fac * rx, gyw = fac * ry, gzw = fac * rz;

                    float rhoj = pj.rho;
                    float vdx = pi.vx - pj.vx, vdy = pi.vy - pj.vy, vdz = pi.vz - pj.vz;
                    float vdotr = vdx * rx + vdy * ry + vdz * rz;
                    float pij = 0.0f;
                    if (vdotr < 0.0f) {
                        float mu = h * vdotr / (r2 + 0.01f * h * h);
                        pij = (-AV_ALPHA * 0.5f * (ci + pj.cs) * mu + AV_BETA * mu * mu) / (0.5f * (rhoi + rhoj));
                    }
                    float term = Pi * invRhoi2 + pj.P / (rhoj * rhoj) + pij;
                    float mj = pj.mass;

                    ax -= mj * term * gxw;
                    ay -= mj * term * gyw;
                    az -= mj * term * gzw;

                    float invRhoj2 = 1.0f / (rhoj * rhoj);
                    float sxx = sixx + pj.sxx * invRhoj2;
                    float syy = siyy + pj.syy * invRhoj2;
                    float szz = sizz + pj.szz * invRhoj2;
                    float sxy = sixy + pj.sxy * invRhoj2;
                    float sxz = sixz + pj.sxz * invRhoj2;
                    float syz = siyz + pj.syz * invRhoj2;
                    ax += mj * (sxx * gxw + sxy * gyw + sxz * gzw);
                    ay += mj * (sxy * gxw + syy * gyw + syz * gzw);
                    az += mj * (sxz * gxw + syz * gyw + szz * gzw);

                    du += 0.5f * mj * term * (vdx * gxw + vdy * gyw + vdz * gzw);

                    float mv = mj / rhoj;
                    float wx = -vdx, wy = -vdy, wz = -vdz;
                    Lxx += mv * wx * gxw; Lxy += mv * wx * gyw; Lxz += mv * wx * gzw;
                    Lyx += mv * wy * gxw; Lyy += mv * wy * gyw; Lyz += mv * wy * gzw;
                    Lzx += mv * wz * gxw; Lzy += mv * wz * gyw; Lzz += mv * wz * gzw;
                }
            }
        }
    }

    // ---- Stress update (Jaumann rate + von Mises plasticity + damage) ----
    const MatParams& m = c_mat[pi.mat];
    float exx = Lxx, eyy = Lyy, ezz = Lzz;
    float exy = 0.5f * (Lxy + Lyx), exz = 0.5f * (Lxz + Lzx), eyz = 0.5f * (Lyz + Lzy);
    float tr3 = (exx + eyy + ezz) * (1.0f / 3.0f);
    float w1 = 0.5f * (Lxy - Lyx), w2 = 0.5f * (Lxz - Lzx), w3 = 0.5f * (Lyz - Lzy);
    float Om[9] = {0.0f, w1, w2, -w1, 0.0f, w3, -w2, -w3, 0.0f};
    float Sm[9] = {pi.sxx, pi.sxy, pi.sxz, pi.sxy, pi.syy, pi.syz, pi.sxz, pi.syz, pi.szz};
    float R[9];
    for (int a = 0; a < 3; ++a) {
        for (int b = 0; b < 3; ++b) {
            float s = 0.0f;
            for (int c = 0; c < 3; ++c) s += Om[a * 3 + c] * Sm[c * 3 + b] - Sm[a * 3 + c] * Om[c * 3 + b];
            R[a * 3 + b] = s;
        }
    }
    float twoG = 2.0f * m.G;
    float nxx = pi.sxx + dt * (twoG * (exx - tr3) + R[0]);
    float nyy = pi.syy + dt * (twoG * (eyy - tr3) + R[4]);
    float nzz = pi.szz + dt * (twoG * (ezz - tr3) + R[8]);
    float nxy = pi.sxy + dt * (twoG * exy + R[1]);
    float nxz = pi.sxz + dt * (twoG * exz + R[2]);
    float nyz = pi.syz + dt * (twoG * eyz + R[5]);

    float seq = sqrtf(1.5f * (nxx * nxx + nyy * nyy + nzz * nzz + 2.0f * (nxy * nxy + nxz * nxz + nyz * nyz)));
    float damage = pi.damage;
    float Y = strengthY(Pi, pi.u, damage, m);
    if (Y <= 0.0f) {
        nxx = nyy = nzz = nxy = nxz = nyz = 0.0f;
    } else if (seq > Y) {
        float ratio = Y / seq;
        nxx *= ratio; nyy *= ratio; nzz *= ratio; nxy *= ratio; nxz *= ratio; nyz *= ratio;
        float deps = (seq - Y) / (3.0f * m.G);
        damage += deps / m.epsF;
        if (damage > 1.0f) damage = 1.0f;
        du += Y * deps / rhoi;
    }

    pi.sxx = nxx; pi.syy = nyy; pi.szz = nzz; pi.sxy = nxy; pi.sxz = nxz; pi.syz = nyz;
    pi.damage = damage;
    pi.ax = ax + pi.gx; pi.ay = ay + pi.gy; pi.az = az + pi.gz;
    pi.du = du;
    p[i] = pi;
}

// ---------------------------------------------------------------------------
// Kick-drift (KDK leapfrog first half)
// ---------------------------------------------------------------------------
__global__ void kickDriftKernel(Particle* p, int N, const float* dtDev) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= N) return;
    float dt = *dtDev;
    Particle pi = p[i];
    if (pi.fixed) return;
    float hdt = 0.5f * dt;
    pi.vx += pi.ax * hdt; pi.vy += pi.ay * hdt; pi.vz += pi.az * hdt;
    pi.u += pi.du * hdt;
    if (pi.u < 0.0f) pi.u = 0.0f;
    pi.x += pi.vx * dt; pi.y += pi.vy * dt; pi.z += pi.vz * dt;
    p[i] = pi;
}

// ---------------------------------------------------------------------------
// Self-gravity: dense-level Barnes-Hut (levels 0..depth, 8^l cells at level l)
// ---------------------------------------------------------------------------
__global__ void gravityBuildKernel(const Particle* p, int N, const GravityParams* gp, float* gmass, float* gcx, float* gcy, float* gcz) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= N) return;
    const Particle& pi = p[i];
    float fx = (pi.x - gp->rootMinX) * gp->invRootSize;
    float fy = (pi.y - gp->rootMinY) * gp->invRootSize;
    float fz = (pi.z - gp->rootMinZ) * gp->invRootSize;
    float m = pi.mass;
    int depth = gp->depth;
    for (int l = 0; l <= depth; ++l) {
        int n = 1 << l;
        int ix = (int)(fx * n), iy = (int)(fy * n), iz = (int)(fz * n);
        if (ix < 0) ix = 0; if (ix >= n) ix = n - 1;
        if (iy < 0) iy = 0; if (iy >= n) iy = n - 1;
        if (iz < 0) iz = 0; if (iz >= n) iz = n - 1;
        int idx = gp->offset[l] + ix + n * (iy + n * iz);
        atomicAdd(&gmass[idx], m);
        atomicAdd(&gcx[idx], m * pi.x);
        atomicAdd(&gcy[idx], m * pi.y);
        atomicAdd(&gcz[idx], m * pi.z);
    }
}

__device__ __forceinline__ float3 gravityWalk(const Particle& pi, const GravityParams& gp,
                                              const float* gmass, const float* gcx, const float* gcy, const float* gcz,
                                              float* phiOut) {
    int stLev[64], stIdx[64];
    int sp = 0;
    stLev[sp] = 0; stIdx[sp] = 0; ++sp;
    float ax = 0.0f, ay = 0.0f, az = 0.0f, phi = 0.0f;
    const float eps2 = gp.eps * gp.eps;
    const int depth = gp.depth;
    const float theta = gp.theta;
    while (sp > 0) {
        --sp;
        int lev = stLev[sp];
        int mIn = stIdx[sp];
        int idx = gp.offset[lev] + mIn;
        float mass = gmass[idx];
        if (mass == 0.0f) continue;
        float inv = 1.0f / (float)(1 << lev);
        int n = 1 << lev;
        int ix = mIn % n;
        int t = mIn / n;
        int iy = t % n;
        int iz = t / n;
        float cs = gp.rootSize * inv;
        float cx = gp.rootMinX + (ix + 0.5f) * cs;
        float cy = gp.rootMinY + (iy + 0.5f) * cs;
        float cz = gp.rootMinZ + (iz + 0.5f) * cs;
        float dx = cx - pi.x, dy = cy - pi.y, dz = cz - pi.z;
        float r2 = dx * dx + dy * dy + dz * dz + eps2;
        float r = sqrtf(r2);
        if (lev == depth || r > cs * theta) {
            float invMass = 1.0f / mass;
            float mx = gcx[idx] * invMass - pi.x;
            float my = gcy[idx] * invMass - pi.y;
            float mz = gcz[idx] * invMass - pi.z;
            float d2 = mx * mx + my * my + mz * mz + eps2;
            float d = sqrtf(d2);
            float f = G_F * mass / (d2 * d);
            ax += f * mx; ay += f * my; az += f * mz;
            phi -= G_F * mass / d;
        } else {
            int nl = lev + 1;
            int n2 = 1 << nl;
            int b = mIn * 2;
            int ix0 = (b % n) * 2;
            int t2 = b / n;
            int iy0 = (t2 % n) * 2;
            int iz0 = (t2 / n) * 2;
            int base = gp.offset[nl];
            for (int c = 0; c < 8; ++c) {
                int jx = ix0 + (c & 1);
                int jy = iy0 + ((c >> 1) & 1);
                int jz = iz0 + ((c >> 2) & 1);
                int cidx = base + jx + n2 * (jy + n2 * jz);
                if (gmass[cidx] != 0.0f && sp < 62) {
                    stLev[sp] = nl;
                    stIdx[sp] = jx + n2 * (jy + n2 * jz);
                    ++sp;
                }
            }
        }
    }
    *phiOut = phi;
    return make_float3(ax, ay, az);
}

__global__ void gravityKernel(Particle* p, int N, const GravityParams* gp,
                              const float* gmass, const float* gcx, const float* gcy, const float* gcz) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= N) return;
    Particle pi = p[i];
    float phiSelf = 0.0f;
    float3 g = make_float3(0.0f, 0.0f, 0.0f);
    if (gp->doTree) g = gravityWalk(pi, *gp, gmass, gcx, gcy, gcz, &phiSelf);
    float phiCent = 0.0f;
    if (gp->GMcentral > 0.0f) {
        float dx = pi.x - gp->cx, dy = pi.y - gp->cy, dz = pi.z - gp->cz;
        float r2 = dx * dx + dy * dy + dz * dz;
        float r = sqrtf(r2) + 1.0f;
        float f = -gp->GMcentral / (r2 * r);
        g.x += f * dx; g.y += f * dy; g.z += f * dz;
        phiCent = -gp->GMcentral / r;
    }
    pi.gx = g.x; pi.gy = g.y; pi.gz = g.z;
    pi.phiSelf = phiSelf; pi.phiCent = phiCent;
    p[i] = pi;
}

// ---------------------------------------------------------------------------
// Time step control
// ---------------------------------------------------------------------------
__global__ void cflKernel(const Particle* p, int N, float* dtOut) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= N) return;
    const Particle& pi = p[i];
    if (pi.fixed) return;
    float vmag = sqrtf(pi.vx * pi.vx + pi.vy * pi.vy + pi.vz * pi.vz);
    float amag = sqrtf(pi.ax * pi.ax + pi.ay * pi.ay + pi.az * pi.az);
    float dt1 = CFL_FACTOR * pi.h / (pi.cs + vmag + 1.0e-3f);
    float dt2 = 0.25f * sqrtf(pi.h / (amag + 1.0e-6f));
    float dt = fminf(dt1, dt2);
    if (dt < 1.0e-7f) dt = 1.0e-7f;
    atomicMin((int*)dtOut, __float_as_int(dt));
}

__global__ void advanceTimeKernel(const float* dtDev, double* timePtr, unsigned long long* stepsPtr) {
    if (threadIdx.x == 0 && blockIdx.x == 0) {
        *timePtr += (double)(*dtDev);
        *stepsPtr += 1;
    }
}

// ---------------------------------------------------------------------------
// Statistics
// ---------------------------------------------------------------------------
__device__ __forceinline__ void atomicAddD(double* address, double val) {
    atomicAdd(address, val);
}

__global__ void statsKernel(const Particle* p, int N, DevStats* st, int globalMode, float surfaceZ, float blockD) {
    __shared__ double ske[256], sie[256], sse[256], sce[256], smx[256], smy[256], smz[256], sej[256], ses[256], smass[256];
    __shared__ float smt[256], smp[256], smv[256], smr[256];
    int tid = threadIdx.x;
    double ke = 0, ie = 0, peS = 0, peC = 0, mx = 0, my = 0, mz = 0, ej = 0, es = 0, mm = 0;
    float mt = 0, mp = 0, mv = 0, mr = 0;
    double sl[6] = {0, 0, 0, 0, 0, 0};
    for (int i = blockIdx.x * blockDim.x + tid; i < N; i += blockDim.x * gridDim.x) {
        Particle pi = p[i];
        double m = (double)pi.mass;
        if (blockD > 0.0f) {
            int si = (int)((surfaceZ - pi.z) / (blockD / 6.0f));
            if (si < 0) si = 0;
            if (si > 5) si = 5;
            sl[si] += m * (double)pi.u + 0.5 * m * ((double)pi.vx * pi.vx + (double)pi.vy * pi.vy + (double)pi.vz * pi.vz);
        }
        double vx = pi.vx, vy = pi.vy, vz = pi.vz;
        double v2 = vx * vx + vy * vy + vz * vz;
        ke += 0.5 * m * v2;
        ie += m * (double)pi.u;
        peS += m * (double)pi.phiSelf;
        peC += m * (double)pi.phiCent;
        mx += m * vx; my += m * vy; mz += m * vz;
        mm += m;
        if (!pi.fixed) {
            double E = 0.5 * v2 + (double)pi.phiSelf + (double)pi.phiCent;
            if (E > 0.0) es += m;
            bool ejecta;
            if (globalMode) {
                double r = sqrt((double)pi.x * pi.x + (double)pi.y * pi.y + (double)pi.z * pi.z);
                ejecta = r > (double)surfaceZ;
            } else {
                ejecta = pi.z > surfaceZ;
            }
            if (ejecta) ej += m;
        }
        const MatParams& mat = c_mat[pi.mat];
        float T = 300.0f + fmaxf(0.0f, pi.u - pi.u0) / mat.cv;
        mt = fmaxf(mt, T);
        mp = fmaxf(mp, fabsf(pi.P));
        float vmag = sqrtf((float)v2);
        mv = fmaxf(mv, vmag);
        mr = fmaxf(mr, pi.rho);
    }
    ske[tid] = ke; sie[tid] = ie; sse[tid] = peS; sce[tid] = peC;
    smx[tid] = mx; smy[tid] = my; smz[tid] = mz; sej[tid] = ej; ses[tid] = es; smass[tid] = mm;
    smt[tid] = mt; smp[tid] = mp; smv[tid] = mv; smr[tid] = mr;
    __syncthreads();
    for (int s = 128; s > 0; s >>= 1) {
        if (tid < s) {
            ske[tid] += ske[tid + s]; sie[tid] += sie[tid + s]; sse[tid] += sse[tid + s]; sce[tid] += sce[tid + s];
            smx[tid] += smx[tid + s]; smy[tid] += smy[tid + s]; smz[tid] += smz[tid + s];
            sej[tid] += sej[tid + s]; ses[tid] += ses[tid + s]; smass[tid] += smass[tid + s];
            smt[tid] = fmaxf(smt[tid], smt[tid + s]); smp[tid] = fmaxf(smp[tid], smp[tid + s]);
            smv[tid] = fmaxf(smv[tid], smv[tid + s]); smr[tid] = fmaxf(smr[tid], smr[tid + s]);
        }
        __syncthreads();
    }
    if (blockD > 0.0f) {
        for (int q = 0; q < 6; ++q) atomicAddD(&st->slab[q], sl[q]);
    }
    if (tid == 0) {
        atomicAddD(&st->ke, ske[0]); atomicAddD(&st->ie, sie[0]);
        atomicAddD(&st->peSelf, sse[0]); atomicAddD(&st->peCent, sce[0]);
        atomicAddD(&st->momx, smx[0]); atomicAddD(&st->momy, smy[0]); atomicAddD(&st->momz, smz[0]);
        atomicAddD(&st->ejected, sej[0]); atomicAddD(&st->escaped, ses[0]); atomicAddD(&st->mass, smass[0]);
        atomicMax(&st->maxT, __float_as_int(smt[0]));
        atomicMax(&st->maxP, __float_as_int(smp[0]));
        atomicMax(&st->maxV, __float_as_int(smv[0]));
        atomicMax(&st->maxRho, __float_as_int(smr[0]));
    }
}

// ---------------------------------------------------------------------------
// Render packing (colors computed on GPU)
// ---------------------------------------------------------------------------
__device__ __forceinline__ float clamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }

__device__ float3 cmapStops(float t, const float stops[5][3]) {
    t = clamp01(t) * 4.0f;
    int i = (int)t;
    if (i > 3) i = 3;
    float f = t - (float)i;
    const float* a = stops[i];
    const float* b = stops[i + 1];
    return make_float3(a[0] + (b[0] - a[0]) * f, a[1] + (b[1] - a[1]) * f, a[2] + (b[2] - a[2]) * f);
}

__device__ float3 cmapHot(float t) {
    static const float s[5][3] = {{0.05f, 0.02f, 0.01f}, {0.45f, 0.05f, 0.02f}, {0.95f, 0.30f, 0.05f}, {1.00f, 0.75f, 0.25f}, {1.00f, 1.00f, 0.92f}};
    return cmapStops(t, s);
}
__device__ float3 cmapInferno(float t) {
    static const float s[5][3] = {{0.02f, 0.01f, 0.10f}, {0.22f, 0.05f, 0.42f}, {0.62f, 0.14f, 0.47f}, {0.95f, 0.42f, 0.12f}, {1.00f, 0.95f, 0.60f}};
    return cmapStops(t, s);
}
__device__ float3 cmapTurbo(float t) {
    static const float s[5][3] = {{0.10f, 0.12f, 0.55f}, {0.10f, 0.65f, 0.90f}, {0.25f, 0.85f, 0.35f}, {0.98f, 0.80f, 0.15f}, {0.80f, 0.12f, 0.05f}};
    return cmapStops(t, s);
}
__device__ float3 cmapPressure(float t) {
    static const float s[5][3] = {{0.08f, 0.15f, 0.45f}, {0.10f, 0.55f, 0.80f}, {0.65f, 0.85f, 0.35f}, {0.98f, 0.80f, 0.20f}, {1.00f, 0.98f, 0.90f}};
    return cmapStops(t, s);
}
__device__ float3 cmapDamage(float t) {
    static const float s[5][3] = {{0.68f, 0.65f, 0.58f}, {0.85f, 0.55f, 0.35f}, {0.95f, 0.35f, 0.12f}, {0.85f, 0.12f, 0.05f}, {0.45f, 0.02f, 0.02f}};
    return cmapStops(t, s);
}

__global__ void packRenderKernel(const Particle* p, int N, RenderParams rp, float* outPR, float* outCol) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= N) return;
    const Particle& pi = p[i];
    const MatParams& m = c_mat[pi.mat];
    float4 pr = make_float4(pi.x, pi.y, pi.z, pi.visR * rp.radiusScale);
    float3 c = make_float3(0.6f, 0.6f, 0.6f);
    float emission = 0.0f;
    switch (rp.colorMode) {
        case 0: { // temperature from shock heating (cold rock keeps its material colour)
            float T = 300.0f + fmaxf(0.0f, pi.u - pi.u0) / m.cv;
            float t = clamp01((log10f(T) - 2.4771f) / (6.0f - 2.4771f));
            float3 base = make_float3(m.cr, m.cg, m.cb);
            float heat = clamp01((t - 0.06f) / 0.20f);
            float3 hot = cmapHot(t);
            c = make_float3(base.x + (hot.x - base.x) * heat, base.y + (hot.y - base.y) * heat, base.z + (hot.z - base.z) * heat);
            emission = heat * (0.45f + 0.55f * t);
            break;
        }
        case 1: { // pressure (signed log)
            if (pi.P >= 0.0f) {
                float t = clamp01((log10f(pi.P + 1.0f) - 5.0f) / 6.5f);
                c = cmapPressure(t);
            } else {
                float t = clamp01((log10f(-pi.P + 1.0f) - 3.0f) / 4.5f);
                c = make_float3(0.10f + 0.25f * t, 0.25f + 0.35f * t, 0.85f + 0.15f * t);
            }
            break;
        }
        case 2: { // density
            float t = clamp01((log10f(pi.rho) - 1.2f) / (4.2f - 1.2f));
            c = cmapInferno(t);
            break;
        }
        case 3: { // velocity
            float v = sqrtf(pi.vx * pi.vx + pi.vy * pi.vy + pi.vz * pi.vz);
            float t = clamp01(v / (rp.vRef + 1.0f));
            c = cmapTurbo(t);
            break;
        }
        case 4: { // material
            c = make_float3(m.cr, m.cg, m.cb);
            break;
        }
        default: { // damage
            c = cmapDamage(pi.damage);
            break;
        }
    }
    outPR[i * 4 + 0] = pr.x; outPR[i * 4 + 1] = pr.y; outPR[i * 4 + 2] = pr.z; outPR[i * 4 + 3] = pr.w;
    outCol[i * 4 + 0] = c.x; outCol[i * 4 + 1] = c.y; outCol[i * 4 + 2] = c.z; outCol[i * 4 + 3] = emission;
}

// ---------------------------------------------------------------------------
// Host side: Sim::Impl
// ---------------------------------------------------------------------------
static inline float intAsFloatHost(int i) { float f; memcpy(&f, &i, sizeof(float)); return f; }
struct Sim::Impl {
    int N = 0;
    Particle* d_p = nullptr;
    int* d_sorted = nullptr;
    int* d_counts = nullptr;
    int* d_starts = nullptr;
    int* d_cursor = nullptr;
    float* d_bbox = nullptr;
    Grid* d_grid = nullptr;
    GravityParams gp;
    float* d_gmass = nullptr;
    float* d_gcx = nullptr;
    float* d_gcy = nullptr;
    float* d_gcz = nullptr;
    DevStats* d_stats = nullptr;
    float* d_dt = nullptr;
    double* d_time = nullptr;
    unsigned long long* d_steps = nullptr;
    float* d_pr = nullptr;
    float* d_col = nullptr;
    float* h_pr = nullptr;
    float* h_col = nullptr;
    GravityParams* d_gp = nullptr;
    double impactorMass = 0.0;
    double impactorSpeed = 0.0;
    float Hmax = 1.0f, Hmin = 1.0f;
    bool globalMode = false;
    float surfaceZ = 0.0f;
    float blockD = 0.0f;
    float fovScaleVRef = 30000.0f;
    size_t gravAllocCells = GRAV_CELLS;
};

Sim::Sim() {}
Sim::~Sim() { shutdown(); }

void Sim::shutdown() {
    if (!m_impl) return;
    Impl* im = m_impl;
    cudaDeviceSynchronize();
    if (im->d_p) cudaFree(im->d_p);
    if (im->d_sorted) cudaFree(im->d_sorted);
    if (im->d_counts) cudaFree(im->d_counts);
    if (im->d_starts) cudaFree(im->d_starts);
    if (im->d_cursor) cudaFree(im->d_cursor);
    if (im->d_bbox) cudaFree(im->d_bbox);
    if (im->d_grid) cudaFree(im->d_grid);
    if (im->d_gmass) cudaFree(im->d_gmass);
    if (im->d_gcx) cudaFree(im->d_gcx);
    if (im->d_gcy) cudaFree(im->d_gcy);
    if (im->d_gcz) cudaFree(im->d_gcz);
    if (im->d_stats) cudaFree(im->d_stats);
    if (im->d_dt) cudaFree(im->d_dt);
    if (im->d_time) cudaFree(im->d_time);
    if (im->d_steps) cudaFree(im->d_steps);
    if (im->d_pr) cudaFree(im->d_pr);
    if (im->d_col) cudaFree(im->d_col);
    if (im->h_pr) cudaFreeHost(im->h_pr);
    if (im->h_col) cudaFreeHost(im->h_col);
    if (im->d_gp) cudaFree(im->d_gp);
    delete im;
    m_impl = nullptr;
    m_count = 0;
    m_hpr = nullptr;
    m_hcol = nullptr;
}

static void computeGravityOffsets(GravityParams& gp, int depth) {
    gp.depth = depth;
    unsigned int off = 0;
    for (int l = 0; l <= depth; ++l) {
        gp.offset[l] = (int)off;
        off += (1u << (3 * l));
    }
}

static void setGravityAccuracyParams(GravityParams& gp, int acc) {
    int depth = 8; float theta = 0.55f;
    if (acc <= 0) { depth = 7; theta = 0.70f; }
    else if (acc == 1) { depth = 8; theta = 0.55f; }
    else { depth = 8; theta = 0.40f; }
    computeGravityOffsets(gp, depth);
    gp.theta = theta;
}

bool Sim::init(const SimInitData& init, int gravityAccuracy, std::string& err) {
    shutdown();
    Impl* im = new Impl();
    m_impl = im;
    int N = (int)init.px.size();
    if (N <= 0) { err = "No particles."; shutdown(); return false; }
    im->N = N; m_count = N;
    im->globalMode = init.globalMode;
    im->surfaceZ = init.surfaceZ;
    im->blockD = init.blockD;
    im->fovScaleVRef = init.vRef;

    CUDA_CHECK(cudaMemcpyToSymbol(c_mat, getMaterials(), sizeof(MatParams) * MAT_COUNT));

    // gravity params
    double mnx = 1e300, mny = 1e300, mnz = 1e300, mxx = -1e300, mxy = -1e300, mxz = -1e300;
    float Hmax = 0.0f, Hmin = 1.0e30f;
    for (int i = 0; i < N; ++i) {
        mnx = std::min(mnx, (double)init.px[i]); mxx = std::max(mxx, (double)init.px[i]);
        mny = std::min(mny, (double)init.py[i]); mxy = std::max(mxy, (double)init.py[i]);
        mnz = std::min(mnz, (double)init.pz[i]); mxz = std::max(mxz, (double)init.pz[i]);
        Hmax = std::max(Hmax, init.h[i]);
        Hmin = std::min(Hmin, init.h[i]);
    }
    im->Hmax = Hmax; im->Hmin = Hmin;
    double cx = 0.5 * (mnx + mxx), cy = 0.5 * (mny + mxy), cz = 0.5 * (mnz + mxz);
    double half = 0.5 * std::max(mxx - mnx, std::max(mxy - mny, mxz - mnz)) * 1.03 + 1.0;
    if (half <= 0) half = 1.0;
    im->gp.rootMinX = (float)(cx - half); im->gp.rootMinY = (float)(cy - half); im->gp.rootMinZ = (float)(cz - half);
    im->gp.rootSize = (float)(2.0 * half);
    im->gp.invRootSize = 1.0f / im->gp.rootSize;
    im->gp.eps = 0.5f * Hmin;
    im->gp.GMcentral = (float)(G_CONST * init.centralMass);
    im->gp.cx = 0.0f; im->gp.cy = 0.0f; im->gp.cz = (float)init.centralZ;
    setGravityAccuracyParams(im->gp, gravityAccuracy);
    im->gp.doTree = init.globalMode ? 1 : 0;

    // device allocations
    CUDA_CHECK(cudaMalloc(&im->d_p, sizeof(Particle) * N));
    CUDA_CHECK(cudaMalloc(&im->d_sorted, sizeof(int) * N));
    CUDA_CHECK(cudaMalloc(&im->d_counts, sizeof(int) * MAX_CELLS));
    CUDA_CHECK(cudaMalloc(&im->d_starts, sizeof(int) * MAX_CELLS));
    CUDA_CHECK(cudaMalloc(&im->d_cursor, sizeof(int) * MAX_CELLS));
    CUDA_CHECK(cudaMalloc(&im->d_bbox, sizeof(float) * 6));
    CUDA_CHECK(cudaMalloc(&im->d_grid, sizeof(Grid)));
    CUDA_CHECK(cudaMalloc(&im->d_gmass, sizeof(float) * im->gravAllocCells));
    CUDA_CHECK(cudaMalloc(&im->d_gcx, sizeof(float) * im->gravAllocCells));
    CUDA_CHECK(cudaMalloc(&im->d_gcy, sizeof(float) * im->gravAllocCells));
    CUDA_CHECK(cudaMalloc(&im->d_gcz, sizeof(float) * im->gravAllocCells));
    CUDA_CHECK(cudaMalloc(&im->d_stats, sizeof(DevStats)));
    CUDA_CHECK(cudaMalloc(&im->d_dt, sizeof(float)));
    CUDA_CHECK(cudaMalloc(&im->d_time, sizeof(double)));
    CUDA_CHECK(cudaMalloc(&im->d_steps, sizeof(unsigned long long)));
    CUDA_CHECK(cudaMalloc(&im->d_pr, sizeof(float) * 4 * N));
    CUDA_CHECK(cudaMalloc(&im->d_col, sizeof(float) * 4 * N));
    CUDA_CHECK(cudaMallocHost(&im->h_pr, sizeof(float) * 4 * N));
    CUDA_CHECK(cudaMallocHost(&im->h_col, sizeof(float) * 4 * N));
    m_hpr = im->h_pr; m_hcol = im->h_col;

    std::vector<Particle> hp(N);
    memset(hp.data(), 0, sizeof(Particle) * N);
    for (int i = 0; i < N; ++i) {
        Particle& q = hp[i];
        q.x = init.px[i]; q.y = init.py[i]; q.z = init.pz[i];
        q.vx = init.vx[i]; q.vy = init.vy[i]; q.vz = init.vz[i];
        q.mass = init.mass[i];
        q.h = init.h[i];
        q.visR = init.visR[i];
        q.u = init.u0[i]; q.u0 = init.u0[i];
        q.rho = getMaterials()[init.mat[i]].rho0;
        q.mat = init.mat[i];
        q.fixed = init.fixed[i] ? 1 : 0;
    }
    CUDA_CHECK(cudaMemcpy(im->d_p, hp.data(), sizeof(Particle) * N, cudaMemcpyHostToDevice));
    CUDA_CHECK(cudaMemset(im->d_time, 0, sizeof(double)));
    CUDA_CHECK(cudaMemset(im->d_steps, 0, sizeof(unsigned long long)));
    CUDA_CHECK(cudaMemset(im->d_dt, 0x7f, sizeof(float)));

    CUDA_CHECK(cudaMalloc(&im->d_gp, sizeof(GravityParams)));
    CUDA_CHECK(cudaMemcpy(im->d_gp, &im->gp, sizeof(GravityParams), cudaMemcpyHostToDevice));
    im->impactorMass = init.impactorMass;
    im->impactorSpeed = init.impactorSpeed;

    int np = (N + 255) / 256;
    int nb = (MAX_CELLS + 255) / 256;
    GravityParams* dgp = im->d_gp;
    size_t gbytes = sizeof(float) * (size_t)im->gravAllocCells;

    // initial evaluation (dt = 0 for stress update)
    bboxKernel<<<1, 256>>>(im->d_p, N, im->d_bbox);
    gridSetupKernel<<<1, 1>>>(im->d_bbox, im->Hmax, im->d_grid);
    zeroCountsKernel<<<nb, 256>>>(im->d_counts, im->d_grid);
    countKernel<<<np, 256>>>(im->d_p, N, im->d_grid, im->d_counts);
    prefixKernel<<<1, 1024>>>(im->d_counts, im->d_starts, im->d_cursor, im->d_grid);
    scatterKernel<<<np, 256>>>(im->d_p, N, im->d_grid, im->d_cursor, im->d_sorted);
    cudaMemsetAsync(im->d_gmass, 0, gbytes);
    cudaMemsetAsync(im->d_gcx, 0, gbytes);
    cudaMemsetAsync(im->d_gcy, 0, gbytes);
    cudaMemsetAsync(im->d_gcz, 0, gbytes);
    gravityBuildKernel<<<np, 256>>>(im->d_p, N, dgp, im->d_gmass, im->d_gcx, im->d_gcy, im->d_gcz);
    gravityKernel<<<np, 256>>>(im->d_p, N, dgp, im->d_gmass, im->d_gcx, im->d_gcy, im->d_gcz);
    densityKernel<<<np, 256>>>(im->d_p, im->d_sorted, im->d_starts, im->d_counts, im->d_grid, N);
    cudaMemsetAsync(im->d_dt, 0, sizeof(float));
    forceKernel<<<np, 256>>>(im->d_p, im->d_sorted, im->d_starts, im->d_counts, im->d_grid, N, im->d_dt);
    cudaMemsetAsync(im->d_dt, 0x7f, sizeof(float));
    cflKernel<<<np, 256>>>(im->d_p, N, im->d_dt);
    CUDA_CHECK(cudaGetLastError());
    CUDA_CHECK(cudaDeviceSynchronize());

    updateStats();
    m_totalInitial = m_stats.total;
    m_stats.totalInitial = m_totalInitial;
    return true;
}

void Sim::step(int nSteps) {
    if (!m_impl) return;
    Impl* im = m_impl;
    int N = im->N;
    int np = (N + 255) / 256;
    int nb = (MAX_CELLS + 255) / 256;
    GravityParams* dgp = im->d_gp;
    size_t bytes = sizeof(float) * (size_t)im->gravAllocCells;
    for (int s = 0; s < nSteps; ++s) {
        kickDriftKernel<<<np, 256>>>(im->d_p, N, im->d_dt);
        bboxKernel<<<1, 256>>>(im->d_p, N, im->d_bbox);
        gridSetupKernel<<<1, 1>>>(im->d_bbox, im->Hmax, im->d_grid);
        zeroCountsKernel<<<nb, 256>>>(im->d_counts, im->d_grid);
        countKernel<<<np, 256>>>(im->d_p, N, im->d_grid, im->d_counts);
        prefixKernel<<<1, 1024>>>(im->d_counts, im->d_starts, im->d_cursor, im->d_grid);
        scatterKernel<<<np, 256>>>(im->d_p, N, im->d_grid, im->d_cursor, im->d_sorted);
        if (im->globalMode) {
            cudaMemsetAsync(im->d_gmass, 0, bytes);
            cudaMemsetAsync(im->d_gcx, 0, bytes);
            cudaMemsetAsync(im->d_gcy, 0, bytes);
            cudaMemsetAsync(im->d_gcz, 0, bytes);
            gravityBuildKernel<<<np, 256>>>(im->d_p, N, dgp, im->d_gmass, im->d_gcx, im->d_gcy, im->d_gcz);
        }
        gravityKernel<<<np, 256>>>(im->d_p, N, dgp, im->d_gmass, im->d_gcx, im->d_gcy, im->d_gcz);
        densityKernel<<<np, 256>>>(im->d_p, im->d_sorted, im->d_starts, im->d_counts, im->d_grid, N);
        forceKernel<<<np, 256>>>(im->d_p, im->d_sorted, im->d_starts, im->d_counts, im->d_grid, N, im->d_dt);
        cudaMemsetAsync(im->d_dt, 0x7f, sizeof(float));
        cflKernel<<<np, 256>>>(im->d_p, N, im->d_dt);
        advanceTimeKernel<<<1, 1>>>(im->d_dt, im->d_time, im->d_steps);
    }
}

void Sim::synchronize() {
    if (!m_impl) return;
    cudaDeviceSynchronize();
}

void Sim::updateStats() {
    if (!m_impl) return;
    Impl* im = m_impl;
    int N = im->N;
    int np = (N + 255) / 256;
    cudaMemsetAsync(im->d_stats, 0, sizeof(DevStats));
    statsKernel<<<np, 256>>>(im->d_p, N, im->d_stats, im->globalMode ? 1 : 0, im->surfaceZ, im->blockD);
    DevStats hs;
    cudaMemcpy(&hs, im->d_stats, sizeof(DevStats), cudaMemcpyDeviceToHost);
    SimStats& st = m_stats;
    st.kinetic = hs.ke; st.internal = hs.ie; st.potentialSelf = 0.5 * hs.peSelf; st.potentialCentral = hs.peCent;
    st.total = st.kinetic + st.internal + st.potentialSelf + st.potentialCentral;
    st.totalInitial = m_totalInitial;
    st.momentum[0] = hs.momx; st.momentum[1] = hs.momy; st.momentum[2] = hs.momz;
    st.ejectedMass = hs.ejected; st.escapedMass = hs.escaped; st.totalMass = hs.mass;
    st.impactorMass = im->impactorMass;
    st.impactEnergy = 0.5 * im->impactorMass * im->impactorSpeed * im->impactorSpeed;
    st.maxTemp = intAsFloatHost(hs.maxT);
    st.maxPressure = intAsFloatHost(hs.maxP);
    st.maxVel = intAsFloatHost(hs.maxV);
    st.maxRho = intAsFloatHost(hs.maxRho);
    st.count = N;
    for (int q = 0; q < 6; ++q) st.slab[q] = hs.slab[q];
    double t = 0.0; unsigned long long sc = 0;
    cudaMemcpy(&t, im->d_time, sizeof(double), cudaMemcpyDeviceToHost);
    cudaMemcpy(&sc, im->d_steps, sizeof(unsigned long long), cudaMemcpyDeviceToHost);
    st.simTime = t; st.stepCount = (long long)sc;
    // current dt estimate (dt that will be used for the next step)
    float dtNext = 0.0f;
    cudaMemcpy(&dtNext, im->d_dt, sizeof(float), cudaMemcpyDeviceToHost);
    st.dt = (double)dtNext;
}

void Sim::packRender(const RenderParams& rp) {
    if (!m_impl) return;
    Impl* im = m_impl;
    int N = im->N;
    int np = (N + 255) / 256;
    packRenderKernel<<<np, 256>>>(im->d_p, N, rp, im->d_pr, im->d_col);
    cudaMemcpy(im->h_pr, im->d_pr, sizeof(float) * 4 * N, cudaMemcpyDeviceToHost);
    cudaMemcpy(im->h_col, im->d_col, sizeof(float) * 4 * N, cudaMemcpyDeviceToHost);
}
