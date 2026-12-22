// Impact Simulator: Win32 + WGL window, main loop, App state helpers, headless/screenshot modes.
#define NOMINMAX
#include <windows.h>
#include <io.h>
#include <GL/gl.h>
#include <shellapi.h>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <cmath>
#include <string>
#include <vector>
#include <algorithm>

#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_opengl3.h"

#include "app.h"
#include "renderer.h"
#include "math3d.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

// ---------------------------------------------------------------------------
// WGL extension bits
// ---------------------------------------------------------------------------
#define WGL_CONTEXT_MAJOR_VERSION_ARB 0x2091
#define WGL_CONTEXT_MINOR_VERSION_ARB 0x2092
#define WGL_CONTEXT_PROFILE_MASK_ARB 0x9126
#define WGL_CONTEXT_CORE_PROFILE_BIT_ARB 0x00000001
typedef HGLRC(WINAPI* PFNWGLCREATECONTEXTATTRIBSARBPROC)(HDC, HGLRC, const int*);
typedef BOOL(WINAPI* PFNWGLSWAPINTERVALEXTPROC)(int);

static HWND g_hwnd = nullptr;
static HDC g_hdc = nullptr;
static HGLRC g_hglrc = nullptr;
static int g_w = 1600, g_h = 960;
static bool g_running = true;
static bool g_shotMode = false;

// ---------------------------------------------------------------------------
// Movie export: pipe raw RGB frames to ffmpeg (H.264 MP4)
// ---------------------------------------------------------------------------
struct MoviePipe {
    HANDLE hStdin = nullptr;
    HANDLE hProc = nullptr;
    bool open(const std::string& ffmpegPath, const std::string& outPath, int w, int h, int fps, bool compact, int kbps, int fpsDen = 1) {
        char sizeOpt[64];
        snprintf(sizeOpt, sizeof(sizeOpt), "%dx%d", w, h);
        std::string rate = std::to_string(fps);
        if (fpsDen > 1) rate += "/" + std::to_string(fpsDen);
        std::string cmd = "\"" + ffmpegPath + "\" -hide_banner -loglevel error -nostdin -f rawvideo -pix_fmt rgb24 -s " + sizeOpt +
                          " -r " + rate + " -i pipe:0 -an -c:v libx264 ";
        if (compact) {
            char b[160];
            snprintf(b, sizeof(b), "-preset slow -b:v %dk -maxrate %dk -bufsize %dk ", kbps, kbps, kbps * 2);
            cmd += b;
        } else {
            cmd += "-preset medium -crf 18 ";
        }
        cmd += "-pix_fmt yuv420p -movflags +faststart -y \"" + outPath + "\"";
        SECURITY_ATTRIBUTES sa;
        memset(&sa, 0, sizeof(sa));
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;
        HANDLE hRead = nullptr, hWrite = nullptr;
        if (!CreatePipe(&hRead, &hWrite, &sa, 1 << 20)) return false;
        SetHandleInformation(hWrite, HANDLE_FLAG_INHERIT, 0);
        HANDLE hNul = CreateFileA("NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
        STARTUPINFOA si;
        memset(&si, 0, sizeof(si));
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = hRead;
        si.hStdOutput = hNul;
        si.hStdError = hNul;
        PROCESS_INFORMATION pi;
        memset(&pi, 0, sizeof(pi));
        std::vector<char> cmdBuf(cmd.begin(), cmd.end());
        cmdBuf.push_back(0);
        BOOL ok = CreateProcessA(ffmpegPath.c_str(), cmdBuf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        CloseHandle(hRead);
        if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);
        if (!ok) { CloseHandle(hWrite); return false; }
        CloseHandle(pi.hThread);
        hStdin = hWrite;
        hProc = pi.hProcess;
        return true;
    }
    bool write(const unsigned char* data, size_t bytes) {
        if (!hStdin) return false;
        size_t done = 0;
        while (done < bytes) {
            DWORD chunk = (DWORD)std::min<size_t>(bytes - done, 1 << 20);
            DWORD wr = 0;
            if (!WriteFile(hStdin, data + done, chunk, &wr, nullptr) || wr == 0) return false;
            done += wr;
        }
        return true;
    }
    int lastExit = -1;
    void closeStdin() {
        if (hStdin) { CloseHandle(hStdin); hStdin = nullptr; }
    }
    // Non-blocking check: returns true when ffmpeg has exited (exit code in lastExit).
    bool isDone() {
        if (!hProc) return true;
        if (WaitForSingleObject(hProc, 0) == WAIT_TIMEOUT) return false;
        DWORD c = 1;
        GetExitCodeProcess(hProc, &c);
        lastExit = (int)c;
        CloseHandle(hProc);
        hProc = nullptr;
        return true;
    }
    int close() {
        closeStdin();
        if (hProc) {
            WaitForSingleObject(hProc, 600000);
            DWORD c = 1;
            GetExitCodeProcess(hProc, &c);
            lastExit = (int)c;
            CloseHandle(hProc);
            hProc = nullptr;
        }
        return lastExit;
    }
};

static std::string findFfmpeg() {
    const char* env = getenv("FFMPEG");
    if (env && env[0] && _access(env, 0) == 0) return env;
    char exe[MAX_PATH] = "";
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    std::string dir(exe);
    size_t slash = dir.find_last_of("\\/");
    if (slash != std::string::npos) dir.resize(slash);
    const char* rel[] = {"\\..\\tools\\ffmpeg\\bin\\ffmpeg.exe", "\\tools\\ffmpeg\\bin\\ffmpeg.exe",
                         "\\ffmpeg.exe", "\\tools\\ffmpeg\\bin\\ffmpeg.exe"};
    for (int i = 0; i < 4; ++i) {
        std::string p = dir + rel[i];
        if (_access(p.c_str(), 0) == 0) return p;
    }
    char found[MAX_PATH] = "";
    if (SearchPathA(nullptr, "ffmpeg.exe", nullptr, MAX_PATH, found, nullptr)) return found;
    return "";
}

// Area-average downscale of top-origin RGB24 frames.
static void downscaleRGB(const unsigned char* src, int sw, int sh, unsigned char* dst, int dw, int dh) {
    for (int y = 0; y < dh; ++y) {
        int y0 = (int)((long long)y * sh / dh), y1 = (int)((long long)(y + 1) * sh / dh);
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < dw; ++x) {
            int x0 = (int)((long long)x * sw / dw), x1 = (int)((long long)(x + 1) * sw / dw);
            if (x1 <= x0) x1 = x0 + 1;
            unsigned int r = 0, g = 0, b = 0, n = 0;
            for (int yy = y0; yy < y1; ++yy) {
                const unsigned char* row = src + ((size_t)yy * sw + x0) * 3;
                for (int xx = x0; xx < x1; ++xx) {
                    r += row[0]; g += row[1]; b += row[2]; row += 3; ++n;
                }
            }
            unsigned char* o = dst + ((size_t)y * dw + x) * 3;
            o[0] = (unsigned char)(r / n); o[1] = (unsigned char)(g / n); o[2] = (unsigned char)(b / n);
        }
    }
}

