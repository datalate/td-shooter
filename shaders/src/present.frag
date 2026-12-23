#version 450
// Composites the low-res layers and upscales them with nearest sampling.
//   scene  - tiles and ground decals: always visible, darkened outside the mask
//   focus  - the local player (premultiplied), on its own pixel grid aligned to the
//            player's exact position so it glides instead of snapping (see Renderer)
//   actors - characters, bullets, effects (premultiplied): only shown inside the mask
//   mask   - fog-of-war visibility (r = 1 visible, 0 hidden)
// uvRect shifts the source window by the camera's sub-pixel offset for smooth scrolling.

layout(location = 0) in vec2 inUv;

layout(set = 2, binding = 0) uniform sampler2D scene;
layout(set = 2, binding = 1) uniform sampler2D actors;
layout(set = 2, binding = 2) uniform sampler2D focus; // binding order = MSL texture order
layout(set = 2, binding = 3) uniform sampler2D mask;
layout(set = 3, binding = 0) uniform Present {
    vec4 uvRect;   // offset (xy), extent (zw)
    vec4 fogTint;  // rgb: multiplier for hidden areas, a: saturation kept
    vec4 focusUv;  // xy: the focus layer's own sub-pixel offset (same extent)
};

layout(location = 0) out vec4 outColor;

void main() {
    vec2 uv = uvRect.xy + inUv * uvRect.zw;
    vec3 s = texture(scene, uv).rgb;
    vec4 a = texture(actors, uv);
    vec4 f = texture(focus, focusUv.xy + inUv * uvRect.zw);
    float m = texture(mask, uv).r;

    float luma = dot(s, vec3(0.299, 0.587, 0.114));
    vec3 fogged = mix(vec3(luma), s, fogTint.a) * fogTint.rgb;
    vec3 base = mix(fogged, s, m);
    base = base * (1.0 - f.a * m) + f.rgb * m; // focus under the other actors
    outColor = vec4(base * (1.0 - a.a * m) + a.rgb * m, 1.0);
}
