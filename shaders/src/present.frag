#version 450
// Upscales the low-res scene with nearest sampling. uvRect shifts the source
// window by the camera's sub-pixel offset for smooth scrolling.

layout(location = 0) in vec2 inUv;

layout(set = 2, binding = 0) uniform sampler2D scene;
layout(set = 3, binding = 0) uniform Present {
    vec4 uvRect; // offset (xy), extent (zw)
};

layout(location = 0) out vec4 outColor;

void main() {
    outColor = texture(scene, uvRect.xy + inUv * uvRect.zw);
}