// ---------------------------------------------------------------------------
// App helpers
// ---------------------------------------------------------------------------
void appSetStatus(App& app, bool error, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(app.status, sizeof(app.status), fmt, ap);
    va_end(ap);
    app.statusError = error;
}

void appResetCamera(App& app) {
    Camera& c = app.cam;
    c.targetX = app.init.camTarget[0];
    c.targetY = app.init.camTarget[1];
    c.targetZ = app.init.camTarget[2];
    c.yawDeg = app.init.camAzimuthDeg;
    c.pitchDeg = app.init.camElevationDeg;
    c.dist = app.init.camDistance;
    c.fovDeg = 45.0f;
}

// World-space bounding box used for the cut range and plane outline.
static void cutBox(const App& app, float c[3], float h[3]) {
    if (app.init.globalMode) {
        float R = app.init.planetRadius;
        c[0] = c[1] = c[2] = 0.0f;
        h[0] = h[1] = h[2] = 1.15f * R;
    } else {
        c[0] = app.init.domainCenter[0]; c[1] = app.init.domainCenter[1]; c[2] = app.init.domainCenter[2];
        h[0] = 0.5f * app.init.blockW; h[1] = 0.5f * app.init.blockW; h[2] = 0.5f * app.init.blockD;
    }
}

static void cutNormal(float yawDeg, float tiltDeg, float n[3]) {
    const float D2R = 3.14159265f / 180.0f;
    float yaw = yawDeg * D2R, tilt = tiltDeg * D2R;
    n[0] = std::cos(tilt) * std::cos(yaw);
    n[1] = std::cos(tilt) * std::sin(yaw);
    n[2] = std::sin(tilt);
}

float appCutRangeKm(const App& app) {
    float c[3], h[3], n[3];
    cutBox(app, c, h);
    cutNormal(app.cutYawDeg, app.cutTiltDeg, n);
    float ext = std::fabs(n[0]) * h[0] + std::fabs(n[1]) * h[1] + std::fabs(n[2]) * h[2];
    return ext / 1000.0f;
}

void appUpdateRenderSettings(App& app) {
    RenderSettings& rs = app.rs;
    rs.cutEnabled = (app.viewMode == 1) ? 1 : 0;
    rs.cutPlaneOn = app.cutPlaneOn ? 1 : 0;
    float c[3], h[3], n[3];
    cutBox(app, c, h);
    cutNormal(app.cutYawDeg, app.cutTiltDeg, n);
    if (app.cutInvert) { n[0] = -n[0]; n[1] = -n[1]; n[2] = -n[2]; }
    rs.cutNormalX = n[0]; rs.cutNormalY = n[1]; rs.cutNormalZ = n[2];
    float dc = n[0] * c[0] + n[1] * c[1] + n[2] * c[2];
    rs.cutD = dc + app.cutOffsetKm * 1000.0f;

    // Plane rectangle: closest point on the plane to the box centre, in-plane axes U/V.
    float up[3] = {0.0f, 0.0f, 1.0f};
    if (std::fabs(n[2]) > 0.9f) { up[0] = 0.0f; up[1] = 1.0f; up[2] = 0.0f; }
    float u[3] = {n[1] * up[2] - n[2] * up[1], n[2] * up[0] - n[0] * up[2], n[0] * up[1] - n[1] * up[0]};
    float ul = std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
    if (ul > 1e-12f) { u[0] /= ul; u[1] /= ul; u[2] /= ul; }
    float v[3] = {n[1] * u[2] - n[2] * u[1], n[2] * u[0] - n[0] * u[2], n[0] * u[1] - n[1] * u[0]};
    float shift = rs.cutD - (n[0] * c[0] + n[1] * c[1] + n[2] * c[2]);
    for (int k = 0; k < 3; ++k) {
        rs.planeC[k] = c[k] + n[k] * shift;
        rs.planeU[k] = u[k];
        rs.planeV[k] = v[k];
    }
    rs.planeHalfU = std::fabs(u[0]) * h[0] + std::fabs(u[1]) * h[1] + std::fabs(u[2]) * h[2];
    rs.planeHalfV = std::fabs(v[0]) * h[0] + std::fabs(v[1]) * h[1] + std::fabs(v[2]) * h[2];
}

bool appBuild(App& app) {
    char err[512] = "";
    app.playing = false;
    app.built = false;
    SimInitData init;
    if (!buildScenario(app.params, init, err, sizeof(err))) {
        appSetStatus(app, true, "Build failed: %s", err);
        return false;
    }
    std::string serr;
    if (!app.sim.init(init, app.params.gravityAccuracy, serr)) {
        appSetStatus(app, true, "CUDA init failed: %s", serr.c_str());
        return false;
    }
    app.init = init;
    app.built = true;
    app.cutOffsetKm = 0.0f;
    app.lastStepMs = 0.0;
    appResetCamera(app);
    appUpdateRenderSettings(app);
    app.sim.updateStats();
    app.st = app.sim.stats();
    appSetStatus(app, false, "Built %d particles.", app.st.count);
    return true;
}

void appApplyPreset(App& app, int idx, bool rebuild) {
    app.presetIndex = idx;
    int count = app.params.particleCount;
    float acc = (float)app.params.gravityAccuracy;
    if (idx != app.presetIndex || count < 0) count = 200000;
    (void)acc;
    loadPresetIntoParams(idx, app.params);
    if (count >= 30000 && count <= 10000000) app.params.particleCount = count;
    app.colorMode = 0;
    app.viewMode = 0;
    app.cutYawDeg = 0.0f;
    app.cutTiltDeg = 0.0f;
    app.cutInvert = false;
    app.cutPlaneOn = true;
    app.autoOrbit = false;
    app.radiusScale = 1.0f;
    if (rebuild) appBuild(app);
}

void appInit(App& app) {
    app = App();
    app.params.particleCount = 200000;
    app.params.gravityAccuracy = 1;
    appApplyPreset(app, 0, false);
}

