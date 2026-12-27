#version 450
#ifdef GRADED
#extension GL_GOOGLE_include_directive : require
#include "grade.glsl"
#endif
// The picture shown smaller than it was drawn (an internal resolution above the window's). The
// window's own bilinear copy reads four of the picture's pixels for each of the window's and skips
// the rest, so edges stayed jagged and shimmered as they moved. Here each window pixel takes the
// average of the picture's pixels under it (an area filter), in linear light, so thin bright
// lines keep their brightness. After Toy Commander QilinRecomp's.
layout(set = 0, binding = 0) uniform sampler2D frame;
layout(push_constant) uniform Push {
    vec2 uv_scale;  // the picture's part of the frame image (it is larger)
#ifdef GRADED
    layout(offset = 32) vec4 red, green, blue;
    float power;
#endif
} push;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 colour;

void main() {
    // The picture's pixels per window pixel, across and down.
    const vec2 whole = vec2(textureSize(frame, 0)), size = whole * push.uv_scale;
    const vec2 texels = max(abs(vec2(dFdx(uv.x), dFdy(uv.y))) * size, vec2(1.0));
    // n taps a side, each at the centre of an equal share of the pixel's footprint (at most 8: an
    // 8x picture in a window of the console's size); a bilinear tap covers its share.
    const ivec2 n = ivec2(clamp(ceil(texels), vec2(1.0), vec2(8.0)));
    const vec2 share = texels / vec2(n);
    const vec2 first = uv * size - 0.5 * share * vec2(n - 1);
    vec3 sum = vec3(0.0);
    for (int y = 0; y < n.y; ++y)
        for (int x = 0; x < n.x; ++x) {
            // (kept half a pixel inside the picture: past it the image holds an older one's edge)
            const vec2 at = clamp(first + share * vec2(x, y), vec2(0.5), size - vec2(0.5));
            sum += pow(textureLod(frame, at / whole, 0.0).rgb, vec3(2.2));
        }
    colour = vec4(pow(sum / float(n.x * n.y), vec3(1.0 / 2.2)), 1.0);
#ifdef GRADED
    colour.rgb = graded(colour.rgb, push.red, push.green, push.blue, push.power);
#endif
}
