#include "renderer.h"
#include "gl_loader.h"
#include "math3d.h"
#include <cstdio>
#include <cstring>
#include <cmath>
#include <vector>

static GLuint g_partProg = 0, g_bgProg = 0;
static GLuint g_partVAO = 0, g_quadVBO = 0, g_posVBO = 0, g_colVBO = 0;
static GLuint g_bgVAO = 0;
static GLint g_uLoc_cache[16];

static const char* PART_VS = R"GLSL(
#version 330 core
layout(location = 0) in vec4 aPosRad;
layout(location = 1) in vec4 aColor;
layout(location = 2) in vec2 aCorner;
uniform mat4 uView;
uniform mat4 uProj;
uniform vec3 uCamRight;
uniform vec3 uCamUp;
out vec2 vUV;
out vec3 vWorld;
flat out vec4 vColor;
flat out vec3 vCenter;
flat out float vRadius;
void main() {
    float r = aPosRad.w;
    vec3 w = aPosRad.xyz + uCamRight * (aCorner.x * r) + uCamUp * (aCorner.y * r);
    vCenter = aPosRad.xyz;
    vRadius = r;
    vColor = aColor;
    vUV = aCorner;
    vWorld = w;
    gl_Position = uProj * uView * vec4(w, 1.0);
}
)GLSL";

static const char* PART_FS = R"GLSL(
#version 330 core
in vec2 vUV;
in vec3 vWorld;
flat in vec4 vColor;
flat in vec3 vCenter;
flat in float vRadius;
uniform mat4 uView;
uniform mat4 uProj;
uniform vec3 uCamRight;
uniform vec3 uCamUp;
uniform vec3 uCamFwd;
uniform vec3 uLightDir;
uniform int uCutEnabled;
uniform vec3 uCutNormal;
uniform float uCutD;
out vec4 fragColor;
void main() {
    float r2 = dot(vUV, vUV);
    if (r2 > 1.0) discard;
    float z = sqrt(max(1.0 - r2, 0.0));
    vec3 world = vCenter + (uCamRight * vUV.x + uCamUp * vUV.y + uCamFwd * z) * vRadius;
    if (uCutEnabled == 1 && dot(uCutNormal, world) > uCutD) discard;
    vec4 cp = uProj * uView * vec4(world, 1.0);
    gl_FragDepth = (cp.z / cp.w) * 0.5 + 0.5;
    vec3 N = normalize(uCamRight * vUV.x + uCamUp * vUV.y + uCamFwd * z);
    float diff = max(dot(N, normalize(uLightDir)), 0.0);
    float rim = pow(1.0 - z, 3.0) * 0.22;
    float em = vColor.w;
    vec3 base = vColor.rgb * (0.34 + 0.74 * diff + rim);
    vec3 lit = mix(base, vColor.rgb * 1.45 + vec3(0.06), em);
    fragColor = vec4(lit, 1.0);
}
)GLSL";

static const char* BG_VS = R"GLSL(
#version 330 core
out vec2 vNdc;
void main() {
    vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0, (gl_VertexID == 2) ? 3.0 : -1.0);
    vNdc = p;
    gl_Position = vec4(p, 0.9999, 1.0);
}
)GLSL";

static const char* BG_FS = R"GLSL(
#version 330 core
in vec2 vNdc;
uniform vec3 uRight, uUp, uFwd;
uniform float uTanHalf, uAspect;
out vec4 fragColor;
float hash3(vec3 p) {
    p = fract(p * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return fract((p.x + p.y) * p.z);
}
void main() {
    vec3 d = normalize(uFwd + uRight * (vNdc.x * uTanHalf * uAspect) + uUp * (vNdc.y * uTanHalf));
    vec3 col = mix(vec3(0.004, 0.005, 0.012), vec3(0.018, 0.022, 0.045), clamp(d.z * 0.5 + 0.5, 0.0, 1.0));
    vec3 p = d * 180.0;
    vec3 ip = floor(p);
    vec3 fp = fract(p) - 0.5;
    float h = hash3(ip);
    float bright = smoothstep(0.985, 1.0, h);
    float star = smoothstep(0.22, 0.0, length(fp)) * bright;
    col += vec3(0.85, 0.9, 1.0) * star * (0.4 + 0.6 * fract(h * 97.0));
    fragColor = vec4(col, 1.0);
}
)GLSL";

