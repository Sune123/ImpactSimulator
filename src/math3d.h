// Tiny vector / matrix helpers (column-major matrices, OpenGL convention).
#pragma once
#include <cmath>

struct V3 {
    float x, y, z;
};
inline V3 v3(float x, float y, float z) { V3 r = {x, y, z}; return r; }
inline V3 operator+(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
inline V3 operator-(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
inline V3 operator*(V3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
inline float dot3(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross3(V3 a, V3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
inline V3 norm3(V3 a) {
    float l = std::sqrt(dot3(a, a));
    if (l < 1e-20f) return v3(1, 0, 0);
    return a * (1.0f / l);
}

struct M4 {
    float m[16]; // column-major: m[col*4 + row]
};

inline M4 mat4Identity() {
    M4 r = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
    return r;
}

inline M4 mat4Perspective(float fovYRad, float aspect, float zn, float zf) {
    float f = 1.0f / std::tan(fovYRad * 0.5f);
    M4 r;
    for (int i = 0; i < 16; ++i) r.m[i] = 0.0f;
    r.m[0] = f / aspect;
    r.m[5] = f;
    r.m[10] = (zf + zn) / (zn - zf);
    r.m[11] = -1.0f;
    r.m[14] = (2.0f * zf * zn) / (zn - zf);
    return r;
}

inline M4 mat4LookAt(V3 eye, V3 center, V3 up) {
    V3 f = norm3(center - eye);
    V3 s = norm3(cross3(f, up));
    V3 u = cross3(s, f);
    M4 r = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
    r.m[0] = s.x; r.m[1] = u.x; r.m[2] = -f.x; r.m[3] = 0.0f;
    r.m[4] = s.y; r.m[5] = u.y; r.m[6] = -f.y; r.m[7] = 0.0f;
    r.m[8] = s.z; r.m[9] = u.z; r.m[10] = -f.z; r.m[11] = 0.0f;
    r.m[12] = -dot3(s, eye); r.m[13] = -dot3(u, eye); r.m[14] = dot3(f, eye); r.m[15] = 1.0f;
    return r;
}

inline M4 mat4Mul(const M4& a, const M4& b) {
    M4 r;
    for (int c = 0; c < 4; ++c) {
        for (int row = 0; row < 4; ++row) {
            float s = 0.0f;
            for (int k = 0; k < 4; ++k) s += a.m[k * 4 + row] * b.m[c * 4 + k];
            r.m[c * 4 + row] = s;
        }
    }
    return r;
}

inline float clampf(float x, float a, float b) { return x < a ? a : (x > b ? b : x); }
