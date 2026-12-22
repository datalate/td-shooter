#version 450
// Fullscreen triangle covering the current viewport (the letterboxed area).

layout(location = 0) out vec2 outUv;

void main() {
    vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
    outUv = vec2(p.x, 1.0 - p.y); // SDL_GPU: NDC y-up, texture origin top-left
}
