#version 450
layout(set = 0, binding = 1) uniform sampler2D tex;
layout(location = 0) in vec2 uv;
layout(location = 1) in vec3 normal;
layout(location = 2) flat in float hue;
layout(location = 0) out vec4 color;
void main() {
    vec3 tint = 0.6 + 0.4 * cos(6.28318 * (hue + vec3(0.0, 0.33, 0.67)));
    float light = 0.3 + 0.7 * max(dot(normalize(normal), normalize(vec3(0.4, 0.9, 0.5))), 0.0);
    color = vec4(texture(tex, uv).rgb * tint * light, 1.0);
}
