#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
// Ray-marched shapes with soft shadows: nearly all fragment shader maths
layout(location = 0) out vec4 color;

float smin(float a, float b, float k) {
    float h = clamp(0.5 + 0.5 * (b - a) / k, 0.0, 1.0);
    return mix(b, a, h) - k * h * (1.0 - h);
}

float scene(vec3 p) {
    float ground = p.y + 1.0;
    vec3 q = p;
    float a = pc.time * 0.6;
    q.xz = mat2(cos(a), -sin(a), sin(a), cos(a)) * q.xz;
    vec2 ring = vec2(length(q.xy) - 1.0, q.z);
    float d = length(ring) - 0.28;
    for (int i = 0; i < 4; i++) {
        float t = a + float(i) * 1.5708;
        vec3 c = vec3(cos(t) * 1.7, sin(t * 1.7) * 0.5, sin(t) * 1.7);
        d = smin(d, length(p - c) - 0.38, 0.35);
    }
    return min(d, ground);
}

void main() {
    vec2 uv = (2.0 * gl_FragCoord.xy - pc.size) / pc.size.y;
    vec3 ro = vec3(0.0, 0.7, 5.0);
    vec3 rd = normalize(vec3(uv.x, -uv.y - 0.12, -1.9));
    vec3 sky = mix(vec3(0.10, 0.12, 0.22), vec3(0.32, 0.20, 0.42), 0.5 - 0.5 * uv.y);
    vec3 col = sky;
    float t = 0.0;
    bool hit = false;
    for (int i = 0; i < 80 && t < 20.0; i++) {
        float d = scene(ro + rd * t);
        if (d < 0.002) { hit = true; break; }
        t += d;
    }
    if (hit) {
        vec3 p = ro + rd * t;
        vec2 e = vec2(0.002, 0.0);
        vec3 n = normalize(vec3(scene(p + e.xyy) - scene(p - e.xyy),
                                scene(p + e.yxy) - scene(p - e.yxy),
                                scene(p + e.yyx) - scene(p - e.yyx)));
        vec3 l = normalize(vec3(0.6, 0.9, 0.5));
        float shadow = 1.0;
        for (float s = 0.05; s < 5.0;) {
            float d = scene(p + l * s);
            if (d < 0.002) { shadow = 0.0; break; }
            shadow = min(shadow, 10.0 * d / s);
            s += max(d, 0.02);
        }
        vec3 base = p.y < -0.995
            ? mix(vec3(0.16, 0.17, 0.24), vec3(0.30, 0.31, 0.40), mod(floor(p.x) + floor(p.z), 2.0))
            : 0.55 + 0.45 * cos(vec3(0.0, 2.1, 4.2) + p.x * 1.4 + pc.time * 0.5);
        float spec = pow(max(dot(reflect(rd, n), l), 0.0), 40.0);
        col = base * (0.18 + 0.82 * max(dot(n, l), 0.0) * shadow) + spec * shadow * 0.6;
        col = mix(col, sky, 1.0 - exp(-0.006 * t * t));
    }
    color = vec4(pow(col, vec3(0.85)), 1.0);
}
