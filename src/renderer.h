#pragma once
#include <string>

struct Camera {
    float targetX, targetY, targetZ;
    float yawDeg, pitchDeg, dist, fovDeg;
};

struct RenderSettings {
    int cutEnabled;
    float cutNormalX, cutNormalY, cutNormalZ, cutD;
    // Cut plane outline and grid (world space)
    int cutPlaneOn;
    float planeC[3], planeU[3], planeV[3], planeHalfU, planeHalfV;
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
// Draws into a sub-rectangle of the window (OpenGL pixels, origin bottom-left), with the same camera for every cell.
void rendererDrawSub(const float* posRad, const float* color, int count, int x, int y, int w, int h, const Camera& cam, const RenderSettings& rs);
// Reads back the current back buffer after rendering into an RGB byte buffer (w*h*3), origin bottom-left.
bool rendererReadPixels(int w, int h, unsigned char* outRGB);
// Renders one frame into an off-screen target at w x h and returns top-origin RGB (w*h*3).
bool rendererRenderOffscreen(int w, int h, const float* posRad, const float* color, int count, const Camera& cam, const RenderSettings& rs, unsigned char* outRGB);
