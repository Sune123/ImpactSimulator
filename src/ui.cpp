#include "app.h"
#include "imgui.h"
#include "materials.h"
#include "math3d.h"
#include <cstdio>
#include <cstring>
#include <cmath>
#include <cstdarg>
#include <algorithm>

static void fmtSI(double v, const char* unit, char* buf, size_t n) {
    double a = std::fabs(v);
    const char* prefix = "";
    double s = 1.0;
    if (a >= 1e24) { prefix = "Y"; s = 1e24; }
    else if (a >= 1e21) { prefix = "Z"; s = 1e21; }
    else if (a >= 1e18) { prefix = "E"; s = 1e18; }
    else if (a >= 1e15) { prefix = "P"; s = 1e15; }
    else if (a >= 1e12) { prefix = "T"; s = 1e12; }
    else if (a >= 1e9) { prefix = "G"; s = 1e9; }
    else if (a >= 1e6) { prefix = "M"; s = 1e6; }
    else if (a >= 1e3) { prefix = "k"; s = 1e3; }
    else if (a >= 1.0) { prefix = ""; s = 1.0; }
    else if (a >= 1e-3) { prefix = "m"; s = 1e-3; }
    else { prefix = "u"; s = 1e-6; }
    snprintf(buf, n, "%.3f %s%s", v / s, prefix, unit);
}

static void fmtTime(double t, char* buf, size_t n) {
    if (t < 120.0) snprintf(buf, n, "%.2f s", t);
    else if (t < 7200.0) snprintf(buf, n, "%.2f min", t / 60.0);
    else if (t < 172800.0) snprintf(buf, n, "%.2f hours", t / 3600.0);
    else snprintf(buf, n, "%.2f days", t / 86400.0);
}

static const char* MAT_NAMES[] = {"Granite", "Iron", "Basalt", "Ice"};

static void drawLegend(App& app) {
    Camera& cam = app.cam;
    (void)cam;
    ImGui::SeparatorText("Color scale");
    char vref[64];
    fmtSI(app.init.vRef, "m/s", vref, sizeof(vref));
    if (app.splitView) {
        ImGui::TextWrapped("Split view: each panel shows the same view with one color mode: Temperature, Pressure, Density, Velocity, Material and Damage. Turn off Split 6 views to read the scale of one mode here.");
        return;
    }
    switch (app.colorMode) {
        case 0:
            ImGui::TextWrapped("Temperature from shock heating (approx.): dark red = 300 K, orange ~30,000 K, yellow-white up to 1,000,000 K.");
            break;
        case 1:
            ImGui::TextWrapped("Pressure, signed log scale: dark blue 0.1 MPa -> cyan -> green -> yellow -> white 3 TPa. Tension: light blue, brighter = stronger.");
            break;
        case 2:
            ImGui::TextWrapped("Density, log scale: dark (16 kg/m^3) -> purple -> orange -> pale yellow (16,000 kg/m^3).");
            break;
        case 3:
            ImGui::TextWrapped("Speed: dark blue = 0, cyan -> green -> yellow -> red = full scale (%s).", vref);
            break;
        case 4:
            ImGui::TextWrapped("Material: granite = brown-grey, iron = blue-grey, basalt = dark grey, ice = pale blue. Earth and Moon use their own silicate colours.");
            break;
        default:
            ImGui::TextWrapped("Damage: grey = intact, orange = partly broken, dark red = fully broken (behaves as a liquid).");
            break;
    }
}

