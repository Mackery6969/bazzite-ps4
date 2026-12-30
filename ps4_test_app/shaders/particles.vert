#version 450
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(buffer_reference, std430) readonly buffer Particles { vec4 p[]; };
layout(location = 0) out vec3 tint;

void main() {
    vec4 v = Particles(pc.particles).p[gl_VertexIndex];
    gl_Position = vec4(v.xy, 0.0, 1.0);
    gl_PointSize = 1.0;
    float s = clamp(length(v.zw) * 0.8, 0.0, 1.0);
    tint = mix(vec3(0.10, 0.22, 0.55), vec3(0.95, 0.40, 0.18), s) * 0.35;
}
