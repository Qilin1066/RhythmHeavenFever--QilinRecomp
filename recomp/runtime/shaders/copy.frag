// A copy from the EFB to a texture or an external frame buffer: the source
// texel (or the 2x2 box's average), through the copy filter (the line above,
// the line and the line below, weighted as GXSetCopyFilter's coefficients
// say), converted as the copy format reads it, cut to the format's bits, and
// for a display copy through GXSetDispCopyGamma's curve. Intensity is luma
// with BT.601's studio-range coefficients (APPROX: the hardware's own
// rounding). A depth copy (conversions 11-17, gx.hpp's copy_format_of) reads
// the EFB's depth (bound in u_efb's place) as GX's 24 bits and writes the
// bits its format keeps, as the texture format of its layout reads them back.
#version 450

layout(push_constant) uniform Copy {
    vec4 src;
    uvec4 mode;   // x conversion, y 1 for a 2x2 box, z the format's bits (0 8-bit, 1 RGB565, 2 RGB5A3, 3 4-bit), w 1 for a display copy
    vec4 weights;  // x, y, z the weights of the line above, the line, the line below; w the gamma exponent
    vec4 rows;    // x, y the first and last row the filter may read (texel centres); z one line, in texels
} p;
layout(set = 0, binding = 0) uniform sampler2D u_efb;

layout(location = 0) in vec2 v_pos;
layout(location = 0) out vec4 o_color;

vec4 texel(vec2 pos) {
    if (p.mode.y != 0u) {
        ivec2 q = ivec2(floor(pos - 0.5));
        return (texelFetch(u_efb, q, 0) + texelFetch(u_efb, q + ivec2(1, 0), 0) + texelFetch(u_efb, q + ivec2(0, 1), 0) +
                texelFetch(u_efb, q + ivec2(1, 1), 0)) * 0.25;
    }
    return texelFetch(u_efb, ivec2(floor(pos)), 0);
}

// The value cut to n bits (truncated, as the copy writes the top bits) and read back as the
// texture decoder expands it (the bits repeated).
float bits(float v, uint n) {
    uint top = uint(clamp(v, 0.0, 1.0) * 255.0 + 0.5) >> (8u - n);
    uint full = (top << (8u - n)) | (top >> (2u * n >= 8u ? 2u * n - 8u : 0u));
    if (n == 3u) full = (top << 5) | (top << 2) | (top >> 1);
    if (n == 4u) full = top * 17u;
    return float(full) / 255.0;
}

// The depth copies: Z24X8 (RGBA8's layout), Z16 and Z16L (IA8's: the higher byte as alpha), Z8,
// Z8M and Z8L (I8's), Z4 (I4's). The top-left texel of a halving box's 2x2.
vec4 depth_copy(uint mode) {
    ivec2 at = ivec2(floor(p.mode.y != 0u ? v_pos - 0.5 : v_pos));
    uint z = uint(clamp(texelFetch(u_efb, at, 0).r, 0.0, 1.0) * 16777215.0 + 0.5);
    uint hi = z >> 16, mid = (z >> 8) & 255u, lo = z & 255u;
    vec4 o;
    switch (mode) {
    case 11u: o = vec4(float(hi), float(mid), float(lo), 255.0); break;  // Z24X8
    case 12u: o = vec4(vec3(float(mid)), float(hi)); break;               // Z16: the top 16 bits
    case 13u: o = vec4(float(hi)); break;                                 // Z8: the top byte
    case 14u: o = vec4(float(mid)); break;                                // Z8M
    case 15u: o = vec4(float(lo)); break;                                 // Z8L
    case 16u: o = vec4(float((hi >> 4) * 17u)); break;                    // Z4: the top 4 bits
    default: o = vec4(vec3(float(lo)), float(mid)); break;                // Z16L: the low 16 bits
    }
    return o / 255.0;
}

void main() {
    if (p.mode.x >= 11u) {
        o_color = depth_copy(p.mode.x);
        return;
    }
    vec4 c = texel(v_pos);
    if (p.weights.x != 0.0 || p.weights.z != 0.0 || p.weights.y != 1.0) {
        vec2 up = vec2(v_pos.x, clamp(v_pos.y - p.rows.z, p.rows.x, p.rows.y));
        vec2 down = vec2(v_pos.x, clamp(v_pos.y + p.rows.z, p.rows.x, p.rows.y));
        c = clamp(texel(up) * p.weights.x + c * p.weights.y + texel(down) * p.weights.z, 0.0, 1.0);
    }
    float y = dot(c.rgb, vec3(0.257, 0.504, 0.098)) + 16.0 / 255.0;
    switch (p.mode.x) {
    case 0u: o_color = c; break;                          // RGBA8, RGB5A3
    case 1u: o_color = vec4(c.rgb, 1.0); break;           // RGB565, an XFB
    case 2u: o_color = vec4(y); break;                    // I4, I8
    case 3u: o_color = vec4(vec3(y), c.a); break;         // IA4, IA8
    case 4u: o_color = vec4(c.r); break;                  // R4, R8
    case 5u: o_color = vec4(vec3(c.r), c.a); break;       // RA4, RA8
    case 6u: o_color = vec4(c.g); break;                  // G8
    case 7u: o_color = vec4(c.b); break;                  // B8
    case 8u: o_color = vec4(c.a); break;                  // A8
    case 9u: o_color = vec4(vec3(c.g), c.r); break;       // RG8, read as IA8
    default: o_color = vec4(vec3(c.b), c.g); break;       // GB8, read as IA8
    }
    if (p.mode.z == 1u) {
        o_color = vec4(bits(o_color.r, 5u), bits(o_color.g, 6u), bits(o_color.b, 5u), 1.0);
    } else if (p.mode.z == 2u) {
        // RGB5A3: opaque (alpha's top three bits all set) as RGB555, else RGB444 with 3-bit alpha.
        if (o_color.a * 255.0 + 0.5 >= 224.0) o_color = vec4(bits(o_color.r, 5u), bits(o_color.g, 5u), bits(o_color.b, 5u), 1.0);
        else o_color = vec4(bits(o_color.r, 4u), bits(o_color.g, 4u), bits(o_color.b, 4u), bits(o_color.a, 3u));
    } else if (p.mode.z == 3u) {
        o_color = vec4(bits(o_color.r, 4u), bits(o_color.g, 4u), bits(o_color.b, 4u), bits(o_color.a, 4u));
    }
    if (p.mode.w != 0u && p.weights.w != 1.0) o_color.rgb = pow(o_color.rgb, vec3(p.weights.w));
}