// ---------------------------------------------------------------------------
// Window + OpenGL context
// ---------------------------------------------------------------------------
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam)) return true;
    switch (msg) {
        case WM_SIZE:
            if (wParam != SIZE_MINIMIZED) {
                g_w = LOWORD(lParam);
                g_h = HIWORD(lParam);
                if (g_w < 1) g_w = 1;
                if (g_h < 1) g_h = 1;
            }
            return 0;
        case WM_CLOSE:
            g_running = false;
            PostQuitMessage(0);
            return 0;
        case WM_DESTROY:
            g_running = false;
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

static bool createGLWindow(HINSTANCE hInst, int outW, int outH, std::string& err) {
    WNDCLASSEXA wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_OWNDC | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = "ImpactSimulatorWindow";
    wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    if (!RegisterClassExA(&wc)) { err = "RegisterClassEx failed."; return false; }

    DWORD style = WS_OVERLAPPEDWINDOW;
    RECT rc = {0, 0, outW, outH};
    AdjustWindowRect(&rc, style, FALSE);
    g_hwnd = CreateWindowExA(0, wc.lpszClassName, "Impact Simulator - CUDA SPH", style, CW_USEDEFAULT, CW_USEDEFAULT,
                             rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, hInst, nullptr);
    if (!g_hwnd) { err = "CreateWindowEx failed."; return false; }
    g_hdc = GetDC(g_hwnd);
    g_w = outW; g_h = outH;

    PIXELFORMATDESCRIPTOR pfd;
    memset(&pfd, 0, sizeof(pfd));
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.cStencilBits = 8;
    pfd.iLayerType = PFD_MAIN_PLANE;
    int pf = ChoosePixelFormat(g_hdc, &pfd);
    if (!pf) { err = "ChoosePixelFormat failed."; return false; }
    if (!SetPixelFormat(g_hdc, pf, &pfd)) { err = "SetPixelFormat failed."; return false; }
    HGLRC dummy = wglCreateContext(g_hdc);
    if (!dummy) { err = "wglCreateContext failed."; return false; }
    wglMakeCurrent(g_hdc, dummy);
    PFNWGLCREATECONTEXTATTRIBSARBPROC createAttribs = (PFNWGLCREATECONTEXTATTRIBSARBPROC)wglGetProcAddress("wglCreateContextAttribsARB");
    if (!createAttribs) { err = "wglCreateContextAttribsARB not available."; return false; }
    const int attribs[] = {WGL_CONTEXT_MAJOR_VERSION_ARB, 3, WGL_CONTEXT_MINOR_VERSION_ARB, 3,
                           WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_CORE_PROFILE_BIT_ARB, 0};
    HGLRC ctx = createAttribs(g_hdc, nullptr, attribs);
    if (!ctx) { err = "Could not create an OpenGL 3.3 core context."; return false; }
    wglMakeCurrent(g_hdc, ctx);
    wglDeleteContext(dummy);
    g_hglrc = ctx;
    PFNWGLSWAPINTERVALEXTPROC swapInterval = (PFNWGLSWAPINTERVALEXTPROC)wglGetProcAddress("wglSwapIntervalEXT");
    if (swapInterval) swapInterval(1);
    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);
    return true;
}

// ---------------------------------------------------------------------------
// Utility: write PPM
// ---------------------------------------------------------------------------
static bool writePPM(const char* path, int w, int h, const unsigned char* rgb) {
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    fwrite(rgb, 1, (size_t)w * h * 3, f);
    fclose(f);
    return true;
}

static double nowSeconds() {
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}

