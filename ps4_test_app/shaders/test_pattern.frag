#version 450
layout(location = 0) out vec4 color;
void main() {
    ivec2 c = ivec2(gl_FragCoord.xy);
    color = vec4(c.x & 255, c.y & 255, (c.x >> 8) * 16 + (c.y >> 8), 255) / 255.0;
}
