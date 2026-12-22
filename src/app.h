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
    bool movieRec = false;   // GUI movie recording active
    void* movieData = nullptr;
    int movieEveryN = 1;     // record only every Nth captured frame (movie fps = 30 / N)
    int stepsPerFrame = 1;
    int presetIndex = 0;
    int colorMode = 0;
    int viewMode = 0;       // 0 = space view, 1 = cross-section
    bool splitView = false; // show 6 equal viewports, one per color mode
    float cutYawDeg = 0.0f;   // cut plane normal azimuth (0 = +X, 90 = +Y)
    float cutTiltDeg = 0.0f;  // cut plane normal elevation (90 = +Z)
    bool cutInvert = false;
    bool cutPlaneOn = true;   // show the plane outline and grid
    float cutOffsetKm = 0.0f;
    float radiusScale = 1.0f;
    bool autoOrbit = false;
    Camera cam = {0, 0, 0, 60.0f, 15.0f, 1.0e7f, 45.0f};
    RenderSettings rs = {};
    char status[512] = "";
    bool statusError = false;
    double lastStepMs = 0.0;
    float fps = 60.0f;
};

void appInit(App& app);
bool appBuild(App& app);
void appApplyPreset(App& app, int idx, bool rebuild);
void appResetCamera(App& app);
float appCutRangeKm(const App& app);
bool appMovieStart(App& app);
void appMovieStop(App& app);
void appMovieCapture(App& app);
int appMovieFrames(const App& app);
bool appMoviePollFinish(App& app);
bool appMovieFinishing(const App& app);
void appUpdateRenderSettings(App& app);
void appSetStatus(App& app, bool error, const char* fmt, ...);
void drawUI(App& app);
