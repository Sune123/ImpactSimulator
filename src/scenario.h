// Scenario definitions and initial-condition builder (host code only).
#pragma once
#include <vector>
#include "materials.h"

enum ScenarioType {
    SCEN_CHICXULUB = 0,   // 10 km stony impactor, regional model of Earth's surface
    SCEN_ASTEROID_1KM = 1,// 1 km stony impactor, regional
    SCEN_IRON_100M = 2,   // 100 m iron impactor, regional
    SCEN_MOON_EARTH = 3,  // Moon hits Earth, global self-gravitating model
    SCEN_COUNT = 4
};

struct SimParams {
    int scenario;
    int particleCount;      // requested total particle count
    float impactorRadius;   // [m] (regional impactor or Moon radius)
    float earthRadius;      // [m] target planet radius (Moon-Earth global)
    float targetWidthR;     // target block width in impactor radii (regional)
    int impactorMat;        // MatId
    int targetMat;          // MatId (regional scenarios only)
    float impactSpeed;      // [m/s]
    float impactAngleDeg;   // from the surface normal, 0 = head-on, 90 = grazing
    int gravityAccuracy;    // 0 = fast, 1 = balanced, 2 = high
};

struct PresetDef {
    const char* name;
    const char* description;
    int scenario;
    float radius;       // impactor radius [m]
    int impMat;
    int tgtMat;
    float speed;        // [m/s]
    float angle;        // [deg]
    int defaultCount;
};

struct SimInitData {
    // Particle arrays (structure of arrays)
    std::vector<float> px, py, pz;
    std::vector<float> vx, vy, vz;
    std::vector<float> mass, h, visR, u0;
    std::vector<float> temp0; // initial temperature [K] used for display; empty or missing = 300 K
    std::vector<int> mat;
    std::vector<unsigned char> fixed; // rigid boundary particles (regional basement)

    // Environment
    bool globalMode;        // true: planet at origin, self-gravity only
    double centralMass;     // [kg] point mass below the block (regional), 0 for global
    double centralZ;        // z of the point mass center [m]
    double planetRadius;    // [m]
    double planetMass;      // [kg]
    float blockW, blockD;   // regional target block size [m] (0 for global)
    float surfaceZ;         // z of the surface for "ejected" statistics (regional 0)
    float domainCenter[3];
    float domainRadius;
    float camDistance;
    float camTarget[3];
    float camAzimuthDeg, camElevationDeg;
    float vRef;             // velocity color scale [m/s]
    double impactorMass;
    double impactorSpeed;
    double targetMass;
};

const MatParams* getMaterials();
const PresetDef* getPresets();
void loadPresetIntoParams(int presetIdx, SimParams& p);
// Builds initial particle state. Returns false if parameters are invalid.
bool buildScenario(const SimParams& p, SimInitData& out, char* err, int errLen);
