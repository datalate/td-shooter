#version 450

layout(location = 0) in vec2 inUv;
layout(location = 1) in vec4 inColor;
layout(location = 2) in float inFlash; // 0 = normal, 1 = solid tint colour (hit flash)

layout(set = 2, binding = 0) uniform sampler2D tex;

layout(location = 0) out vec4 outColor;

void main() {
    vec4 t = texture(tex, inUv);
    outColor = vec4(mix(t.rgb * inColor.rgb, inColor.rgb, inFlash), t.a * inColor.a);
}