static bool compileShader(GLenum type, const char* src, GLuint& out, std::string& err) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        GLsizei n = 0;
        glGetShaderInfoLog(s, sizeof(log) - 1, &n, log);
        log[n] = 0;
        err = std::string("Shader compile error: ") + log;
        return false;
    }
    out = s;
    return true;
}

static bool linkProgram(const char* vs, const char* fs, GLuint& prog, std::string& err) {
    GLuint v = 0, f = 0;
    if (!compileShader(GL_VERTEX_SHADER, vs, v, err)) return false;
    if (!compileShader(GL_FRAGMENT_SHADER, fs, f, err)) return false;
    GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        GLsizei n = 0;
        glGetProgramInfoLog(p, sizeof(log) - 1, &n, log);
        log[n] = 0;
        err = std::string("Shader link error: ") + log;
        return false;
    }
    prog = p;
    return true;
}

void computeCamera(const Camera& cam, int w, int h, CamBasis& cb) {
    float yaw = cam.yawDeg * 3.14159265f / 180.0f;
    float pitch = cam.pitchDeg * 3.14159265f / 180.0f;
    V3 dir = v3(std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch));
    V3 target = v3(cam.targetX, cam.targetY, cam.targetZ);
    V3 eye = target + dir * cam.dist;
    V3 fwd = norm3(target - eye);
    V3 up0 = v3(0, 0, 1);
    V3 right = cross3(fwd, up0);
    if (dot3(right, right) < 1.0e-8f) right = v3(1, 0, 0); else right = norm3(right);
    V3 up = cross3(right, fwd);
    float aspect = (float)w / (float)(h > 0 ? h : 1);
    float fovRad = cam.fovDeg * 3.14159265f / 180.0f;
    float zn = cam.dist * 0.002f + 0.001f;
    float zf = cam.dist * 80.0f + 1.0f;
    M4 view = mat4LookAt(eye, target, up);
    M4 proj = mat4Perspective(fovRad, aspect, zn, zf);
    cb.eye[0] = eye.x; cb.eye[1] = eye.y; cb.eye[2] = eye.z;
    cb.right[0] = right.x; cb.right[1] = right.y; cb.right[2] = right.z;
    cb.up[0] = up.x; cb.up[1] = up.y; cb.up[2] = up.z;
    cb.fwd[0] = fwd.x; cb.fwd[1] = fwd.y; cb.fwd[2] = fwd.z;
    memcpy(cb.view, view.m, sizeof(cb.view));
    memcpy(cb.proj, proj.m, sizeof(cb.proj));
    cb.tanHalfFov = std::tan(fovRad * 0.5f);
}

bool rendererInit(std::string& err) {
    if (!loadGLFunctions(err)) return false;
    if (!linkProgram(PART_VS, PART_FS, g_partProg, err)) return false;
    if (!linkProgram(BG_VS, BG_FS, g_bgProg, err)) return false;

    static const float quad[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    glGenVertexArrays(1, &g_partVAO);
    glBindVertexArray(g_partVAO);
    glGenBuffers(1, &g_quadVBO);
    glBindBuffer(GL_ARRAY_BUFFER, g_quadVBO);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 8, (const void*)0);
    glVertexAttribDivisor(2, 0);

    glGenBuffers(1, &g_posVBO);
    glBindBuffer(GL_ARRAY_BUFFER, g_posVBO);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 16, (const void*)0);
    glVertexAttribDivisor(0, 1);

    glGenBuffers(1, &g_colVBO);
    glBindBuffer(GL_ARRAY_BUFFER, g_colVBO);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 16, (const void*)0);
    glVertexAttribDivisor(1, 1);
    glBindVertexArray(0);

    glGenVertexArrays(1, &g_bgVAO);
    glDisable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    return true;
}

