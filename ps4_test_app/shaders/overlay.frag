#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
// Text panel: a grid of character codes looked up in a glyph atlas, one row of
// glyphs. mode is the scale in 1/64ths.
layout(set = 0, binding = 0, std430) readonly buffer Text {
    int cols, rows, glyph_w, glyph_h;
    uint chars[];
} text;
layout(set = 0, binding = 2) uniform sampler2D atlas;
layout(location = 0) out vec4 color;

void main() {
    float scale = float(pc.mode) / 64.0;
    vec2 cell = vec2(text.glyph_w, text.glyph_h);
    vec2 p = gl_FragCoord.xy / scale - vec2(40.0);
    vec2 area = cell * vec2(text.cols, text.rows);
    vec2 edge = max(-p, p - area);
    if (max(edge.x, edge.y) > 20.0) discard;
    float a = 0.0;
    if (max(edge.x, edge.y) < 0.0) {
        ivec2 c = ivec2(p / cell);
        uint ch = text.chars[c.y * text.cols + c.x];
        vec2 in_cell = p - vec2(c) * cell;
        a = textureLod(atlas, (vec2(float(ch) * cell.x, 0.0) + in_cell) / vec2(textureSize(atlas, 0)), 0.0).r;
    }
    color = vec4(mix(vec3(0.03, 0.04, 0.08), vec3(1.0), a), mix(0.72, 1.0, a));
}
