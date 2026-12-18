// Application state shared by main.cpp and ui.cpp.
#pragma once
#include "sim.h"
#include "scenario.h"
#include "renderer.h"

struct App {
    Sim sim;
    SimParams params;
    SimInitData init;
    SimStats st;
    bool built = false;
    bool playing = false;
    int stepsPerFrame = 1;
    int presetIndex = 0;
    int colorMode = 0;
    int viewMode = 0;       // 0 = space view, 1 = cross-section
    int cutAxis = 0;        // 0 = X, 1 = Y, 2 = Z
    bool cutInvert = false;
    float cutOffsetKm = 0.0f;
    float radiusScale = 1.0f;
    Camera cam = {0, 0, 0, 60.0f, 15.0f, 1.0e7f, 45.0f};
    RenderSettings rs = {0, 1, 0, 0, 0};
    char status[512] = "";
    bool statusError = false;
    double lastStepMs = 0.0;
    float fps = 60.0f;
};

void appInit(App& app);
bool appBuild(App& app);
void appApplyPreset(App& app, int idx, bool rebuild);
void appResetCamera(App& app);
void appUpdateRenderSettings(App& app);
void appSetStatus(App& app, bool error, const char* fmt, ...);
void drawUI(App& app);