// ---------------------------------------------------------------------------
// Headless test mode: --headless <scenario> <steps> [count] [outfile]
// ---------------------------------------------------------------------------
static int runHeadless(const std::vector<std::string>& args) {
    int scenario = args.size() > 2 ? atoi(args[2].c_str()) : 0;
    int steps = args.size() > 3 ? atoi(args[3].c_str()) : 100;
    int count = args.size() > 4 ? atoi(args[4].c_str()) : 200000;
    const char* outFile = args.size() > 5 ? args[5].c_str() : nullptr;
    SimParams p;
    p.gravityAccuracy = 1;
    loadPresetIntoParams(scenario, p);
    p.particleCount = count;
    if (args.size() > 6) p.gravityAccuracy = atoi(args[6].c_str());
    SimInitData init;
    char err[512] = "";
    std::string report;
    auto addLine = [&](const char* fmt, ...) {
        char buf[1024];
        va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap);
        report += buf; report += "\r\n";
    };
    if (!buildScenario(p, init, err, sizeof(err))) {
        addLine("buildScenario failed: %s", err);
    } else {
        Sim sim;
        std::string serr;
        double t0 = nowSeconds();
        if (!sim.init(init, p.gravityAccuracy, serr)) {
            addLine("Sim::init failed: %s", serr.c_str());
        } else {
            double tInit = nowSeconds() - t0;
            sim.updateStats();
            SimStats s0 = sim.stats();
            {
                float zminI = 1e30f, zmaxI = -1e30f, zmaxT = -1e30f; int nI = 0;
                for (size_t i = 0; i < init.px.size(); ++i) {
                    float sp = std::sqrt(init.vx[i] * init.vx[i] + init.vz[i] * init.vz[i]);
                    if (sp > 10.0f) { zminI = std::min(zminI, init.pz[i]); zmaxI = std::max(zmaxI, init.pz[i]); ++nI; }
                    zmaxT = std::max(zmaxT, init.pz[i]);
                }
                float mMinI = 1e30f, mMaxI = 0.0f, mMinT = 1e30f, mMaxT = 0.0f;
                for (size_t i = 0; i < init.px.size(); ++i) {
                    float sp = std::sqrt(init.vx[i] * init.vx[i] + init.vz[i] * init.vz[i]);
                    if (sp > 10.0f) { mMinI = std::min(mMinI, init.mass[i]); mMaxI = std::max(mMaxI, init.mass[i]); }
                    else { mMinT = std::min(mMinT, init.mass[i]); mMaxT = std::max(mMaxT, init.mass[i]); }
                }
                int nFixed = 0; float zFixMax = -1e30f;
                for (size_t i = 0; i < init.px.size(); ++i) if (init.fixed[i]) { ++nFixed; zFixMax = std::max(zFixMax, init.pz[i]); }
                addLine("impactor particles=%d z=[%.1f, %.1f] m, mass=[%.6e, %.6e], target mass=[%.6e, %.6e], fixed=%d (zmax %.1f m)", nI, zminI, zmaxI, mMinI, mMaxI, mMinT, mMaxT, nFixed, zFixMax);
            }
            addLine("scenario=%d particles=%d steps=%d", scenario, s0.count, steps);
            addLine("initial: t=%.4f dt=%.6g KE=%.6e IE=%.6e PEs=%.6e PEc=%.6e Total=%.6e", s0.simTime, s0.dt, s0.kinetic, s0.internal, s0.potentialSelf, s0.potentialCentral, s0.total);
            addLine("slab0 KE+IE: %.4e %.4e %.4e %.4e %.4e %.4e", s0.slab[0], s0.slab[1], s0.slab[2], s0.slab[3], s0.slab[4], s0.slab[5]);
            double t1 = nowSeconds();
            int chunk = 10;
            bool trace = (steps <= 400);
            int traceEvery = (count <= 60000) ? 1 : 10;
            if (trace) chunk = 1;
            for (int done = 0; done < steps; done += chunk) {
                int n = std::min(chunk, steps - done);
                sim.step(n);
                sim.synchronize();
                if (trace && (((done + n) % traceEvery == 0) || done + n == steps)) {
                    sim.updateStats();
                    SimStats st = sim.stats();
                    addLine("  step %d t=%.4f KE=%.5e IE=%.5e Tot=%.6e", (int)st.stepCount, st.simTime, st.kinetic, st.internal, st.total);
                }
            }
            double elapsed = nowSeconds() - t1;
            sim.updateStats();
            SimStats s = sim.stats();
            addLine("final:   t=%.6g dt=%.6g steps=%lld KE=%.6e IE=%.6e PEs=%.6e PEc=%.6e Total=%.6e", s.simTime, s.dt, s.stepCount, s.kinetic, s.internal, s.potentialSelf, s.potentialCentral, s.total);
            addLine("drift: dE=%.6e J (%.4f %% of |E0|)  momentum=%.6e (px=%.4e py=%.4e pz=%.4e)", s.total - s0.total, 100.0 * (s.total - s0.total) / (std::fabs(s0.total) + 1e-30),
                    std::sqrt(s.momentum[0] * s.momentum[0] + s.momentum[1] * s.momentum[1] + s.momentum[2] * s.momentum[2]), s.momentum[0], s.momentum[1], s.momentum[2]);
            addLine("mom0: px=%.4e py=%.4e pz=%.4e", s0.momentum[0], s0.momentum[1], s0.momentum[2]);
            addLine("max: T=%.1f K  |P|=%.4e Pa  v=%.2f m/s  rho=%.1f kg/m3", s.maxTemp, s.maxPressure, s.maxVel, s.maxRho);
            addLine("mass: total=%.6e impactor=%.6e ejected=%.6e escaped=%.6e impactEnergy=%.6e", s.totalMass, s.impactorMass, s.ejectedMass, s.escapedMass, s.impactEnergy);
            addLine("slab KE+IE: %.4e %.4e %.4e %.4e %.4e %.4e", s.slab[0], s.slab[1], s.slab[2], s.slab[3], s.slab[4], s.slab[5]);
            addLine("timing: init=%.2f s  sim=%.2f s  ms/step=%.3f", tInit, elapsed, 1000.0 * elapsed / (steps > 0 ? steps : 1));
            sim.shutdown();
        }
    }
    if (outFile) {
        FILE* f = fopen(outFile, "wb");
        if (f) { fwrite(report.c_str(), 1, report.size(), f); fclose(f); }
    } else {
        if (AttachConsole(ATTACH_PARENT_PROCESS)) {
            HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
            DWORD wr = 0;
            WriteFile(h, report.c_str(), (DWORD)report.size(), &wr, nullptr);
        } else {
            MessageBoxA(nullptr, report.c_str(), "Impact Simulator headless report", MB_OK);
        }
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Screenshot mode: --shot <scenario> <steps> <colorMode> <out.ppm> [count] [viewMode]
// ---------------------------------------------------------------------------
static int runShot(HINSTANCE hInst, const std::vector<std::string>& args, bool withUI) {
    int scenario = args.size() > 2 ? atoi(args[2].c_str()) : 0;
    int steps = args.size() > 3 ? atoi(args[3].c_str()) : 100;
    int colorMode = args.size() > 4 ? atoi(args[4].c_str()) : 0;
    const char* outFile = args.size() > 5 ? args[5].c_str() : "shot.ppm";
    int count = args.size() > 6 ? atoi(args[6].c_str()) : 200000;
    int viewMode = args.size() > 7 ? atoi(args[7].c_str()) : 0;
    float cutYaw = args.size() > 8 ? (float)atof(args[8].c_str()) : 0.0f;
    float cutTilt = args.size() > 9 ? (float)atof(args[9].c_str()) : 0.0f;
    float cutOffKm = args.size() > 10 ? (float)atof(args[10].c_str()) : 0.0f;
    g_shotMode = true;
    std::string err;
    if (!createGLWindow(hInst, 1440, 900, err)) {
        MessageBoxA(nullptr, err.c_str(), "Impact Simulator error", MB_OK);
        return 1;
    }
    if (!rendererInit(err)) {
        MessageBoxA(nullptr, err.c_str(), "Impact Simulator error", MB_OK);
        return 1;
    }
    App app;
    appInit(app);
    app.presetIndex = (scenario >= 0 && scenario < SCEN_COUNT) ? scenario : 0;
    loadPresetIntoParams(app.presetIndex, app.params);
    app.params.particleCount = count;
    app.colorMode = colorMode;
    app.viewMode = viewMode;
    app.cutYawDeg = cutYaw;
    app.cutTiltDeg = cutTilt;
    if (appBuild(app)) {
        app.cutOffsetKm = cutOffKm;
        if (steps > 0) {
            int chunk = 5;
            for (int done = 0; done < steps; done += chunk) {
                int n = std::min(chunk, steps - done);
                app.sim.step(n);
                app.sim.synchronize();
            }
        }
        app.sim.updateStats();
        app.st = app.sim.stats();
        appUpdateRenderSettings(app);
        RenderParams rp;
        rp.colorMode = app.colorMode;
        rp.radiusScale = app.radiusScale;
        rp.vRef = app.init.vRef;
        app.sim.packRender(rp);
        if (withUI) {
            IMGUI_CHECKVERSION();
            ImGui::CreateContext();
            ImGuiIO& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            ImGui::StyleColorsDark();
            ImGuiStyle& style = ImGui::GetStyle();
            style.WindowRounding = 6.0f;
            style.FrameRounding = 4.0f;
            style.Colors[ImGuiCol_WindowBg].w = 0.90f;
            style.Colors[ImGuiCol_TitleBg] = ImVec4(0.10f, 0.12f, 0.18f, 1.0f);
            style.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.14f, 0.18f, 0.28f, 1.0f);
            style.Colors[ImGuiCol_Button] = ImVec4(0.20f, 0.28f, 0.45f, 1.0f);
            style.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.26f, 0.38f, 0.62f, 1.0f);
            style.Colors[ImGuiCol_ButtonActive] = ImVec4(0.32f, 0.46f, 0.75f, 1.0f);
            ImGui_ImplWin32_Init(g_hwnd);
            ImGui_ImplOpenGL3_Init("#version 330");
            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplWin32_NewFrame();
            ImGui::NewFrame();
            drawUI(app);
            ImGui::Render();
        }
        for (int f = 0; f < 2; ++f) {
            rendererDraw(app.sim.renderPosRad(), app.sim.renderColor(), app.sim.count(), g_w, g_h, app.cam, app.rs);
        }
        if (withUI) {
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        }
        std::vector<unsigned char> rgb((size_t)g_w * g_h * 3);
        rendererReadPixels(g_w, g_h, rgb.data());
        writePPM(outFile, g_w, g_h, rgb.data());
        if (withUI) {
            ImGui_ImplOpenGL3_Shutdown();
            ImGui_ImplWin32_Shutdown();
            ImGui::DestroyContext();
        }
    } else {
        MessageBoxA(nullptr, app.status, "Impact Simulator error", MB_OK);
        return 1;
    }
    rendererShutdown();
    if (g_hglrc) { wglMakeCurrent(nullptr, nullptr); wglDeleteContext(g_hglrc); }
    if (g_hdc) ReleaseDC(g_hwnd, g_hdc);
    if (g_hwnd) DestroyWindow(g_hwnd);
    return 0;
}

// ---------------------------------------------------------------------------
// Movie export mode:
// --movie <scenario> <steps> <colorMode> <outPrefix> [count] [viewMode] [fps] [frameEvery] [cutYaw] [cutTilt] [cutOffsetKm]
// Writes <outPrefix>_full.mp4 (1920x1080, CRF 18) and <outPrefix>_small.mp4
// (640x360, bitrate sized for ~9.5 MB total) plus <outPrefix>_movie.txt.
// Every simulation step is one frame when frameEvery = 1.
// ---------------------------------------------------------------------------
static long long fileSizeOf(const std::string& path) {
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!GetFileAttributesExA(path.c_str(), GetFileExInfoStandard, &fad)) return -1;
    LARGE_INTEGER li;
    li.HighPart = fad.nFileSizeHigh; li.LowPart = fad.nFileSizeLow;
    return (long long)li.QuadPart;
}

