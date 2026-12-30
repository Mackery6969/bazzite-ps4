#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(location = 0) out vec4 color;
void main() { color = pc.mode == 0 ? vec4(1, 0, 0, 1) : vec4(0, 1, 0, 1); }
