#version 450

layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec3 vColor;
layout(location = 2) in vec2 vMotion;
layout(location = 3) in vec3 vWorld;
layout(location = 4) in float vEmissive;

layout(set = 0, binding = 0) uniform SceneUBO {
    mat4 viewProj;
    mat4 prevViewProj;
    vec4 camPos;
    vec4 prevCamPos;
    vec4 camRight;
    vec4 camUp;
    vec4 camFwd;
} u;

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec2 outMotion;

void main() {
    vec3 n = normalize(vNormal);
    vec3 viewDir = normalize(u.camPos.xyz - vWorld);
    vec3 lightDir = normalize(vec3(0.35, 0.82, 0.45));

    float diffuse = max(dot(n, lightDir), 0.0);
    float rim = pow(1.0 - max(dot(n, viewDir), 0.0), 2.6);
    float spec = pow(max(dot(reflect(-lightDir, n), viewDir), 0.0), 26.0);

    vec3 base = vColor;
    vec3 col = base * (0.20 + 0.82 * diffuse);
    col += base * rim * (0.55 + 0.6 * vEmissive);
    col += vec3(0.38, 0.88, 1.0) * spec * 0.55;
    col += base * vEmissive * 0.75;

    // Subtle interior depth cueing so far orbiters sit behind the core.
    float fog = clamp((length(u.camPos.xyz - vWorld) - 12.0) / 22.0, 0.0, 0.55);
    col = mix(col, vec3(0.018, 0.024, 0.060), fog);

    outColor = vec4(col, 1.0);
    outMotion = clamp(vMotion, vec2(-0.30), vec2(0.30));
}
