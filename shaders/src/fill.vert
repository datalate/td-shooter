#version 450
// Flat-filled world-space triangles (the fog-of-war visibility mask).

layout(location = 0) in vec2 inPos;

layout(set = 1, binding = 0) uniform Frame {
    mat4 viewProj;
};

void main() {
    gl_Position = viewProj * vec4(inPos, 0.0, 1.0);
}
