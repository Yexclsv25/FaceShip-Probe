#include "scene.h"
#include "fs_math.h"

#include <cmath>
#include <cstring>

namespace fs {
namespace {

const Vec3 kCyan{0.37f, 0.89f, 1.00f};
const Vec3 kViolet{0.55f, 0.48f, 1.00f};
const Vec3 kOrange{1.00f, 0.70f, 0.33f};
const Vec3 kPink{1.00f, 0.38f, 0.64f};
const Vec3 kMint{0.42f, 0.95f, 0.72f};

enum MeshKind { kCube = 0, kIcosa = 1 };

struct DrawObject {
    Mat4 model;
    Vec3 color;
    float emissive;
    MeshKind mesh;
};

struct Camera {
    Vec3 pos;
    Vec3 right;
    Vec3 up;
    Vec3 fwd;
    float tanHalfFov;
    Mat4 viewProj;
};

struct Face {
    Vec3 normal;
    Vec3 corners[4];
};

const Face kCubeFaces[6] = {
    {{0, 0, 1}, {{-0.5f, -0.5f, 0.5f}, {0.5f, -0.5f, 0.5f}, {0.5f, 0.5f, 0.5f}, {-0.5f, 0.5f, 0.5f}}},
    {{0, 0, -1}, {{0.5f, -0.5f, -0.5f}, {-0.5f, -0.5f, -0.5f}, {-0.5f, 0.5f, -0.5f}, {0.5f, 0.5f, -0.5f}}},
    {{1, 0, 0}, {{0.5f, -0.5f, 0.5f}, {0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}}},
    {{-1, 0, 0}, {{-0.5f, -0.5f, -0.5f}, {-0.5f, -0.5f, 0.5f}, {-0.5f, 0.5f, 0.5f}, {-0.5f, 0.5f, -0.5f}}},
    {{0, 1, 0}, {{-0.5f, 0.5f, 0.5f}, {0.5f, 0.5f, 0.5f}, {0.5f, 0.5f, -0.5f}, {-0.5f, 0.5f, -0.5f}}},
    {{0, -1, 0}, {{-0.5f, -0.5f, -0.5f}, {0.5f, -0.5f, -0.5f}, {0.5f, -0.5f, 0.5f}, {-0.5f, -0.5f, 0.5f}}},
};

struct IcoMesh {
    Vec3 verts[12];
    int faces[20][3];
};

const IcoMesh& icosahedron() {
    static const IcoMesh mesh = [] {
        IcoMesh m{};
        const float p = (1.0f + std::sqrt(5.0f)) * 0.5f;
        const Vec3 raw[12] = {
            {-1, p, 0}, {1, p, 0}, {-1, -p, 0}, {1, -p, 0},
            {0, -1, p}, {0, 1, p}, {0, -1, -p}, {0, 1, -p},
            {p, 0, -1}, {p, 0, 1}, {-p, 0, -1}, {-p, 0, 1},
        };
        for (int i = 0; i < 12; ++i) {
            m.verts[i] = normalize(raw[i]);
        }
        const int f[20][3] = {
            {0, 11, 5}, {0, 5, 1}, {0, 1, 7}, {0, 7, 10}, {0, 10, 11},
            {1, 5, 9}, {5, 11, 4}, {11, 10, 2}, {10, 7, 6}, {7, 1, 8},
            {3, 9, 4}, {3, 4, 2}, {3, 2, 6}, {3, 6, 8}, {3, 8, 9},
            {4, 9, 5}, {2, 4, 11}, {6, 2, 10}, {8, 6, 7}, {9, 8, 1},
        };
        for (int i = 0; i < 20; ++i) {
            for (int j = 0; j < 3; ++j) {
                m.faces[i][j] = f[i][j];
            }
        }
        return m;
    }();
    return mesh;
}

Mat4 compose(const Vec3& pos, const Mat4& rotation, float scale) {
    return multiply(translation(pos), multiply(rotation, scaling(scale)));
}

Vec3 gradient(float u) {
    u = std::fmin(std::fmax(u, 0.0f), 1.0f);
    if (u < 0.5f) {
        return mix(kCyan, kViolet, u * 2.0f);
    }
    return mix(kViolet, kOrange, (u - 0.5f) * 2.0f);
}

Camera makeCamera(float t, float aspect, float fovY) {
    const float orbit = 0.35f + t * 0.32f;
    const float radius = 13.0f;
    const Vec3 pos{
        std::sin(orbit) * radius,
        2.8f + 1.05f * std::sin(t * 0.43f),
        std::cos(orbit) * radius,
    };
    const Vec3 target{0.0f, 0.15f + 0.35f * std::sin(t * 0.55f), 0.0f};
    const Vec3 upHint{0.0f, 1.0f, 0.0f};
    const Vec3 fwd = normalize(target - pos);
    const Vec3 right = normalize(cross(fwd, upHint));
    const Vec3 up = cross(right, fwd);
    const Mat4 view = lookAt(pos, target, upHint);
    const Mat4 proj = perspective(fovY, aspect, 0.1f, 140.0f);
    return Camera{pos, right, up, fwd, std::tan(fovY * 0.5f), multiply(proj, view)};
}

void addRing(std::vector<DrawObject>& objects, float t, float timeOffset, int count,
             float radius, float tiltX, float tiltZ, float spinSpeed, float phase,
             float cubeSize, float sizeVariance, float waveAmp, float waveFreq,
             float rotSpeed, float gradientStart, float gradientSpan,
             const Vec3* endColor, float emissive) {
    const float a0 = 2.0f * kPi / static_cast<float>(count);
    const Mat4 baseTilt = multiply(rotationZ(tiltZ), rotationX(tiltX));
    const Mat4 spin = multiply(baseTilt, rotationY(t * spinSpeed + phase));
    for (int i = 0; i < count; ++i) {
        const float a = static_cast<float>(i) * a0;
        const float wave = waveAmp * std::sin(t * waveFreq + static_cast<float>(i) * 1.7f + timeOffset);
        const Vec3 local{std::cos(a) * radius, wave, std::sin(a) * radius};
        const Vec3 pos = transformPoint(spin, local);
        const float fi = static_cast<float>(i);
        const Mat4 localRot = multiply(
            multiply(rotationY(t * rotSpeed * 1.25f + fi * 1.31f + timeOffset),
                     rotationX(t * rotSpeed * 0.85f + fi * 0.77f)),
            rotationZ(t * rotSpeed * 0.55f + fi * 0.41f));
        const Mat4 rotation = multiply(spin, localRot);
        const float size = cubeSize + sizeVariance * std::sin(fi * 2.13f + timeOffset);
        const float u = gradientStart + gradientSpan * (fi / static_cast<float>(count));
        const Vec3 color = endColor != nullptr ? mix(gradient(gradientStart), *endColor, fi / static_cast<float>(count))
                                               : gradient(u);
        objects.push_back(DrawObject{compose(pos, rotation, size), color, emissive, kCube});
    }
}

std::vector<DrawObject> buildObjects(float t) {
    std::vector<DrawObject> objects;
    objects.reserve(40);

    // Central crystal core.
    {
        const float pulse = 1.55f + 0.10f * std::sin(t * 2.0f);
        const Vec3 pos{0.0f, 0.20f + 0.15f * std::sin(t * 1.3f), 0.0f};
        const Mat4 rotation = multiply(rotationY(t * 0.75f), rotationX(t * 0.42f + 0.4f));
        objects.push_back(DrawObject{compose(pos, rotation, pulse), Vec3{0.62f, 0.93f, 1.0f}, 0.85f, kIcosa});
    }

    addRing(objects, t, 0.0f, 12, 4.3f, 0.42f, 0.18f, 0.85f, 0.0f,
            0.50f, 0.11f, 0.40f, 1.15f, 1.10f, 0.0f, 0.50f, nullptr, 0.35f);
    addRing(objects, t, 1.9f, 10, 6.4f, -0.95f, 0.25f, -0.62f, 0.7f,
            0.42f, 0.09f, 0.55f, 0.95f, -0.85f, 0.5f, 0.5f, nullptr, 0.25f);
    addRing(objects, t, 3.7f, 8, 8.4f, 0.30f, 0.85f, 0.38f, 1.6f,
            0.44f, 0.08f, 0.70f, 0.80f, 0.70f, 0.0f, 1.0f, &kPink, 0.22f);

    // Independent satellite cubes drifting between the rings.
    for (int i = 0; i < 5; ++i) {
        const float fi = static_cast<float>(i);
        const float orbit = t * (0.24f + 0.05f * fi) + fi * 1.31f;
        const float radius = 7.2f + 0.6f * std::sin(fi * 2.0f);
        const Vec3 pos{
            std::cos(orbit) * radius,
            -1.2f + 1.4f * std::sin(t * 0.52f + fi * 2.1f),
            std::sin(orbit) * radius,
        };
        const Mat4 rotation = multiply(
            multiply(rotationX(t * 0.9f + fi), rotationY(t * 0.7f + fi * 0.9f)),
            rotationZ(t * 0.5f + fi * 1.7f));
        const Vec3 color = mix(kMint, kCyan, 0.5f + 0.5f * std::sin(fi * 1.9f));
        objects.push_back(DrawObject{compose(pos, rotation, 0.36f), color, 0.45f, kCube});
    }
    return objects;
}

inline Vertex makeVertex(const Vec3& pos, const Vec3& prevPos, const Vec3& normal,
                         const Vec3& color, float emissive) {
    Vertex v{};
    v.pos[0] = pos.x; v.pos[1] = pos.y; v.pos[2] = pos.z;
    v.prevPos[0] = prevPos.x; v.prevPos[1] = prevPos.y; v.prevPos[2] = prevPos.z;
    v.normal[0] = normal.x; v.normal[1] = normal.y; v.normal[2] = normal.z;
    v.color[0] = color.x; v.color[1] = color.y; v.color[2] = color.z; v.color[3] = emissive;
    return v;
}

void emitCube(std::vector<Vertex>& out, const Mat4& cur, const Mat4& prev,
              const Vec3& color, float emissive) {
    for (const Face& face : kCubeFaces) {
        const Vec3 normal = normalize(transformDirection(cur, face.normal));
        const Vec3 p[4] = {
            transformPoint(cur, face.corners[0]),
            transformPoint(cur, face.corners[1]),
            transformPoint(cur, face.corners[2]),
            transformPoint(cur, face.corners[3]),
        };
        const Vec3 pp[4] = {
            transformPoint(prev, face.corners[0]),
            transformPoint(prev, face.corners[1]),
            transformPoint(prev, face.corners[2]),
            transformPoint(prev, face.corners[3]),
        };
        const int order[6] = {0, 1, 2, 0, 2, 3};
        for (int idx : order) {
            out.push_back(makeVertex(p[idx], pp[idx], normal, color, emissive));
        }
    }
}

void emitIcosahedron(std::vector<Vertex>& out, const Mat4& cur, const Mat4& prev,
                     const Vec3& color, float emissive) {
    const IcoMesh& mesh = icosahedron();
    Vec3 p[12];
    Vec3 pp[12];
    for (int i = 0; i < 12; ++i) {
        p[i] = transformPoint(cur, mesh.verts[i]);
        pp[i] = transformPoint(prev, mesh.verts[i]);
    }
    for (const auto& face : mesh.faces) {
        const Vec3 a = p[face[0]];
        const Vec3 b = p[face[1]];
        const Vec3 c = p[face[2]];
        const Vec3 normal = normalize(cross(b - a, c - a));
        out.push_back(makeVertex(a, pp[face[0]], normal, color, emissive));
        out.push_back(makeVertex(b, pp[face[1]], normal, color, emissive));
        out.push_back(makeVertex(c, pp[face[2]], normal, color, emissive));
    }
}

void setVec4(float* dst, const Vec3& value, float w) {
    dst[0] = value.x;
    dst[1] = value.y;
    dst[2] = value.z;
    dst[3] = w;
}

}  // namespace

void buildSceneFrame(float time, float prevTime, float aspect, float fovYRadians,
                     SceneUbo& ubo, std::vector<Vertex>& vertices) {
    const Camera cam = makeCamera(time, aspect, fovYRadians);
    const Camera prevCam = makeCamera(prevTime, aspect, fovYRadians);

    std::memcpy(ubo.viewProj, cam.viewProj.m, sizeof(ubo.viewProj));
    std::memcpy(ubo.prevViewProj, prevCam.viewProj.m, sizeof(ubo.prevViewProj));
    setVec4(ubo.camPos, cam.pos, time);
    setVec4(ubo.prevCamPos, prevCam.pos, prevTime);
    setVec4(ubo.camRight, cam.right, cam.tanHalfFov);
    setVec4(ubo.camUp, cam.up, aspect);
    setVec4(ubo.camFwd, cam.fwd, 0.0f);

    const std::vector<DrawObject> cur = buildObjects(time);
    const std::vector<DrawObject> prev = buildObjects(prevTime);
    vertices.clear();
    vertices.reserve(cur.size() * 36 + 60);
    for (size_t i = 0; i < cur.size(); ++i) {
        if (cur[i].mesh == kCube) {
            emitCube(vertices, cur[i].model, prev[i].model, cur[i].color, cur[i].emissive);
        } else {
            emitIcosahedron(vertices, cur[i].model, prev[i].model, cur[i].color, cur[i].emissive);
        }
    }
}

}  // namespace fs
