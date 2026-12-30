layout(push_constant) uniform Push {
    vec2 size;      // render size in pixels
    float time;     // seconds since the scene started
    float dt;       // seconds since the last frame
    uvec2 particles; // buffer device address
    int mode;
    int pad;
} pc;
