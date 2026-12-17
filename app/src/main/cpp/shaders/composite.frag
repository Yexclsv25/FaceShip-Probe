#version 450

layout(set = 0, binding = 0) uniform sampler2D uPrevColor;
layout(set = 0, binding = 1) uniform sampler2D uPrevMotion;
layout(set = 0, binding = 2) uniform sampler2D uCurrColor;
layout(set = 0, binding = 3) uniform sampler2D uCurrMotion;

layout(push_constant) uniform Push {
    vec4 params;  // x = interpolation alpha (1.0 = real frame)
} pc;

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;

vec2 fetchMotion(sampler2D tex, vec2 uv) {
    ivec2 size = textureSize(tex, 0);
    ivec2 p = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
    return clamp(texelFetch(tex, p, 0).rg, vec2(-0.25), vec2(0.25));
}

void main() {
    vec2 uv = clamp(vUv, vec2(0.0), vec2(1.0));
    vec3 curr = texture(uCurrColor, uv).rgb;
    float alpha = clamp(pc.params.x, 0.0, 1.0);
    if (alpha >= 0.9995) {
        outColor = vec4(curr, 1.0);
        return;
    }

    vec2 mvCurr = fetchMotion(uCurrMotion, uv);
    vec2 prevProbe = clamp(uv - alpha * mvCurr, vec2(0.0), vec2(1.0));
    vec2 mvPrev = fetchMotion(uPrevMotion, prevProbe);

    // When the two per-pixel vectors disagree, this pixel sits on a motion
    // boundary; use the nearer real frame's vector to limit edge ghosting.
    vec2 mv = mix(mvPrev, mvCurr, alpha);
    if (distance(mvPrev, mvCurr) > 0.035) {
        mv = alpha > 0.5 ? mvCurr : mvPrev;
    }

    vec2 uvPrev = clamp(uv - alpha * mv, vec2(0.0), vec2(1.0));
    vec2 uvCurr = clamp(uv + (1.0 - alpha) * mv, vec2(0.0), vec2(1.0));
    vec3 prev = texture(uPrevColor, uvPrev).rgb;
    vec3 next = texture(uCurrColor, uvCurr).rgb;
    vec3 col = mix(prev, next, alpha);

    outColor = vec4(col, 1.0);
}
