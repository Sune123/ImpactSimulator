#pragma once
#include <string>

struct Camera {
    float targetX, targetY, targetZ;
    float yawDeg, pitchDeg, dist, fovDeg;
};

struct RenderSettings {
    int cutEnabled;
    float cutNormalX, cutNormalY, cutNormalZ, cutD;
};

struct CamBasis {
    float eye[3], right[3], up[3], fwd[3];
    float view[16], proj[16];
    float tanHalfFov;
};

void computeCamera(const Camera& cam, int w, int h, CamBasis& cb);

bool rendererInit(std::string& err);
void rendererShutdown();
void rendererDraw(const float* posRad, const float* color, int count, int vpW, int vpH, const Camera& cam, const RenderSettings& rs);
// Reads back the current back buffer after rendering into an RGB byte buffer (w*h*3), origin bottom-left.
bool rendererReadPixels(int w, int h, unsigned char* outRGB);
