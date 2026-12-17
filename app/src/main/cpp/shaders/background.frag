#version 450

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;
layout(location = 1) out vec2 outMotion;

layout(set = 0, binding = 0) uniform SceneUBO {
    mat4 viewProj;
    mat4 prevViewProj;
    vec4 camPos;
    vec4 prevCamPos;
    vec4 camRight;
    vec4 camUp;
    vec4 camFwd;
} u;

float hash31(vec3 p) {
    p = fract(p * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return fract((p.x + p.y) * p.z);
}

vec3 hash33(vec3 p) {
    p = fract(p * vec3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return fract((p.xxy + p.yxx) * p.zyx);
}

float valueNoise(vec3 p) {
    vec3 i = floor(p);
    vec3 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);

    float n000 = hash31(i + vec3(0.0, 0.0, 0.0));
    float n100 = hash31(i + vec3(1.0, 0.0, 0.0));
    float n010 = hash31(i + vec3(0.0, 1.0, 0.0));
    float n110 = hash31(i + vec3(1.0, 1.0, 0.0));
    float n001 = hash31(i + vec3(0.0, 0.0, 1.0));
    float n101 = hash31(i + vec3(1.0, 0.0, 1.0));
    float n011 = hash31(i + vec3(0.0, 1.0, 1.0));
    float n111 = hash31(i + vec3(1.0, 1.0, 1.0));

    float nx00 = mix(n000, n100, f.x);
    float nx10 = mix(n010, n110, f.x);
    float nx01 = mix(n001, n101, f.x);
    float nx11 = mix(n011, n111, f.x);
    float nxy0 = mix(nx00, nx10, f.y);
    float nxy1 = mix(nx01, nx11, f.y);
    return mix(nxy0, nxy1, f.z);
}

float fbm(vec3 p) {
    float sum = 0.0;
    float amp = 0.55;
    for (int i = 0; i < 4; ++i) {
        sum += amp * valueNoise(p);
        p = p * 2.07 + vec3(13.1, 7.7, 5.3);
        amp *= 0.5;
    }
    return sum;
}

vec3 starLayer(vec3 dir, float scale, float threshold, float size, float seed) {
    vec3 q = dir * scale + seed;
    vec3 cell = floor(q);
    vec3 f = fract(q) - 0.5;
    vec3 rnd = hash33(cell + seed);
    float pick = rnd.x;
    vec3 offset = (rnd - 0.5) * 0.45;
    float d = length(f - offset);
    float star = smoothstep(size, 0.0, d) * step(threshold, pick);
    float twinkle = 0.65 + 0.35 * sin(u.camPos.w * 2.2 + rnd.y * 47.0 + rnd.z * 11.0);
    vec3 tint = mix(vec3(0.70, 0.86, 1.0), vec3(1.0, 0.78, 0.55), step(0.86, rnd.y));
    tint = mix(tint, vec3(0.72, 0.62, 1.0), step(0.93, rnd.z));
    return tint * star * twinkle;
}

void main() {
    vec2 ndc = vUv * 2.0 - 1.0;
    float tanHalfFov = u.camRight.w;
    float aspect = u.camUp.w;
    vec3 dir = normalize(
        u.camFwd.xyz
        + u.camRight.xyz * (ndc.x * aspect * tanHalfFov)
        - u.camUp.xyz * (ndc.y * tanHalfFov)
    );

    float t = u.camPos.w;
    float n1 = fbm(dir * 2.2 + vec3(0.3, 0.1, t * 0.015));
    float n2 = fbm(dir * 4.6 + vec3(4.1, -2.0, 1.7));
    float n3 = fbm(dir * 1.3 + vec3(-3.0, 2.2, 0.0));

    vec3 col = vec3(0.010, 0.014, 0.038);
    col += vec3(0.24, 0.10, 0.58) * smoothstep(0.46, 0.86, n1) * 0.62;
    col += vec3(0.04, 0.38, 0.56) * smoothstep(0.50, 0.90, n2) * 0.48;
    col += vec3(0.52, 0.16, 0.34) * smoothstep(0.58, 0.92, n3) * 0.30;

    // Distant sun / portal glow.
    vec3 sunDir = normalize(vec3(0.42, 0.20, -1.0));
    float sunDot = max(dot(dir, sunDir), 0.0);
    col += vec3(0.40, 0.82, 1.0) * pow(sunDot, 120.0) * 1.1;
    col += vec3(0.32, 0.45, 0.95) * pow(sunDot, 16.0) * 0.22;
    col += vec3(0.65, 0.28, 0.80) * pow(sunDot, 5.0) * 0.08;

    // Multiple parallax layers of stars.
    col += starLayer(dir, 120.0, 0.991, 0.085, 0.0) * 1.25;
    col += starLayer(dir, 190.0, 0.986, 0.060, 17.0) * 0.80;
    col += starLayer(dir, 275.0, 0.978, 0.048, 41.0) * 0.55;

    // Screen-space vignette.
    float vig = 1.0 - 0.28 * dot(vUv - 0.5, vUv - 0.5);
    col *= vig;

    // Reproject the sky point from the previous camera view to get motion vectors.
    vec3 p = u.camPos.xyz + dir * 180.0;
    vec3 pPrev = u.prevCamPos.xyz + dir * 180.0;
    vec4 cc = u.viewProj * vec4(p, 1.0);
    vec4 pc = u.prevViewProj * vec4(pPrev, 1.0);
    float cw = cc.w >= 0.0 ? max(cc.w, 1e-4) : min(cc.w, -1e-4);
    float pw = pc.w >= 0.0 ? max(pc.w, 1e-4) : min(pc.w, -1e-4);
    vec2 cu = cc.xy / cw * 0.5 + 0.5;
    vec2 pu = pc.xy / pw * 0.5 + 0.5;
    outMotion = clamp(cu - pu, vec2(-0.30), vec2(0.30));
    outColor = vec4(col, 1.0);
}
