#version 450

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inPrevPos;
layout(location = 2) in vec3 inNormal;
layout(location = 3) in vec4 inColor;

layout(set = 0, binding = 0) uniform SceneUBO {
    mat4 viewProj;
    mat4 prevViewProj;
    vec4 camPos;
    vec4 prevCamPos;
    vec4 camRight;
    vec4 camUp;
    vec4 camFwd;
} u;

layout(location = 0) out vec3 vNormal;
layout(location = 1) out vec3 vColor;
layout(location = 2) out vec2 vMotion;
layout(location = 3) out vec3 vWorld;
layout(location = 4) out float vEmissive;

void main() {
    vec4 clip = u.viewProj * vec4(inPos, 1.0);
    vec4 prevClip = u.prevViewProj * vec4(inPrevPos, 1.0);
    gl_Position = clip;

    float cw = clip.w >= 0.0 ? max(clip.w, 1e-4) : min(clip.w, -1e-4);
    float pw = prevClip.w >= 0.0 ? max(prevClip.w, 1e-4) : min(prevClip.w, -1e-4);
    vec2 currUv = (clip.xy / cw) * 0.5 + 0.5;
    vec2 prevUv = (prevClip.xy / pw) * 0.5 + 0.5;
    vMotion = currUv - prevUv;

    vNormal = inNormal;
    vColor = inColor.rgb;
    vEmissive = inColor.a;
    vWorld = inPos;
}
