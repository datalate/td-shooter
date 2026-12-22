#version 450
// Instanced sprite: one instance per sprite, 4 vertices as a triangle strip.
// Resource layout follows SDL_GPU conventions: vertex uniforms in set 1.

layout(location = 0) in vec4 inPosSize;   // pivot world pos (xy), size in px (zw)
layout(location = 1) in vec4 inUv;        // u0 v0 u1 v1
layout(location = 2) in vec4 inRotOrigin; // rotation (x), pivot in [0,1] (yz), flash (w)
layout(location = 3) in vec4 inColor;     // RGBA8 normalized

layout(set = 1, binding = 0) uniform Frame {
    mat4 viewProj;
};

layout(location = 0) out vec2 outUv;
layout(location = 1) out vec4 outColor;
layout(location = 2) out float outFlash;

void main() {
    const vec2 corners[4] = vec2[](vec2(0.0, 0.0), vec2(1.0, 0.0), vec2(0.0, 1.0), vec2(1.0, 1.0));
    vec2 c = corners[gl_VertexIndex];

    vec2 local = (c - inRotOrigin.yz) * inPosSize.zw;
    float s = sin(inRotOrigin.x);
    float k = cos(inRotOrigin.x);
    vec2 world = inPosSize.xy + vec2(local.x * k - local.y * s, local.x * s + local.y * k);

    gl_Position = viewProj * vec4(world, 0.0, 1.0);
    outUv = mix(inUv.xy, inUv.zw, c);
    outColor = inColor;
    outFlash = inRotOrigin.w;
}
