#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(location = 0) out vec2 uv;
layout(location = 1) out vec3 normal;
layout(location = 2) flat out float hue;
const int GRID = 15;

mat3 rotation(float a, float b) {
    return mat3(cos(a), 0, -sin(a), 0, 1, 0, sin(a), 0, cos(a)) *
           mat3(1, 0, 0, 0, cos(b), sin(b), 0, -sin(b), cos(b));
}

void main() {
    const vec2 quad[6] = vec2[](vec2(0, 0), vec2(1, 0), vec2(1, 1), vec2(0, 0), vec2(1, 1), vec2(0, 1));
    int face = gl_VertexIndex / 6;
    vec2 q = quad[gl_VertexIndex % 6];
    float side = (face & 1) == 0 ? 1.0 : -1.0;
    int axis = face >> 1;
    vec3 n = vec3(0), u = vec3(0);
    n[axis] = side;
    u[(axis + 1) % 3] = 1.0;
    vec3 v = cross(n, u);
    vec3 p = n + u * (q.x * 2.0 - 1.0) + v * (q.y * 2.0 - 1.0);
    vec2 cell = vec2(gl_InstanceIndex % GRID, gl_InstanceIndex / GRID) - 0.5 * float(GRID - 1);
    float phase = pc.time + float(gl_InstanceIndex) * 0.37;
    mat3 r = rotation(phase * 0.8, phase * 0.5);
    vec3 w = r * p * 0.42 + vec3(cell.x * 1.5, sin(pc.time * 1.3 + cell.x * 0.6 + cell.y * 0.5) * 0.7, cell.y * 1.5);
    w = rotation(pc.time * 0.15, 0.0) * w;
    // Camera above and behind the grid, looking down
    w = mat3(1, 0, 0, 0, 0.80, 0.60, 0, -0.60, 0.80) * w - vec3(0, 0, 13.0);
    float f = 1.9, near = 0.1, far = 60.0;
    gl_Position = vec4(w.x * f * pc.size.y / pc.size.x, -w.y * f,
                       far / (near - far) * w.z + near * far / (near - far), -w.z);
    uv = q;
    normal = r * n;
    hue = float(gl_InstanceIndex) * 0.61803;
}
