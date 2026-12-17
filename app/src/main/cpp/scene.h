#pragma once

#include <cstdint>
#include <vector>

namespace fs {

struct Vertex {
    float pos[3];
    float prevPos[3];
    float normal[3];
    float color[4];  // rgb + emissive strength
};
static_assert(sizeof(Vertex) == 52, "Vertex layout must match scene.vert");

struct SceneUbo {
    float viewProj[16];
    float prevViewProj[16];
    float camPos[4];
    float prevCamPos[4];
    float camRight[4];  // w = tan(fovY / 2)
    float camUp[4];     // w = aspect
    float camFwd[4];
};
static_assert(sizeof(SceneUbo) == 208, "UBO layout must match std140");

// Builds the animated scene and its motion vectors between prevTime and time.
void buildSceneFrame(float time, float prevTime, float aspect, float fovYRadians,
                     SceneUbo& ubo, std::vector<Vertex>& vertices);

}  // namespace fs
