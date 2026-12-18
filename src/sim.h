// Host-facing interface of the CUDA SPH impact simulator. No CUDA headers here.
#pragma once
#include <string>
#include <vector>
#include "scenario.h"

struct SimStats {
    double simTime = 0.0;
    double dt = 0.0;
    double kinetic = 0.0;
    double internal = 0.0;
    double potentialSelf = 0.0;
    double potentialCentral = 0.0;
    double total = 0.0;
    double totalInitial = 0.0;
    double momentum[3] = {0, 0, 0};
    double ejectedMass = 0.0;
    double escapedMass = 0.0;
    double totalMass = 0.0;
    double impactorMass = 0.0;
    double impactEnergy = 0.0;
    float maxTemp = 0.0f;
    float maxPressure = 0.0f;
    float maxVel = 0.0f;
    float maxRho = 0.0f;
    long long stepCount = 0;
    int count = 0;
    double slab[6] = {0,0,0,0,0,0}; // regional diagnostics: KE+IE per depth sixth (0 = top)
};

struct RenderParams {
    int colorMode = 0; // 0 temperature, 1 pressure, 2 density, 3 velocity, 4 material, 5 damage
    float radiusScale = 1.0f;
    float vRef = 30000.0f;
};

class Sim {
public:
    Sim();
    ~Sim();

    bool init(const SimInitData& init, int gravityAccuracy, std::string& err);
    void shutdown();

    void step(int nSteps);                   // advance n adaptive steps (async)
    void synchronize();                      // wait for GPU work to finish
    void updateStats();                      // launches stats kernel and copies result (sync)
    void packRender(const RenderParams& rp); // builds host render buffers (sync)

    const SimStats& stats() const { return m_stats; }
    double simTime() const { return m_stats.simTime; }
    int count() const { return m_count; }
    bool valid() const { return m_impl != nullptr; }
    float* renderPosRad() { return m_hpr; }
    float* renderColor() { return m_hcol; }

private:
    struct Impl;
    Impl* m_impl = nullptr;
    SimStats m_stats;
    int m_count = 0;
    float* m_hpr = nullptr;
    float* m_hcol = nullptr;
    double m_totalInitial = 0.0;
};
