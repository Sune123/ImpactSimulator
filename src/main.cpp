// Impact Simulator: Win32 + WGL window, main loop, App state helpers, headless/screenshot modes.
#define NOMINMAX
#include <windows.h>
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

void appUpdateRenderSettings(App& app) {
    RenderSettings& rs = app.rs;
    rs.cutEnabled = (app.viewMode == 1) ? 1 : 0;
    float nx = (app.cutAxis == 0) ? 1.0f : 0.0f;
    float ny = (app.cutAxis == 1) ? 1.0f : 0.0f;
    float nz = (app.cutAxis == 2) ? 1.0f : 0.0f;
    if (app.cutInvert) { nx = -nx; ny = -ny; nz = -nz; }
    rs.cutNormalX = nx; rs.cutNormalY = ny; rs.cutNormalZ = nz;
    float c[3] = {app.init.domainCenter[0], app.init.domainCenter[1], app.init.domainCenter[2]};
    float dc = nx * c[0] + ny * c[1] + nz * c[2];
    rs.cutD = dc + (app.cutInvert ? -1.0f : 1.0f) * app.cutOffsetKm * 1000.0f;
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
    if (count >= 30000 && count <= 800000) app.params.particleCount = count;
    app.colorMode = 0;
    app.viewMode = 0;
    app.cutAxis = 0;
    app.cutInvert = false;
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
    if (appBuild(app)) {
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

        // Camera controls (right drag = orbit, middle drag = pan, wheel = zoom)
        if (!io.WantCaptureMouse) {
            CamBasis cb;
            computeCamera(app.cam, g_w, g_h, cb);
            if (ImGui::IsMouseDragging(ImGuiMouseButton_Right)) {
                app.cam.yawDeg -= io.MouseDelta.x * 0.25f;
                app.cam.pitchDeg = clampf(app.cam.pitchDeg + io.MouseDelta.y * 0.25f, -85.0f, 85.0f);
            }
            if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
                float scale = app.cam.dist * 0.0014f;
                app.cam.targetX -= (cb.right[0] * io.MouseDelta.x - cb.up[0] * io.MouseDelta.y) * scale;
                app.cam.targetY -= (cb.right[1] * io.MouseDelta.x - cb.up[1] * io.MouseDelta.y) * scale;
                app.cam.targetZ -= (cb.right[2] * io.MouseDelta.x - cb.up[2] * io.MouseDelta.y) * scale;
            }
            if (io.MouseWheel != 0.0f) {
                float rr = std::max(app.init.domainRadius, 1.0f);
                app.cam.dist *= std::exp(-io.MouseWheel * 0.12f);
                app.cam.dist = clampf(app.cam.dist, 0.02f * rr, 60.0f * rr);
            }
        }
        if (!io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Space)) {
            if (app.built) app.playing = !app.playing;
        }

        drawUI(app);
        appUpdateRenderSettings(app);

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
            RenderParams rp;
            rp.colorMode = app.colorMode;
            rp.radiusScale = app.radiusScale;
            rp.vRef = app.init.vRef;
            app.sim.packRender(rp);
            rendererDraw(app.sim.renderPosRad(), app.sim.renderColor(), app.sim.count(), g_w, g_h, app.cam, app.rs);
        } else {
            rendererDraw(nullptr, nullptr, 0, g_w, g_h, app.cam, app.rs);
        }

        ImGui::Render();
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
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
    return runGui(hInst);
}