void rendererShutdown() {
    if (g_partProg) glDeleteProgram(g_partProg);
    if (g_bgProg) glDeleteProgram(g_bgProg);
    if (g_partVAO) glDeleteVertexArrays(1, &g_partVAO);
    if (g_bgVAO) glDeleteVertexArrays(1, &g_bgVAO);
    if (g_quadVBO) glDeleteBuffers(1, &g_quadVBO);
    if (g_posVBO) glDeleteBuffers(1, &g_posVBO);
    if (g_colVBO) glDeleteBuffers(1, &g_colVBO);
    g_partProg = g_bgProg = g_partVAO = g_bgVAO = 0;
}

void rendererDraw(const float* posRad, const float* color, int count, int vpW, int vpH, const Camera& cam, const RenderSettings& rs) {
    if (vpW <= 0 || vpH <= 0) return;
    glViewport(0, 0, vpW, vpH);
    glClearColor(0.004f, 0.005f, 0.012f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    CamBasis cb;
    computeCamera(cam, vpW, vpH, cb);

    // Background
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glUseProgram(g_bgProg);
    glUniform3f(glGetUniformLocation(g_bgProg, "uRight"), cb.right[0], cb.right[1], cb.right[2]);
    glUniform3f(glGetUniformLocation(g_bgProg, "uUp"), cb.up[0], cb.up[1], cb.up[2]);
    glUniform3f(glGetUniformLocation(g_bgProg, "uFwd"), cb.fwd[0], cb.fwd[1], cb.fwd[2]);
    glUniform1f(glGetUniformLocation(g_bgProg, "uTanHalf"), cb.tanHalfFov);
    glUniform1f(glGetUniformLocation(g_bgProg, "uAspect"), (float)vpW / (float)vpH);
    glBindVertexArray(g_bgVAO);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);

    // Particles
    glUseProgram(g_partProg);
    glUniformMatrix4fv(glGetUniformLocation(g_partProg, "uView"), 1, GL_FALSE, cb.view);
    glUniformMatrix4fv(glGetUniformLocation(g_partProg, "uProj"), 1, GL_FALSE, cb.proj);
    glUniform3f(glGetUniformLocation(g_partProg, "uCamRight"), cb.right[0], cb.right[1], cb.right[2]);
    glUniform3f(glGetUniformLocation(g_partProg, "uCamUp"), cb.up[0], cb.up[1], cb.up[2]);
    glUniform3f(glGetUniformLocation(g_partProg, "uCamFwd"), cb.fwd[0], cb.fwd[1], cb.fwd[2]);
    V3 light = norm3(v3(0.45f, 0.50f, 0.74f));
    glUniform3f(glGetUniformLocation(g_partProg, "uLightDir"), light.x, light.y, light.z);
    glUniform1i(glGetUniformLocation(g_partProg, "uCutEnabled"), rs.cutEnabled ? 1 : 0);
    glUniform3f(glGetUniformLocation(g_partProg, "uCutNormal"), rs.cutNormalX, rs.cutNormalY, rs.cutNormalZ);
    glUniform1f(glGetUniformLocation(g_partProg, "uCutD"), rs.cutD);

    glBindVertexArray(g_partVAO);
    if (count > 0) {
        glBindBuffer(GL_ARRAY_BUFFER, g_posVBO);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)count * 16, posRad, GL_STREAM_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, g_colVBO);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)count * 16, color, GL_STREAM_DRAW);
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, count);
    }
    glBindVertexArray(0);
    glUseProgram(0);
}

bool rendererReadPixels(int w, int h, unsigned char* outRGB) {
    if (w <= 0 || h <= 0) return false;
    std::vector<unsigned char> buf((size_t)w * h * 3);
    glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, buf.data());
    for (int y = 0; y < h; ++y) {
        memcpy(outRGB + (size_t)y * w * 3, buf.data() + (size_t)(h - 1 - y) * w * 3, (size_t)w * 3);
    }
    return true;
}