// ---------------------------------------------------------------------------
// GUI movie recording: "Record movie" button in the app panel.
// Captures the window framebuffer exactly as rendered at 30 fps in real time
// (camera angle, zoom, cut plane, color mode and UI panel) to
// movies\impact_<date>_<time>_full.mp4 (window size) and _small.mp4
// (640 px wide, about 1200 kbps ~ 9 MB per minute).
// ---------------------------------------------------------------------------
struct GuiMovie {
    MoviePipe fullPipe, smallPipe;
    std::string prefix;
    std::vector<unsigned char> fullBuf, smallBuf, capBuf;
    int fullW = 0, fullH = 0, smallW = 0, smallH = 0;
    int frames = 0;
    int fps = 30;      // capture tick rate
    int everyN = 1;    // write only every Nth tick; movie fps = fps / everyN
    int tick = 0;
    int kbps = 1200;
    bool pipeOk = true;
    bool stopping = false;
    double lastCapture = -1.0;
};

// Bilinear resample of top-origin RGB24 frames.
static void resizeRGBBilinear(const unsigned char* src, int sw, int sh, unsigned char* dst, int dw, int dh) {
    for (int y = 0; y < dh; ++y) {
        float fy = ((float)(y + 0.5f) * (float)sh / (float)dh) - 0.5f;
        int y0 = (int)std::floor(fy);
        float ty = fy - (float)y0;
        if (y0 < 0) { y0 = 0; ty = 0.0f; }
        if (y0 > sh - 1) y0 = sh - 1;
        int y1 = (y0 + 1 < sh) ? y0 + 1 : y0;
        for (int x = 0; x < dw; ++x) {
            float fx = ((float)(x + 0.5f) * (float)sw / (float)dw) - 0.5f;
            int x0 = (int)std::floor(fx);
            float tx = fx - (float)x0;
            if (x0 < 0) { x0 = 0; tx = 0.0f; }
            if (x0 > sw - 1) x0 = sw - 1;
            int x1 = (x0 + 1 < sw) ? x0 + 1 : x0;
            float w00 = (1.0f - tx) * (1.0f - ty), w10 = tx * (1.0f - ty);
            float w01 = (1.0f - tx) * ty, w11 = tx * ty;
            const unsigned char* p00 = src + ((size_t)y0 * sw + x0) * 3;
            const unsigned char* p10 = src + ((size_t)y0 * sw + x1) * 3;
            const unsigned char* p01 = src + ((size_t)y1 * sw + x0) * 3;
            const unsigned char* p11 = src + ((size_t)y1 * sw + x1) * 3;
            unsigned char* o = dst + ((size_t)y * dw + x) * 3;
            for (int c = 0; c < 3; ++c) {
                float v = p00[c] * w00 + p10[c] * w10 + p01[c] * w01 + p11[c] * w11;
                o[c] = (unsigned char)(v + 0.5f);
            }
        }
    }
}

