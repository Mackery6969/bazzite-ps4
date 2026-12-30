#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
// mode 0: near quad on the left half; mode 1: far quad over everything
void main() {
    vec2 p = vec2(gl_VertexIndex & 1, gl_VertexIndex >> 1);
    float right = pc.mode == 0 ? 0.0 : 1.0;
    gl_Position = vec4(mix(-1.0, right, p.x), p.y * 2.0 - 1.0, pc.mode == 0 ? 0.25 : 0.5, 1.0);
}