void drawUI(App& app) {
    ImGuiIO& io = ImGui::GetIO();
    float winH = io.DisplaySize.y;
    ImGui::SetNextWindowPos(ImVec2(10, 10), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(404, winH - 20), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8, 1));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6, 2));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10, 5));
    ImGui::Begin("Impact Simulator", nullptr, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);

    const PresetDef* presets = getPresets();
    static const char* presetNames[SCEN_COUNT] = {presets[0].name, presets[1].name, presets[2].name, presets[3].name};

    // ---------------- Scenario ----------------
    ImGui::SeparatorText("Scenario");
    int sel = app.presetIndex;
    if (ImGui::Combo("Preset", &sel, presetNames, SCEN_COUNT)) {
        appApplyPreset(app, sel, true);
    }
    ImGui::TextWrapped("%s", presets[app.presetIndex].description);

    bool global = (app.params.scenario == SCEN_MOON_EARTH);
    ImGui::Spacing();

    // ---------------- Impactor ----------------
    ImGui::SeparatorText("Impactor and target");
    if (!global) {
        float rKm = app.params.impactorRadius / 1000.0f;
        if (ImGui::SliderFloat("Impactor radius", &rKm, 0.005f, 30.0f, "%.3f km", ImGuiSliderFlags_Logarithmic)) {
            app.params.impactorRadius = rKm * 1000.0f;
        }
        float ratio = app.params.targetWidthR;
        if (ImGui::SliderFloat("Target block width", &ratio, 10.0f, 60.0f, "%.0f x impactor R")) {
            app.params.targetWidthR = ratio;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Width of the target block in impactor radii.\nThe block depth grows with it. Press Build / Reset to apply.");
    } else {
        float moonKm = app.params.impactorRadius / 1000.0f;
        if (ImGui::SliderFloat("Moon radius", &moonKm, 500.0f, 3500.0f, "%.0f km")) {
            app.params.impactorRadius = moonKm * 1000.0f;
        }
        float earthKm = app.params.earthRadius / 1000.0f;
        if (ImGui::SliderFloat("Earth radius", &earthKm, 4000.0f, 10000.0f, "%.0f km")) {
            app.params.earthRadius = earthKm * 1000.0f;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Moon and Earth sizes can be set independently.\nDensity stays the same, so mass grows with size. Press Build / Reset to apply.");
        float eR = std::max(app.params.earthRadius, 1.0f);
        ImGui::Text("Moon / Earth radius ratio: %.3f", app.params.impactorRadius / eR);
    }
    float speedKm = app.params.impactSpeed / 1000.0f;
    if (ImGui::SliderFloat("Impact speed", &speedKm, 3.0f, 70.0f, "%.1f km/s")) {
        app.params.impactSpeed = speedKm * 1000.0f;
    }
    ImGui::SliderFloat("Impact angle", &app.params.impactAngleDeg, 0.0f, 80.0f, "%.0f deg");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("0 deg = head-on (straight down), 80 deg = grazing");
    if (!global) {
        int impMat = app.params.impactorMat;
        if (ImGui::Combo("Impactor material", &impMat, MAT_NAMES, 4)) app.params.impactorMat = impMat;
        int tgtMat = app.params.targetMat;
        if (ImGui::Combo("Target material", &tgtMat, MAT_NAMES, 4)) app.params.targetMat = tgtMat;
    } else {
                    ImGui::TextWrapped("Earth: iron core (0.546 R, density 11000-12800 kg/m^3, about 4200-6000 K) and silicate mantle (3300-5500 kg/m^3), with a hydrostatic pressure profile (about 360 GPa at the centre). Moon: uniform density silicate (3344 kg/m^3). Both bodies are built close to hydrostatic equilibrium.");
    }

    // ---------------- Model ----------------
    ImGui::SeparatorText("Model");
    int nPart = app.params.particleCount;
    int minP = global ? 30000 : 50000;
    if (ImGui::SliderInt("Particles", &nPart, minP, 10000000, "%d")) app.params.particleCount = nPart;
    static const char* gravNames[3] = {"Fast (theta 0.70, d7)", "Balanced (theta 0.55, d8)", "Accurate (theta 0.40, d8)"};
    ImGui::SetNextItemWidth(250);
    ImGui::Combo("Self-gravity", &app.params.gravityAccuracy, gravNames, 3);
    if (ImGui::Button("Build / Reset simulation", ImVec2(-1, 28))) {
        appBuild(app);
    }
    if (app.status[0]) {
        ImVec4 col = app.statusError ? ImVec4(1.0f, 0.45f, 0.35f, 1.0f) : ImVec4(0.65f, 0.85f, 0.65f, 1.0f);
        ImGui::TextColored(col, "%s", app.status);
    }

    // ---------------- Playback ----------------
    ImGui::SeparatorText("Playback");
    if (ImGui::Button(app.playing ? "Pause" : "Play", ImVec2(110, 26))) app.playing = !app.playing;
    ImGui::SameLine();
    if (ImGui::Button("Step", ImVec2(80, 26))) {
        if (app.built) {
            app.sim.step(1);
            app.sim.updateStats();
            app.st = app.sim.stats();
        }
    }
    ImGui::SameLine();
    ImGui::SliderInt("Steps per frame", &app.stepsPerFrame, 1, 8);
    {
        bool wasRec = app.movieRec;
        bool finishing = appMovieFinishing(app);
        char recLabel[96];
        // "###movieRec" keeps the ImGui ID stable even when the label text changes every frame.
        if (wasRec) {
            int frames = appMovieFrames(app);
            snprintf(recLabel, sizeof(recLabel), "Stop recording (%d frames, %.1f s)###movieRec", frames, frames * (double)app.movieEveryN / 30.0);
        } else if (finishing) {
            snprintf(recLabel, sizeof(recLabel), "Finishing movie ...###movieRec");
        } else {
            snprintf(recLabel, sizeof(recLabel), "Record movie###movieRec");
        }
        if (wasRec) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.14f, 0.12f, 1.0f));
        if (finishing) ImGui::BeginDisabled();
        if (ImGui::Button(recLabel, ImVec2(-1, 26))) {
            if (wasRec) appMovieStop(app);
            else appMovieStart(app);
        }
        if (finishing) ImGui::EndDisabled();
        if (wasRec) ImGui::PopStyleColor();
        // Never show the tooltip while recording: it would float over the captured screen image.
        if (!app.movieRec && ImGui::IsItemHovered()) ImGui::SetTooltip("Record the window exactly as you see it, including your camera angle, zoom, cut plane and the panel.\nWrites movies\\impact_<date>_<time>_full.mp4 (window size) and a small _small.mp4 (640 px wide, about 9 MB per minute) next to the exe.\nPress Stop recording to finish and save the files.");
        ImGui::BeginDisabled(wasRec || finishing);
        ImGui::SliderInt("Every Nth", &app.movieEveryN, 1, 30, "1 of %d");
        ImGui::EndDisabled();
        if (!app.movieRec && ImGui::IsItemHovered()) ImGui::SetTooltip("Write only 1 of every N captured frames. The movie frame rate becomes 30/N fps, so the movie length stays the same.\nHigher N = lighter recording and smaller file. 1 = full 30 fps.");
    }

    // ---------------- Camera ----------------
    ImGui::SeparatorText("Camera");
    {
        float rr = std::max(app.init.domainRadius, 1.0f);
        float minD = 0.01f * rr, maxD = 60.0f * rr;
        if (ImGui::Button("Zoom in", ImVec2(86, 26))) app.cam.dist = clampf(app.cam.dist * 0.75f, minD, maxD);
        ImGui::SameLine();
        if (ImGui::Button("Zoom out", ImVec2(86, 26))) app.cam.dist = clampf(app.cam.dist * 1.333f, minD, maxD);
        ImGui::SameLine();
        if (ImGui::Button("Reset view", ImVec2(160, 26))) appResetCamera(app);
        if (ImGui::Button("Front", ImVec2(80, 24))) { app.cam.yawDeg = -90.0f; app.cam.pitchDeg = 0.0f; app.autoOrbit = false; }
        ImGui::SameLine();
        if (ImGui::Button("Side", ImVec2(80, 24))) { app.cam.yawDeg = 0.0f; app.cam.pitchDeg = 0.0f; app.autoOrbit = false; }
        ImGui::SameLine();
        if (ImGui::Button("Top", ImVec2(80, 24))) { app.cam.pitchDeg = 85.0f; app.autoOrbit = false; }
        ImGui::SameLine();
        ImGui::Checkbox("Auto-orbit", &app.autoOrbit);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Slowly turn the camera around the target so you see the event from all sides.");
    }

    // ---------------- View ----------------
    ImGui::SeparatorText("View");
    ImGui::RadioButton("Space view", &app.viewMode, 0);
    ImGui::SameLine();
    ImGui::RadioButton("Cross-section", &app.viewMode, 1);
    static const char* colorNames[6] = {"Temperature", "Pressure", "Density", "Velocity", "Material", "Damage"};
    ImGui::BeginDisabled(app.splitView);
    ImGui::Combo("Color mode", &app.colorMode, colorNames, 6);
    ImGui::EndDisabled();
    if (ImGui::Checkbox("Split 6 views", &app.splitView)) {}
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Show 6 equal viewports with the same camera and cut plane,\none per color mode: Temperature, Pressure, Density, Velocity, Material, Damage.");
    if (ImGui::SliderFloat("Particle size", &app.radiusScale, 0.4f, 2.5f, "%.2fx")) {}
    if (app.viewMode == 1) {
        if (ImGui::Button("X plane", ImVec2(110, 24))) { app.cutYawDeg = 0.0f; app.cutTiltDeg = 0.0f; }
        ImGui::SameLine();
        if (ImGui::Button("Y plane", ImVec2(110, 24))) { app.cutYawDeg = 90.0f; app.cutTiltDeg = 0.0f; }
        ImGui::SameLine();
        if (ImGui::Button("Z plane", ImVec2(110, 24))) { app.cutYawDeg = 0.0f; app.cutTiltDeg = 90.0f; }
        ImGui::SliderFloat("Plane yaw", &app.cutYawDeg, -180.0f, 180.0f, "%.0f deg");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Direction of the cut plane normal around the vertical axis.\n0 = X plane (side cut), 90 = Y plane (front/back cut).");
        ImGui::SliderFloat("Plane tilt", &app.cutTiltDeg, -90.0f, 90.0f, "%.0f deg");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Tilt of the cut plane normal away from horizontal.\n90 = Z plane (horizontal cut, top/bottom).");
        float maxKm = appCutRangeKm(app);
        if (maxKm < 1e-3f) maxKm = 1e-3f;
        app.cutOffsetKm = clampf(app.cutOffsetKm, -maxKm, maxKm);
        ImGui::SliderFloat("Cut position", &app.cutOffsetKm, -maxKm, maxKm, "%.2f km");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Move the plane along its normal.\n0 = through the centre of the impact site.");
        ImGui::Checkbox("Invert cut side", &app.cutInvert);
        ImGui::SameLine();
        ImGui::Checkbox("Show plane", &app.cutPlaneOn);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Draw the cut plane outline and grid so you can see where it cuts.");
        if (ImGui::Button("Center cut", ImVec2(130, 24))) app.cutOffsetKm = 0.0f;
        ImGui::SameLine();
        if (ImGui::Button("Reset cut", ImVec2(130, 24))) { app.cutYawDeg = 0.0f; app.cutTiltDeg = 0.0f; app.cutOffsetKm = 0.0f; app.cutInvert = false; app.cutPlaneOn = true; }
    }
    drawLegend(app);

    // ---------------- Statistics ----------------
    ImGui::SeparatorText("Simulation state");
    if (app.built) {
        const SimStats& st = app.st;
        char b1[64], b2[64], b3[64], b4[64], b5[64], b6[64], b7[64], b8[64];
        fmtTime(st.simTime, b1, sizeof(b1));
        fmtTime(st.dt, b2, sizeof(b2));
        fmtSI(st.kinetic, "J", b3, sizeof(b3));
        fmtSI(st.internal, "J", b4, sizeof(b4));
        fmtSI(st.potentialSelf + st.potentialCentral, "J", b5, sizeof(b5));
        fmtSI(st.total, "J", b6, sizeof(b6));
        ImGui::Text("Sim time: %s (dt %s)   Steps %lld", b1, b2, st.stepCount);
        ImGui::Text("Step %.2f ms   FPS %.0f   (%d particles)", app.lastStepMs, app.fps, st.count);
        ImGui::Text("Kinetic energy:   %s", b3);
        ImGui::Text("Internal (heat):  %s", b4);
        ImGui::Text("Potential energy: %s", b5);
        ImGui::Text("Total energy:     %s", b6);
        double dE = st.total - st.totalInitial;
        double rel = (st.impactEnergy > 0.0) ? dE / st.impactEnergy * 100.0 : 0.0;
        fmtSI(dE, "J", b7, sizeof(b7));
        double relTot = (std::fabs(st.totalInitial) > 1e-30) ? dE / std::fabs(st.totalInitial) * 100.0 : 0.0;
        ImGui::Text("Drift: %s (%.3f %% |E0|, %.2f %% impE)", b7, relTot, rel);
        double mom = std::sqrt(st.momentum[0] * st.momentum[0] + st.momentum[1] * st.momentum[1] + st.momentum[2] * st.momentum[2]);
        fmtSI(mom, "kg m/s", b8, sizeof(b8));
        ImGui::Text("Momentum:         %s", b8);
        fmtSI(st.impactEnergy, "J", b3, sizeof(b3));
        fmtSI(st.impactorMass, "kg", b4, sizeof(b4));
        ImGui::Text("Impactor:   %s at %s", b4, [&]() { static char s[64]; fmtSI(app.init.impactorSpeed, "m/s", s, sizeof(s)); return s; }());
        ImGui::Text("Impact energy:    %s", b3);
        fmtSI(st.ejectedMass, "kg", b5, sizeof(b5));
        fmtSI(st.escapedMass, "kg", b6, sizeof(b6));
        double totalMass = app.init.planetMass + app.init.impactorMass + 1e-9;
        ImGui::Text("Ejected %s (%.2f%%)  Escaped %s (%.2f%%)", b5, 100.0 * st.ejectedMass / totalMass, b6, 100.0 * st.escapedMass / totalMass);
        fmtSI(st.maxPressure, "Pa", b7, sizeof(b7));
        fmtSI(st.maxVel, "m/s", b8, sizeof(b8));
        ImGui::Text("Max T %.0f K   |P| %s   v %s", st.maxTemp, b7, b8);
    } else {
        ImGui::TextWrapped("No simulation loaded.");
    }
    ImGui::End();
    ImGui::PopStyleVar(3);

    // ---------------- Overlay hints (hidden in split view so the 6 panels stay clean) ----------------
    if (app.splitView) return;
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 10, 10), ImGuiCond_Always, ImVec2(1, 0));
    ImGui::SetNextWindowBgAlpha(0.55f);
    ImGui::Begin("##hud", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove);
    if (app.splitView)
        ImGui::Text("%s  |  Split 6 views: all color modes  |  %s", presets[app.presetIndex].name, app.viewMode == 0 ? "Space view" : "Cross-section");
    else
        ImGui::Text("%s  |  %s  |  %s", presets[app.presetIndex].name, colorNames[app.colorMode], app.viewMode == 0 ? "Space view" : "Cross-section");
    if (app.built) {
        double kmPerUnit = 1.0 / 1000.0;
        if (app.init.globalMode) ImGui::Text("Planet radius: %.0f km  |  Moon radius: %.0f km", app.init.planetRadius * kmPerUnit, (double)app.params.impactorRadius * kmPerUnit);
        else ImGui::Text("Target block: %.0f x %.0f km, depth %.0f km", app.init.blockW * kmPerUnit, app.init.blockW * kmPerUnit, app.init.blockD * kmPerUnit);
    }
    ImGui::TextDisabled("Left/Right-drag: orbit   Middle-drag: pan   Wheel or +/-: zoom\nArrow keys: orbit   Home: reset view   Space: play/pause");
    ImGui::End();
}