// Movie output folder: "movies" next to the exe (falls back to the current folder).
static std::string guiMovieDir() {
    char exe[MAX_PATH] = "";
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    std::string dir(exe);
    size_t slash = dir.find_last_of("\\/");
    if (slash != std::string::npos) dir.resize(slash);
    std::string d = dir + "\\movies";
    if (CreateDirectoryA(d.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS) return d;
    CreateDirectoryA("movies", nullptr);
    return "movies";
}

static void guiMovieWrite(GuiMovie& m, App& app) {
    (void)app;
    if (!m.pipeOk) return;
    int cw = g_w, ch = g_h;
    if (cw < 2 || ch < 2) return;
    // Read the window back buffer as just rendered (window pixels, top-origin).
    if (cw == m.fullW && ch == m.fullH) {
        if (!rendererReadPixels(m.fullW, m.fullH, m.fullBuf.data())) { m.pipeOk = false; return; }
    } else {
        // Window resized during recording: resample to the starting resolution.
        m.capBuf.resize((size_t)cw * (size_t)ch * 3);
        if (!rendererReadPixels(cw, ch, m.capBuf.data())) { m.pipeOk = false; return; }
        resizeRGBBilinear(m.capBuf.data(), cw, ch, m.fullBuf.data(), m.fullW, m.fullH);
    }
    if (!m.fullPipe.write(m.fullBuf.data(), m.fullBuf.size())) { m.pipeOk = false; return; }
    resizeRGBBilinear(m.fullBuf.data(), m.fullW, m.fullH, m.smallBuf.data(), m.smallW, m.smallH);
    if (!m.smallPipe.write(m.smallBuf.data(), m.smallBuf.size())) { m.pipeOk = false; return; }
    ++m.frames;
}

bool appMovieStart(App& app) {
    if (app.movieRec) return true;
    if (!app.built) { appSetStatus(app, true, "Build a simulation before recording."); return false; }
    std::string ffmpeg = findFfmpeg();
    if (ffmpeg.empty()) {
        appSetStatus(app, true, "ffmpeg.exe not found. Put ffmpeg.exe next to the exe.");
        return false;
    }
    std::string dir = guiMovieDir();
    SYSTEMTIME st;
    GetLocalTime(&st);
    char name[96];
    snprintf(name, sizeof(name), "impact_%04d%02d%02d_%02d%02d%02d",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    std::string prefix = dir + "\\" + name;
    GuiMovie* m = new GuiMovie();
    m->prefix = prefix;
    // Full movie uses the window size as rendered (even dimensions for H.264).
    m->fullW = std::max(2, g_w & ~1);
    m->fullH = std::max(2, g_h & ~1);
    m->smallW = 640;
    int sh = (int)llround(640.0 * (double)m->fullH / (double)m->fullW);
    m->smallH = std::max(2, sh & ~1);
    m->fullBuf.resize((size_t)m->fullW * (size_t)m->fullH * 3);
    m->smallBuf.resize((size_t)m->smallW * (size_t)m->smallH * 3);
    m->everyN = std::max(1, std::min(app.movieEveryN, 30));
    if (!m->fullPipe.open(ffmpeg, m->prefix + "_full.mp4", m->fullW, m->fullH, m->fps, false, 0, m->everyN) ||
        !m->smallPipe.open(ffmpeg, m->prefix + "_small.mp4", m->smallW, m->smallH, m->fps, true, m->kbps, m->everyN)) {
        m->fullPipe.close();
        m->smallPipe.close();
        delete m;
        appSetStatus(app, true, "Could not start ffmpeg.");
        return false;
    }
    appUpdateRenderSettings(app);
    app.movieData = m;
    app.movieRec = true;
    if (m->everyN > 1)
        appSetStatus(app, false, "Recording 1 of every %d frames (%.2f fps): %s\\%s_full.mp4 ...", m->everyN, (double)m->fps / m->everyN, dir.c_str(), name);
    else
        appSetStatus(app, false, "Recording %d fps: %s\\%s_full.mp4 ...", m->fps, dir.c_str(), name);
    return true;
}

int appMovieFrames(const App& app) {
    const GuiMovie* m = (const GuiMovie*)app.movieData;
    return m ? m->frames : 0;
}

bool appMovieFinishing(const App& app) {
    const GuiMovie* m = (const GuiMovie*)app.movieData;
    return m && m->stopping;
}

void appMovieCapture(App& app) {
    GuiMovie* m = (GuiMovie*)app.movieData;
    if (!m || !app.built) return;
    double now = nowSeconds();
    double step = 1.0 / (double)m->fps;
    if (m->lastCapture < 0.0) {
        m->lastCapture = now;
        m->tick = 0;
        guiMovieWrite(*m, app);
        ++m->tick;
    } else {
        int guard = 0;
        while (now - m->lastCapture >= step && guard < 2) {
            m->lastCapture += step;
            if (m->tick % m->everyN == 0) guiMovieWrite(*m, app);
            ++m->tick;
            ++guard;
        }
        if (now - m->lastCapture > 0.5) m->lastCapture = now;
    }
    if (!m->pipeOk) {
        appMovieStop(app);
        m->fullPipe.closeStdin();
        m->smallPipe.closeStdin();
        appSetStatus(app, true, "Recording stopped: ffmpeg pipe failed.");
    }
}

void appMovieStop(App& app) {
    GuiMovie* m = (GuiMovie*)app.movieData;
    app.movieRec = false;
    if (!m || m->stopping) return;
    // Close ffmpeg input and finish encoding in the background so the UI stays responsive.
    m->stopping = true;
    m->fullPipe.closeStdin();
    m->smallPipe.closeStdin();
    appSetStatus(app, false, "Finishing movie (%d frames, %.1f s) ...", m->frames, (double)m->frames * (double)m->everyN / (double)m->fps);
}

// Called every frame while a stopped movie is being finalized. Returns true while still busy.
bool appMoviePollFinish(App& app) {
    GuiMovie* m = (GuiMovie*)app.movieData;
    if (!m || !m->stopping) return false;
    bool doneFull = m->fullPipe.isDone();
    bool doneSmall = m->smallPipe.isDone();
    if (!doneFull || !doneSmall) return true;
    int fullCode = m->fullPipe.lastExit;
    int smallCode = m->smallPipe.lastExit;
    std::string fullPath = m->prefix + "_full.mp4";
    std::string smallPath = m->prefix + "_small.mp4";
    double outFps = (double)m->fps / (double)m->everyN;
    char everyTxt[64];
    if (m->everyN > 1) snprintf(everyTxt, sizeof(everyTxt), "1 of every %d frames", m->everyN);
    else strcpy(everyTxt, "every frame");
    double duration = (double)m->frames / outFps;
    double fullMB = fileSizeOf(fullPath) / 1048576.0;
    double smallMB = fileSizeOf(smallPath) / 1048576.0;
    char report[768];
    snprintf(report, sizeof(report),
             "movie prefix: %s\r\n"
             "source: GUI recording (window as rendered), %s\r\n"
             "scenario=%d particles=%d frames=%d fps=%.2f duration=%.2f s\r\n"
             "full : %s  %dx%d  %.2f MB  ffmpeg exit %d\r\n"
             "small: %s  %dx%d  target bitrate %d kbps  %.2f MB  ffmpeg exit %d\r\n",
             m->prefix.c_str(), everyTxt, app.params.scenario, app.st.count, m->frames, outFps, duration,
             fullPath.c_str(), m->fullW, m->fullH, fullMB, fullCode,
             smallPath.c_str(), m->smallW, m->smallH, m->kbps, smallMB, smallCode);
    std::string reportPath = m->prefix + "_movie.txt";
    FILE* f = fopen(reportPath.c_str(), "wb");
    if (f) { fwrite(report, 1, strlen(report), f); fclose(f); }
    const char* base = m->prefix.c_str();
    size_t slash = m->prefix.find_last_of("\\/");
    if (slash != std::string::npos) base = m->prefix.c_str() + slash + 1;
    appSetStatus(app, false, "Saved %s_full.mp4 (%.1f MB) and _small.mp4 (%.1f MB), %d frames (%.1f s).",
                 base, fullMB, smallMB, m->frames, duration);
    delete m;
    app.movieData = nullptr;
    return false;
}

static int runMovie(HINSTANCE hInst, const std::vector<std::string>& args) {
    int scenario = args.size() > 2 ? atoi(args[2].c_str()) : 0;
    int steps = args.size() > 3 ? atoi(args[3].c_str()) : 300;
    int colorMode = args.size() > 4 ? atoi(args[4].c_str()) : 0;
    std::string prefix = args.size() > 5 ? args[5] : "movie";
    int count = args.size() > 6 ? atoi(args[6].c_str()) : 200000;
    int viewMode = args.size() > 7 ? atoi(args[7].c_str()) : 0;
    int fps = args.size() > 8 ? atoi(args[8].c_str()) : 30;
    int frameEvery = args.size() > 9 ? atoi(args[9].c_str()) : 1;
    float cutYaw = args.size() > 10 ? (float)atof(args[10].c_str()) : 0.0f;
    float cutTilt = args.size() > 11 ? (float)atof(args[11].c_str()) : 0.0f;
    float cutOffKm = args.size() > 12 ? (float)atof(args[12].c_str()) : 0.0f;
    if (scenario < 0 || scenario >= SCEN_COUNT) scenario = 0;
    if (steps < 0) steps = 0;
    if (fps < 1) fps = 1;
    if (frameEvery < 1) frameEvery = 1;
    const int FW = 1920, FH = 1080, SW = 640, SH = 360;
    std::string fullPath = prefix + "_full.mp4";
    std::string smallPath = prefix + "_small.mp4";
    std::string reportPath = prefix + "_movie.txt";
    {
        size_t sl = prefix.find_last_of("\\/");
        if (sl != std::string::npos && sl > 0) CreateDirectoryA(prefix.substr(0, sl).c_str(), nullptr);
    }
    std::string report;
    auto addLine = [&](const char* fmt, ...) {
        char buf[1024];
        va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap);
        report += buf; report += "\r\n";
    };
    std::string ffmpeg = findFfmpeg();
    if (ffmpeg.empty()) {
        addLine("ERROR: ffmpeg.exe not found. Put it in tools\\ffmpeg\\bin or set the FFMPEG environment variable.");
        FILE* f = fopen(reportPath.c_str(), "wb");
        if (f) { fwrite(report.c_str(), 1, report.size(), f); fclose(f); }
        return 2;
    }
    long long frames = (long long)((steps + frameEvery - 1) / frameEvery) + 1;
    double duration = (double)frames / (double)fps;
    double targetBytes = 9.5 * 1024.0 * 1024.0; // small file target
    int kbps = (int)(targetBytes * 8.0 / 1000.0 / (duration > 0.01 ? duration : 0.01));
    if (kbps < 100) kbps = 100;
    if (kbps > 5000) kbps = 5000;

    g_shotMode = true;
    std::string err;
    if (!createGLWindow(hInst, 640, 360, err)) {
        addLine("ERROR: %s", err.c_str()); return 1;
    }
    if (!rendererInit(err)) {
        addLine("ERROR: %s", err.c_str()); return 1;
    }
    App app;
    appInit(app);
    loadPresetIntoParams(scenario, app.params);
    app.params.particleCount = count;
    app.colorMode = colorMode;
    app.viewMode = viewMode;
    app.cutYawDeg = cutYaw;
    app.cutTiltDeg = cutTilt;
    if (!appBuild(app)) {
        addLine("ERROR: %s", app.status); return 1;
    }
    app.cutOffsetKm = cutOffKm;
    appUpdateRenderSettings(app);

    MoviePipe fullPipe, smallPipe;
    if (!fullPipe.open(ffmpeg, fullPath, FW, FH, fps, false, 0) ||
        !smallPipe.open(ffmpeg, smallPath, SW, SH, fps, true, kbps)) {
        addLine("ERROR: could not start ffmpeg.");
        return 1;
    }
    std::vector<unsigned char> fullBuf((size_t)FW * FH * 3);
    std::vector<unsigned char> smallBuf((size_t)SW * SH * 3);
    RenderParams rp;
    rp.colorMode = app.colorMode;
    rp.radiusScale = app.radiusScale;
    rp.vRef = app.init.vRef;
    bool pipeOk = true;
    auto captureFrame = [&]() {
        app.sim.updateStats();
        app.st = app.sim.stats();
        app.sim.packRender(rp);
        if (!rendererRenderOffscreen(FW, FH, app.sim.renderPosRad(), app.sim.renderColor(), app.sim.count(), app.cam, app.rs, fullBuf.data())) {
            pipeOk = false; return;
        }
        if (!fullPipe.write(fullBuf.data(), fullBuf.size())) pipeOk = false;
        downscaleRGB(fullBuf.data(), FW, FH, smallBuf.data(), SW, SH);
        if (!smallPipe.write(smallBuf.data(), smallBuf.size())) pipeOk = false;
    };
    captureFrame();
    for (int done = 0; done < steps && pipeOk; ) {
        int n = std::min(frameEvery, steps - done);
        app.sim.step(n);
        app.sim.synchronize();
        done += n;
        captureFrame();
    }
    int fullCode = fullPipe.close();
    int smallCode = smallPipe.close();
    app.sim.updateStats();
    app.st = app.sim.stats();
    addLine("movie prefix: %s", prefix.c_str());
    addLine("scenario=%d particles=%d colorMode=%d viewMode=%d", scenario, app.st.count, colorMode, viewMode);
    addLine("steps=%d frameEvery=%d fps=%d frames=%lld duration=%.2f s simTime=%.2f s", steps, frameEvery, fps, frames, duration, app.st.simTime);
    addLine("full : %s  %dx%d  %.2f MB  ffmpeg exit %d", fullPath.c_str(), FW, FH, fileSizeOf(fullPath) / 1048576.0, fullCode);
    addLine("small: %s  %dx%d  target bitrate %d kbps  %.2f MB  ffmpeg exit %d", smallPath.c_str(), SW, SH, kbps, fileSizeOf(smallPath) / 1048576.0, smallCode);
    if (!pipeOk) addLine("WARNING: frame pipe failed before the end.");
    FILE* f = fopen(reportPath.c_str(), "wb");
    if (f) { fwrite(report.c_str(), 1, report.size(), f); fclose(f); }
    if (!pipeOk) addLine("ERROR: frame pipe failed");
    rendererShutdown();
    if (g_hglrc) { wglMakeCurrent(nullptr, nullptr); wglDeleteContext(g_hglrc); }
    if (g_hdc) ReleaseDC(g_hwnd, g_hdc);
    if (g_hwnd) DestroyWindow(g_hwnd);
    return pipeOk ? 0 : 3;
}

// ---------------------------------------------------------------------------
// GUI
// ---------------------------------------------------------------------------
static int runGui(HINSTANCE hInst) {
    std::string err;
    if (!createGLWindow(hInst, 1600, 960, err)) {
        MessageBoxA(nullptr, err.c_str(), "Impact Simulator error", MB_OK);
        return 1;
    }
    if (!rendererInit(err)) {
        MessageBoxA(nullptr, err.c_str(), "Impact Simulator error", MB_OK);
        return 1;
    }
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 6.0f;
    style.FrameRounding = 4.0f;
    style.Colors[ImGuiCol_WindowBg].w = 0.90f;
    style.Colors[ImGuiCol_TitleBg] = ImVec4(0.10f, 0.12f, 0.18f, 1.0f);
    style.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.14f, 0.18f, 0.28f, 1.0f);
    style.Colors[ImGuiCol_Button] = ImVec4(0.20f, 0.28f, 0.45f, 1.0f);
    style.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.26f, 0.38f, 0.62f, 1.0f);
    style.Colors[ImGuiCol_ButtonActive] = ImVec4(0.32f, 0.46f, 0.75f, 1.0f);
    ImGui_ImplWin32_Init(g_hwnd);
    ImGui_ImplOpenGL3_Init("#version 330");

    App app;
    appInit(app);
    appBuild(app);

    double lastTime = nowSeconds();
    double fpsAccum = 0.0;
    int fpsFrames = 0;
    while (g_running) {
        MSG msg;
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
            if (msg.message == WM_QUIT) g_running = false;
        }
        if (!g_running) break;
        if (g_w < 1 || g_h < 1) { Sleep(10); continue; }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        // Camera controls (left/right drag = orbit, middle drag = pan, wheel = zoom)
        float rr = std::max(app.init.domainRadius, 1.0f);
        float minDist = 0.01f * rr, maxDist = 60.0f * rr;
        if (!io.WantCaptureMouse) {
            CamBasis cb;
            computeCamera(app.cam, g_w, g_h, cb);
            if (ImGui::IsMouseDragging(ImGuiMouseButton_Left) || ImGui::IsMouseDragging(ImGuiMouseButton_Right)) {
                app.cam.yawDeg -= io.MouseDelta.x * 0.25f;
                app.cam.pitchDeg = clampf(app.cam.pitchDeg + io.MouseDelta.y * 0.25f, -85.0f, 85.0f);
                if (app.cam.yawDeg > 180.0f) app.cam.yawDeg -= 360.0f;
                if (app.cam.yawDeg < -180.0f) app.cam.yawDeg += 360.0f;
                app.autoOrbit = false;
            }
            if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
                float scale = app.cam.dist * 0.0014f;
                app.cam.targetX -= (cb.right[0] * io.MouseDelta.x - cb.up[0] * io.MouseDelta.y) * scale;
                app.cam.targetY -= (cb.right[1] * io.MouseDelta.x - cb.up[1] * io.MouseDelta.y) * scale;
                app.cam.targetZ -= (cb.right[2] * io.MouseDelta.x - cb.up[2] * io.MouseDelta.y) * scale;
            }
            if (io.MouseWheel != 0.0f) {
                app.cam.dist *= std::exp(-io.MouseWheel * 0.12f);
                app.cam.dist = clampf(app.cam.dist, minDist, maxDist);
            }
        }
        if (!io.WantTextInput) {
            if (ImGui::IsKeyPressed(ImGuiKey_Space)) {
                if (app.built) app.playing = !app.playing;
            }
            if (ImGui::IsKeyPressed(ImGuiKey_Home, false)) appResetCamera(app);
            float ky = 0.0f, kp = 0.0f;
            if (ImGui::IsKeyDown(ImGuiKey_LeftArrow)) ky += 1.0f;
            if (ImGui::IsKeyDown(ImGuiKey_RightArrow)) ky -= 1.0f;
            if (ImGui::IsKeyDown(ImGuiKey_UpArrow)) kp += 1.0f;
            if (ImGui::IsKeyDown(ImGuiKey_DownArrow)) kp -= 1.0f;
            if (ky != 0.0f || kp != 0.0f) {
                double fdt = nowSeconds() - lastTime;
                if (fdt > 0.1) fdt = 0.1;
                app.cam.yawDeg += ky * 70.0f * (float)fdt;
                app.cam.pitchDeg = clampf(app.cam.pitchDeg + kp * 50.0f * (float)fdt, -85.0f, 85.0f);
                app.autoOrbit = false;
            }
            if (ImGui::IsKeyDown(ImGuiKey_Equal) || ImGui::IsKeyDown(ImGuiKey_KeypadAdd)) {
                double fdt = nowSeconds() - lastTime;
                if (fdt > 0.1) fdt = 0.1;
                app.cam.dist = clampf(app.cam.dist * std::exp(-1.4f * (float)fdt), minDist, maxDist);
            }
            if (ImGui::IsKeyDown(ImGuiKey_Minus) || ImGui::IsKeyDown(ImGuiKey_KeypadSubtract)) {
                double fdt = nowSeconds() - lastTime;
                if (fdt > 0.1) fdt = 0.1;
                app.cam.dist = clampf(app.cam.dist * std::exp(1.4f * (float)fdt), minDist, maxDist);
            }
        }
        if (app.autoOrbit) {
            double fdt = nowSeconds() - lastTime;
            if (fdt > 0.1) fdt = 0.1;
            app.cam.yawDeg += 18.0f * (float)fdt;
            if (app.cam.yawDeg > 180.0f) app.cam.yawDeg -= 360.0f;
        }

        drawUI(app);
        appUpdateRenderSettings(app);

        // Split view layout: 2 columns x 3 rows to the right of the UI panel.
        const int splitX0 = (g_w > 520) ? 424 : 0;
        const int splitCols = 2, splitRows = 3;
        const int splitW = (g_w - splitX0) / splitCols;
        const int splitH = g_h / splitRows;
        if (app.built) {
            if (app.playing) {
                double ts = nowSeconds();
                app.sim.step(app.stepsPerFrame);
                app.sim.synchronize();
                double dtStep = nowSeconds() - ts;
                app.lastStepMs = 1000.0 * dtStep / (double)std::max(1, app.stepsPerFrame);
            }
            app.sim.updateStats();
            app.st = app.sim.stats();
            if (app.splitView) {
                const float* posRad = app.sim.renderPosRad();
                for (int m = 0; m < 6; ++m) {
                    RenderParams rp;
                    rp.colorMode = m;
                    rp.radiusScale = app.radiusScale;
                    rp.vRef = app.init.vRef;
                    app.sim.packRender(rp);
                    int cx = splitX0 + (m % splitCols) * splitW;
                    int cy = g_h - ((m / splitCols) + 1) * splitH;
                    rendererDrawSub(posRad, app.sim.renderColor(), app.sim.count(), cx, cy, splitW, splitH, app.cam, app.rs);
                }
            } else {
                RenderParams rp;
                rp.colorMode = app.colorMode;
                rp.radiusScale = app.radiusScale;
                rp.vRef = app.init.vRef;
                app.sim.packRender(rp);
                rendererDraw(app.sim.renderPosRad(), app.sim.renderColor(), app.sim.count(), g_w, g_h, app.cam, app.rs);
            }
        } else if (app.splitView) {
            for (int m = 0; m < 6; ++m) {
                int cx = splitX0 + (m % splitCols) * splitW;
                int cy = g_h - ((m / splitCols) + 1) * splitH;
                rendererDrawSub(nullptr, nullptr, 0, cx, cy, splitW, splitH, app.cam, app.rs);
            }
        } else {
            rendererDraw(nullptr, nullptr, 0, g_w, g_h, app.cam, app.rs);
        }
        if (app.splitView) {
            // Mode names over each viewport (same view and camera in all six).
            static const char* splitNames[6] = {"Temperature", "Pressure", "Density", "Velocity", "Material", "Damage"};
            ImDrawList* dl = ImGui::GetBackgroundDrawList();
            for (int m = 0; m < 6; ++m) {
                int x0 = splitX0 + (m % splitCols) * splitW;
                int y0 = (m / splitCols) * splitH;
                dl->AddRect(ImVec2((float)x0, (float)y0), ImVec2((float)(x0 + splitW - 1), (float)(y0 + splitH - 1)), IM_COL32(110, 130, 165, 110));
                ImVec2 ts = ImGui::CalcTextSize(splitNames[m]);
                dl->AddRectFilled(ImVec2((float)x0 + 8.0f, (float)y0 + 8.0f), ImVec2((float)x0 + 8.0f + ts.x + 14.0f, (float)y0 + 8.0f + ts.y + 7.0f), IM_COL32(0, 0, 0, 155), 4.0f);
                dl->AddText(ImVec2((float)x0 + 15.0f, (float)y0 + 11.0f), IM_COL32(255, 255, 255, 255), splitNames[m]);
            }
        }

        ImGui::Render();
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        // Record the finished window image (3D view + UI) before it is shown.
        if (app.movieRec) appMovieCapture(app);
        SwapBuffers(g_hdc);

        double tNow = nowSeconds();
        fpsAccum += tNow - lastTime;
        ++fpsFrames;
        if (fpsAccum > 0.4) {
            app.fps = (float)(fpsFrames / fpsAccum);
            fpsAccum = 0.0;
            fpsFrames = 0;
        }
        lastTime = tNow;
    }

    if (app.movieRec) appMovieStop(app);
    while (appMoviePollFinish(app)) Sleep(50);
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    app.sim.shutdown();
    rendererShutdown();
    if (g_hglrc) { wglMakeCurrent(nullptr, nullptr); wglDeleteContext(g_hglrc); }
    if (g_hdc) ReleaseDC(g_hwnd, g_hdc);
    return 0;
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrev, PWSTR lpCmdLine, int nShowCmd) {
    (void)hPrev; (void)lpCmdLine; (void)nShowCmd;
    SetProcessDPIAware();
    int argc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::string> args;
    for (int i = 0; i < argc; ++i) {
        int n = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, nullptr, 0, nullptr, nullptr);
        std::string s(n > 0 ? n - 1 : 0, '\0');
        if (n > 1) WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, &s[0], n, nullptr, nullptr);
        args.push_back(s);
    }
    if (wargv) LocalFree(wargv);
    if (args.size() > 1 && args[1] == "--headless") return runHeadless(args);
    if (args.size() > 1 && args[1] == "--shot") return runShot(hInst, args, false);
    if (args.size() > 1 && args[1] == "--uishot") return runShot(hInst, args, true);
    if (args.size() > 1 && args[1] == "--movie") return runMovie(hInst, args);
    return runGui(hInst);
}
