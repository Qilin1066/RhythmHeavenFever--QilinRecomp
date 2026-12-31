// GX's pixel pipeline for one TEV configuration (included by gx.frag, and by
// gx_ztex.frag with GX_Z_TEXTURE defined): the stages, the alpha
// compare and fog. The configuration (stage count, each stage's inputs, ops
// and order, the swap tables, the compare functions, the fog type) is
// specialisation constants, packed by gx_vulkan.cpp's specialise(): the
// driver folds every selector away and compiles straight-line code for it,
// a pipeline per configuration. What changes from draw to draw (registers,
// konst colours, reference values, fog parameters) is the uniform block.
// Integer arithmetic on GX's own ranges: 8-bit inputs, 11-bit signed
// registers, rounded as the TEV rounds.
//
// Indirect texturing: a stage's coordinate is moved by an offset made from
// another texture's texel (three of its bytes, through a matrix or times the
// coordinate itself), in whole 1/128 texels, and may add to the coordinate
// the stage before it used. The texel can also give the bump alpha, which
// stages take as their raster alpha. A
// coordinate's scale into texels and each map's size are in the uniform
// block (gx_vulkan.cpp's indirect_draw); the indirect stages' orders and
// scales and each TEV stage's indirect settings are constants (S0I...).

layout(location = 0) in vec4 v_col0;
layout(location = 1) in vec4 v_col1;
layout(location = 2) in vec3 v_tex[8];
layout(location = 0) out vec4 o_color;
#ifdef GX_Z_TEXTURE
out float gl_FragDepth;
#endif

// ---- the configuration ----
layout(constant_id = 0) const uint NUM_STAGES = 0u;
// Per stage: colour (inputs a | b << 4 | c << 8 | d << 12, then op | bias
// << 4 | scale << 6 | clamp << 8 | out << 9 from bit 16), alpha (the same),
// order (map | coord << 8 | channel << 16; map 255: no texture) and
// selections (konst colour | konst alpha << 8 | raster swap << 16 | texture
// swap << 18).
layout(constant_id = 1) const uint S0C = 0u;   layout(constant_id = 2) const uint S0A = 0u;
layout(constant_id = 3) const uint S0O = 0u;   layout(constant_id = 4) const uint S0K = 0u;
layout(constant_id = 5) const uint S1C = 0u;   layout(constant_id = 6) const uint S1A = 0u;
layout(constant_id = 7) const uint S1O = 0u;   layout(constant_id = 8) const uint S1K = 0u;
layout(constant_id = 9) const uint S2C = 0u;   layout(constant_id = 10) const uint S2A = 0u;
layout(constant_id = 11) const uint S2O = 0u;  layout(constant_id = 12) const uint S2K = 0u;
layout(constant_id = 13) const uint S3C = 0u;  layout(constant_id = 14) const uint S3A = 0u;
layout(constant_id = 15) const uint S3O = 0u;  layout(constant_id = 16) const uint S3K = 0u;
layout(constant_id = 17) const uint S4C = 0u;  layout(constant_id = 18) const uint S4A = 0u;
layout(constant_id = 19) const uint S4O = 0u;  layout(constant_id = 20) const uint S4K = 0u;
layout(constant_id = 21) const uint S5C = 0u;  layout(constant_id = 22) const uint S5A = 0u;
layout(constant_id = 23) const uint S5O = 0u;  layout(constant_id = 24) const uint S5K = 0u;
layout(constant_id = 25) const uint S6C = 0u;  layout(constant_id = 26) const uint S6A = 0u;
layout(constant_id = 27) const uint S6O = 0u;  layout(constant_id = 28) const uint S6K = 0u;
layout(constant_id = 29) const uint S7C = 0u;  layout(constant_id = 30) const uint S7A = 0u;
layout(constant_id = 31) const uint S7O = 0u;  layout(constant_id = 32) const uint S7K = 0u;
layout(constant_id = 33) const uint S8C = 0u;  layout(constant_id = 34) const uint S8A = 0u;
layout(constant_id = 35) const uint S8O = 0u;  layout(constant_id = 36) const uint S8K = 0u;
layout(constant_id = 37) const uint S9C = 0u;  layout(constant_id = 38) const uint S9A = 0u;
layout(constant_id = 39) const uint S9O = 0u;  layout(constant_id = 40) const uint S9K = 0u;
layout(constant_id = 41) const uint S10C = 0u; layout(constant_id = 42) const uint S10A = 0u;
layout(constant_id = 43) const uint S10O = 0u; layout(constant_id = 44) const uint S10K = 0u;
layout(constant_id = 45) const uint S11C = 0u; layout(constant_id = 46) const uint S11A = 0u;
layout(constant_id = 47) const uint S11O = 0u; layout(constant_id = 48) const uint S11K = 0u;
layout(constant_id = 49) const uint S12C = 0u; layout(constant_id = 50) const uint S12A = 0u;
layout(constant_id = 51) const uint S12O = 0u; layout(constant_id = 52) const uint S12K = 0u;
layout(constant_id = 53) const uint S13C = 0u; layout(constant_id = 54) const uint S13A = 0u;
layout(constant_id = 55) const uint S13O = 0u; layout(constant_id = 56) const uint S13K = 0u;
layout(constant_id = 57) const uint S14C = 0u; layout(constant_id = 58) const uint S14A = 0u;
layout(constant_id = 59) const uint S14O = 0u; layout(constant_id = 60) const uint S14K = 0u;
layout(constant_id = 61) const uint S15C = 0u; layout(constant_id = 62) const uint S15A = 0u;
layout(constant_id = 63) const uint S15O = 0u; layout(constant_id = 64) const uint S15K = 0u;
layout(constant_id = 65) const uint SWAPS = 0u;     // table t, channel c: 2 bits at t * 8 + c * 2
layout(constant_id = 66) const uint ACOMPARE = 0u;  // comp0 | comp1 << 3 | op << 6
layout(constant_id = 67) const uint FOG_TYPE = 0u;  // GXFogType (0 none)
layout(constant_id = 68) const uint FLAGS = 0u;     // bit 0 destination alpha; bit 1 indirect stages; bit 2 fog range adjustment; bits 3-4 the Z texture's op (GX_ZT_ADD 1, GX_ZT_REPLACE 2), bits 5-6 its format (8, 16, 24 bits: 0-2); bit 8 + n coordinate n scaled by hand or by another map; bits 16-17 a logic op's other source
// Indirect stage n (GXSetIndTexOrder, GXSetIndTexCoordScale): 8 bits at n * 8,
// map | coord << 3 in IND_ORDER, the s shift | t shift << 4 in IND_SCALE.
layout(constant_id = 69) const uint IND_ORDER = 0u;
layout(constant_id = 70) const uint IND_SCALE = 0u;
// Per TEV stage (GXSetTevIndirect, 0 for a direct stage): indirect stage |
// format << 2 | bias << 4 | matrix << 9 (GXIndTexMtxID) | wrap s << 13 |
// wrap t << 16 | add the stage before's << 19 | LOD from the unmodified
// coordinate << 20 | a texel looked up << 21 | coordinate << 22 | it has
// one << 25 | the bump alpha's component (GXIndTexAlphaSel) << 26 | an
// indirect stage << 31. With FLAGS bit 1, a direct stage
// still gives its coordinate (bits 22-25) for a next stage that adds to it.
layout(constant_id = 71) const uint S0I = 0u;  layout(constant_id = 72) const uint S1I = 0u;
layout(constant_id = 73) const uint S2I = 0u;  layout(constant_id = 74) const uint S3I = 0u;
layout(constant_id = 75) const uint S4I = 0u;  layout(constant_id = 76) const uint S5I = 0u;
layout(constant_id = 77) const uint S6I = 0u;  layout(constant_id = 78) const uint S7I = 0u;
layout(constant_id = 79) const uint S8I = 0u;  layout(constant_id = 80) const uint S9I = 0u;
layout(constant_id = 81) const uint S10I = 0u; layout(constant_id = 82) const uint S11I = 0u;
layout(constant_id = 83) const uint S12I = 0u; layout(constant_id = 84) const uint S13I = 0u;
layout(constant_id = 85) const uint S14I = 0u; layout(constant_id = 86) const uint S15I = 0u;

// ---- what changes from draw to draw ----
layout(set = 0, binding = 0, std140) uniform Draw {
    ivec4 regs[4];     // PREV, REG0, REG1, REG2 as GXSetTevColor(S10) left them
    ivec4 konst[4];    // K0..K3
    uvec4 misc;        // x alpha refs (ref0 | ref1 << 8); y destination alpha; z fog colour (r | g << 8 | b << 16); w the Z texture's bias
    vec4 fog_abc;      // A, B, C (gx_vulkan.cpp's pack_draw)
    vec4 depth_range;  // the viewport's near and far
    uvec4 tcscale[8];  // per texture coordinate n: y s scale, z t scale (FLAGS bit 8 + n: scaled by hand or by
                       // another map's size); x coordinate n's scale into texels (indirect stages), w map n's
                       // size in the game's texels (each s | t << 16; with indirect stages or bits 8-15)
    ivec4 indmtx[3];   // the indirect matrices: 16-bit fields m00 m01 | m02 m10 | m11 m12, then the scale exponent
    vec4 fog_range[3]; // GXFogAdjTable's ten factors (at 32 ... 320 pixels from the centre), then the centre column and 1 / 32 pixels
};
layout(set = 0, binding = 1) uniform sampler2D u_tex[8];

vec4 sample_map(uint map, vec2 uv) {
    switch (map) {
    case 0u: return texture(u_tex[0], uv);
    case 1u: return texture(u_tex[1], uv);
    case 2u: return texture(u_tex[2], uv);
    case 3u: return texture(u_tex[3], uv);
    case 4u: return texture(u_tex[4], uv);
    case 5u: return texture(u_tex[5], uv);
    case 6u: return texture(u_tex[6], uv);
    default: return texture(u_tex[7], uv);
    }
}
vec4 sample_map_grad(uint map, vec2 uv, vec2 dx, vec2 dy) {
    switch (map) {
    case 0u: return textureGrad(u_tex[0], uv, dx, dy);
    case 1u: return textureGrad(u_tex[1], uv, dx, dy);
    case 2u: return textureGrad(u_tex[2], uv, dx, dy);
    case 3u: return textureGrad(u_tex[3], uv, dx, dy);
    case 4u: return textureGrad(u_tex[4], uv, dx, dy);
    case 5u: return textureGrad(u_tex[5], uv, dx, dy);
    case 6u: return textureGrad(u_tex[6], uv, dx, dy);
    default: return textureGrad(u_tex[7], uv, dx, dy);
    }
}

vec2 coord_uv(uint coord) {
    vec3 tc = v_tex[coord];
    return tc.z != 0.0 ? tc.xy / tc.z : tc.xy;
}
vec2 halves(uint v) { return vec2(float(v & 0xFFFFu), float(v >> 16)); }
// ---- indirect texturing ----
// Coordinates are whole numbers of 1/128 texel. What isn't marked observed is as libogc's gx.h and US
// patent 7,002,591 describe it.
ivec2 moved = ivec2(0);  // the coordinate the stage before used
int bump = 0;            // the last bump alpha a stage selected

const float FURTHEST = 1073741824.0;  // (what an int surely holds)
ivec2 own_coordinate(uint coord) {
    return ivec2(clamp(coord_uv(coord) * halves(tcscale[coord].x) * 128.0, vec2(-FURTHEST), vec2(FURTHEST)));
}
// Where a coordinate lies in a map, 0 to 1, by the game's size of it.
vec2 place_in(uint map, ivec2 at) { return vec2(at) / (128.0 * halves(tcscale[map].w)); }

// The texel indirect stage n looks up: its alpha, blue and green are the offsets S, T and U (observed).
ivec3 offset_bytes(uint n) {
    uint order = IND_ORDER >> (n * 8u), scale = IND_SCALE >> (n * 8u);
    ivec2 at = own_coordinate((order >> 3u) & 7u) >> ivec2(scale & 15u, (scale >> 4u) & 15u);
    return ivec4(round(sample_map(order & 7u, place_in(order & 7u, at)) * 255.0)).abg;
}

// The bump alpha of a byte: its five highest bits, or in the formats with 5, 4 and 3 bits of offset
// the 3, 4 and 5 lowest, which the offset leaves, at the top of a byte.
int bump_alpha(int byte, uint format) { return format == 0u ? byte & 0xF8 : (byte << (6 - int(format))) & 0xFF; }

// How far the offsets move a stage's coordinate, by the matrix the stage names: a constant one, or the
// coordinate times S or T (GX_ITM_S0, GX_ITM_T0 and after), and that matrix's scale.
ivec2 indirect_offset(uint word, ivec3 stu, ivec2 own) {
    uint format = (word >> 2u) & 3u, matrix = (word >> 9u) & 3u, kind = (word >> 11u) & 3u;
    if (matrix == 0u || kind == 3u) return ivec2(0);
    if (format != 0u) stu >>= int(format) + 2;  // the byte's 5, 4 or 3 highest bits
    stu += ivec3((uvec3(word) >> uvec3(4u, 5u, 6u)) & 1u) * (format == 0u ? -128 : 1);
    ivec4 m = indmtx[matrix - 1u];
    ivec2 offset;
    if (kind == 0u) {
        ivec3 low = bitfieldExtract(m.xyz, 0, 16), high = bitfieldExtract(m.xyz, 16, 16);
        // The elements are 1024ths of a texel, and 128 make a texel here: an eighth.
        offset = ivec2(low.x * stu.x + high.x * stu.y + low.y * stu.z,
                       high.y * stu.x + low.z * stu.y + high.z * stu.z) >> 3;
    } else {
        offset = (own * (kind == 1u ? stu.x : stu.y)) >> 8;  // (the 8: observed)
    }
    // Times 2^-17 to 2^46. From 2^24 on nothing is left in the sum's 24 bits.
    return m.w >= 24 ? ivec2(0) : m.w >= 0 ? offset << m.w : offset >> min(-m.w, 31);
}

// GXIndTexWrap: off, every 256, 128, 64, 32 or 16 texels, or 0.
int wrapped(int x, uint wrap) { return wrap == 0u ? x : wrap < 6u ? x & ((0x10000 >> wrap) - 1) : 0; }

// A stage's coordinate after its indirect settings, which may also set the bump alpha.
ivec2 moved_coordinate(uint word, ivec2 own) {
    ivec2 offset = ivec2(0);
    if (((word >> 21u) & 1u) != 0u) {
        ivec3 stu = offset_bytes(word & 3u);
        offset = indirect_offset(word, stu, own);
        uint which = (word >> 26u) & 3u;
        if (which != 0u) bump = bump_alpha(stu[which - 1u], (word >> 2u) & 3u);
    } else if (((word >> 26u) & 3u) != 0u) {
        bump = 0;  // (of an indirect stage that is off)
    }
    ivec2 sum = ivec2(wrapped(own.x, (word >> 13u) & 7u), wrapped(own.y, (word >> 16u) & 7u)) + offset;
    if (((word >> 19u) & 1u) != 0u) sum += moved;
    return (sum << 8) >> 8;  // 24 bits, with a sign (observed)
}

ivec4 swizzle(ivec4 c, uint table) {
    uint t = SWAPS >> (table * 8u);
    return ivec4(c[t & 3u], c[(t >> 2) & 3u], c[(t >> 4) & 3u], c[(t >> 6) & 3u]);
}

// Konst fractions (selectors 0-7: 1, 7/8 ... 1/8) and the K registers.
// 255, 223, 191, 159 for 1 to 5/8; 128, 96, 64, 32 for 1/2 to 1/8 (the hardware's table:
// the lower four are exact multiples of 32, not one less).
int kfrac(uint sel) { return sel == 0u ? 255 : sel < 4u ? int(8u - sel) * 32 - 1 : int(8u - sel) * 32; }
ivec3 kcolor(uint sel) {
    if (sel < 8u) return ivec3(kfrac(sel));
    if (sel < 16u) return konst[sel - 12u].rgb;
    uint k = (sel - 16u) & 3u, ch = (sel - 16u) >> 2;
    return ivec3(konst[k][ch]);
}
int kalpha(uint sel) {
    if (sel < 8u) return kfrac(sel);
    uint k = (sel - 16u) & 3u, ch = (sel - 16u) >> 2;
    return konst[k][ch];
}

ivec4 r[4];
ivec4 tex, ras;
ivec3 k3;
int ka;

ivec3 carg(uint a) {
    switch (a) {
    case 0u: return r[0].rgb;
    case 1u: return ivec3(r[0].a);
    case 2u: return r[1].rgb;
    case 3u: return ivec3(r[1].a);
    case 4u: return r[2].rgb;
    case 5u: return ivec3(r[2].a);
    case 6u: return r[3].rgb;
    case 7u: return ivec3(r[3].a);
    case 8u: return tex.rgb;
    case 9u: return ivec3(tex.a);
    case 10u: return ras.rgb;
    case 11u: return ivec3(ras.a);
    case 12u: return ivec3(255);
    case 13u: return ivec3(128);
    case 14u: return k3;
    default: return ivec3(0);
    }
}
int aarg(uint a) {
    switch (a) {
    case 0u: return r[0].a;
    case 1u: return r[1].a;
    case 2u: return r[2].a;
    case 3u: return r[3].a;
    case 4u: return tex.a;
    case 5u: return ras.a;
    case 6u: return ka;
    default: return 0;
    }
}

// (D + bias + or - the mix of A and B by C) times the scale, in whole numbers, not yet clamped (US patent
// 7,034,828; YAGCD 5.11.1). op: 0 add, 1 subtract. bias: 0 none, 1 +128, 2 -128. s: 0 times 1, 1 times 2,
// 2 times 4, 3 halved. The mix is in 256ths, so C counts one more from 128 up, for 255 to be a whole; it
// is scaled before its fraction is rounded away, with 128 added, or 127 to subtract, or nothing when the
// sum is halved after (these three: observed).
ivec3 tev_lerp(ivec3 A, ivec3 B, ivec3 C, ivec3 D, uint op, uint bias, uint s) {
    bool minus = op == 1u, halved = s == 3u;
    int up = halved ? 0 : int(s);
    ivec3 part = (A << 8) + (B - A) * (C + (C >> 7));
    part = ((part << up) + (halved ? 0 : minus ? 127 : 128)) >> 8;
    ivec3 base = (D + (bias == 1u ? 128 : bias == 2u ? -128 : 0)) << up;
    ivec3 sum = minus ? base - part : base + part;
    return halved ? sum >> 1 : sum;
}
int tev_lerp1(int A, int B, int C, int D, uint op, uint bias, uint s) {
    return tev_lerp(ivec3(A), ivec3(B), ivec3(C), ivec3(D), op, bias, s).x;
}

// The compare ops' keys: R8, GR16, BGR24 from a colour.
int key(ivec3 c, uint op) {
    uint w = (op - 8u) >> 1;  // 0 R8, 1 GR16, 2 BGR24
    return w == 0u ? c.r : w == 1u ? (c.g << 8 | c.r) : (c.b << 16 | c.g << 8 | c.r);
}

void set_out(uint reg, ivec3 c) {
    if (reg == 0u) r[0].rgb = c; else if (reg == 1u) r[1].rgb = c; else if (reg == 2u) r[2].rgb = c; else r[3].rgb = c;
}
void set_out_a(uint reg, int a) {
    if (reg == 0u) r[0].a = a; else if (reg == 1u) r[1].a = a; else if (reg == 2u) r[2].a = a; else r[3].a = a;
}

// One TEV stage, its configuration as arguments (constants after
// specialisation and inlining).
void stage(uint CW, uint AW, uint OW, uint KW, uint IW) {
    uint map = OW & 255u, coord = (OW >> 8) & 255u, chan = (OW >> 16) & 255u;
    tex = ivec4(0);
    if ((IW >> 31) != 0u) {
        // Moved by its indirect texture. The level of detail is the moved coordinate's or, where the stage
        // asks (GXSetTevIndirect's utcLod), the unmoved one's: an offset's jumps then don't blur it.
        bool has_coord = ((IW >> 25) & 1u) != 0u;
        uint own = (IW >> 22) & 7u;
        moved = moved_coordinate(IW, has_coord ? own_coordinate(own) : ivec2(0));
        if (map != 255u) {
            vec2 uv = place_in(map, moved);
            vec4 texel;
            if (has_coord && ((IW >> 20) & 1u) != 0u) {
                vec2 plain = coord_uv(own) * halves(tcscale[own].x) / halves(tcscale[map].w);
                texel = sample_map_grad(map, uv, dFdx(plain), dFdy(plain));
            } else {
                texel = sample_map(map, uv);
            }
            tex = swizzle(ivec4(round(texel * 255.0)), (KW >> 18) & 3u);
        }
    } else if (map != 255u) {
        if ((FLAGS & 2u) != 0u && ((IW >> 25) & 1u) != 0u) {
            moved = own_coordinate((IW >> 22) & 7u);  // what the next stage may add to (observed)
        }
        vec2 uv = coord_uv(coord);
        // GX scales a coordinate by one map's size (the setup unit's: the last stage's map on it) or
        // by the game's own scale (GXSetTexCoordScaleManually); a stage whose map is another size
        // reads it in that scale's texels. The map's size is the game's, whatever its image's.
        if (((FLAGS >> (8u + coord)) & 1u) != 0u) uv = uv * vec2(tcscale[coord].yz) / halves(tcscale[map].w);
        tex = swizzle(ivec4(round(sample_map(map, uv) * 255.0)), (KW >> 18) & 3u);
    } else if ((FLAGS & 2u) != 0u && ((IW >> 25) & 1u) != 0u) {
        moved = own_coordinate((IW >> 22) & 7u);  // (the same, for a stage that samples nothing)
    }
    // The bump alphas go through the stage's raster swap table as the colour channels do (they
    // were put in after it: a table moving alpha to another channel was ignored for them).
    vec4 rc = chan == 4u ? v_col0 : chan == 5u ? v_col1 : vec4(0.0);
    ivec4 rin = ivec4(round(clamp(rc, 0.0, 255.0)));
    // GX_ALPHA_BUMP, and GX_ALPHA_BUMPN with its top bits repeated below, so that the most is 255.
    if (chan == 7u) rin = ivec4(0, 0, 0, bump);
    else if (chan == 8u) rin = ivec4(0, 0, 0, bump | (bump >> 5));
    ras = swizzle(rin, (KW >> 16) & 3u);
    k3 = kcolor(KW & 255u);
    ka = kalpha((KW >> 8) & 255u);

    // colour
    ivec3 A = carg(CW & 15u) & 255, B = carg((CW >> 4) & 15u) & 255;
    ivec3 C = carg((CW >> 8) & 15u) & 255, D = carg((CW >> 12) & 15u);
    uint op = (CW >> 16) & 15u, bias = (CW >> 20) & 3u, scl = (CW >> 22) & 3u, out_reg = (CW >> 25) & 3u;
    bool clamp8 = ((CW >> 24) & 1u) != 0u;
    ivec3 cv;
    if (op < 2u) {
        cv = tev_lerp(A, B, C, D, op, bias, scl);
    } else if (op >= 14u) {
        bvec3 hit = op == 14u ? greaterThan(A, B) : equal(A, B);
        cv = D + ivec3(hit) * C;
    } else {
        bool hit = (op & 1u) == 0u ? key(A, op) > key(B, op) : key(A, op) == key(B, op);
        cv = D + (hit ? C : ivec3(0));
    }
    cv = clamp8 ? clamp(cv, 0, 255) : clamp(cv, -1024, 1023);

    // alpha (its compare ops 8-13 compare the stage's colour inputs)
    int aA = aarg(AW & 7u) & 255, aB = aarg((AW >> 4) & 7u) & 255;
    int aC = aarg((AW >> 8) & 7u) & 255, aD = aarg((AW >> 12) & 7u);
    uint aop = (AW >> 16) & 15u, abias = (AW >> 20) & 3u, ascl = (AW >> 22) & 3u, aout = (AW >> 25) & 3u;
    bool aclamp = ((AW >> 24) & 1u) != 0u;
    int av;
    if (aop < 2u) {
        av = tev_lerp1(aA, aB, aC, aD, aop, abias, ascl);
    } else if (aop >= 14u) {
        bool hit = aop == 14u ? aA > aB : aA == aB;
        av = aD + (hit ? aC : 0);
    } else {
        bool hit = (aop & 1u) == 0u ? key(A, aop) > key(B, aop) : key(A, aop) == key(B, aop);
        av = aD + (hit ? aC : 0);
    }
    av = aclamp ? clamp(av, 0, 255) : clamp(av, -1024, 1023);

    set_out(out_reg, cv);
    set_out_a(aout, av);
}

ivec4 reg_of(uint reg) { return reg == 0u ? r[0] : reg == 1u ? r[1] : reg == 2u ? r[2] : r[3]; }
// The last stage's colour and alpha words: its result goes to the EFB whatever register it
// writes (one ending in REG0-2 drew the stale PREV).
uint last_word(uint n, bool alpha) {
    uvec2 w = n == 1u ? uvec2(S0C, S0A) : n == 2u ? uvec2(S1C, S1A) : n == 3u ? uvec2(S2C, S2A) : n == 4u ? uvec2(S3C, S3A)
            : n == 5u ? uvec2(S4C, S4A) : n == 6u ? uvec2(S5C, S5A) : n == 7u ? uvec2(S6C, S6A) : n == 8u ? uvec2(S7C, S7A)
            : n == 9u ? uvec2(S8C, S8A) : n == 10u ? uvec2(S9C, S9A) : n == 11u ? uvec2(S10C, S10A) : n == 12u ? uvec2(S11C, S11A)
            : n == 13u ? uvec2(S12C, S12A) : n == 14u ? uvec2(S13C, S13A) : n == 15u ? uvec2(S14C, S14A) : uvec2(S15C, S15A);
    return alpha ? w.y : w.x;
}

bool alpha_test(uint comp, int a, int ref) {
    switch (comp) {
    case 0u: return false;
    case 1u: return a < ref;
    case 2u: return a == ref;
    case 3u: return a <= ref;
    case 4u: return a > ref;
    case 5u: return a != ref;
    case 6u: return a >= ref;
    default: return true;
    }
}

void main() {
    for (int i = 0; i < 4; ++i) r[i] = regs[i];
    if (NUM_STAGES > 0u) stage(S0C, S0A, S0O, S0K, S0I);
    if (NUM_STAGES > 1u) stage(S1C, S1A, S1O, S1K, S1I);
    if (NUM_STAGES > 2u) stage(S2C, S2A, S2O, S2K, S2I);
    if (NUM_STAGES > 3u) stage(S3C, S3A, S3O, S3K, S3I);
    if (NUM_STAGES > 4u) stage(S4C, S4A, S4O, S4K, S4I);
    if (NUM_STAGES > 5u) stage(S5C, S5A, S5O, S5K, S5I);
    if (NUM_STAGES > 6u) stage(S6C, S6A, S6O, S6K, S6I);
    if (NUM_STAGES > 7u) stage(S7C, S7A, S7O, S7K, S7I);
    if (NUM_STAGES > 8u) stage(S8C, S8A, S8O, S8K, S8I);
    if (NUM_STAGES > 9u) stage(S9C, S9A, S9O, S9K, S9I);
    if (NUM_STAGES > 10u) stage(S10C, S10A, S10O, S10K, S10I);
    if (NUM_STAGES > 11u) stage(S11C, S11A, S11O, S11K, S11I);
    if (NUM_STAGES > 12u) stage(S12C, S12A, S12O, S12K, S12I);
    if (NUM_STAGES > 13u) stage(S13C, S13A, S13O, S13K, S13I);
    if (NUM_STAGES > 14u) stage(S14C, S14A, S14O, S14K, S14I);
    if (NUM_STAGES > 15u) stage(S15C, S15A, S15O, S15K, S15I);
    // The last stage's result leaves the TEV in 8 bits: an unclamped one wraps (its register's
    // low byte), as the hardware's output does; a clamped one is within 0-255 already. It was
    // clamped, so an unclamped -1 came out 0 instead of 255.
    ivec4 res = r[0] & 255;
    if (NUM_STAGES > 0u)
        res = ivec4(reg_of((last_word(NUM_STAGES, false) >> 25) & 3u).rgb, reg_of((last_word(NUM_STAGES, true) >> 25) & 3u).a) & 255;

    uint comp0 = ACOMPARE & 7u, comp1 = (ACOMPARE >> 3) & 7u, aop = (ACOMPARE >> 6) & 3u;
    bool t0 = alpha_test(comp0, res.a, int(misc.x & 255u)), t1 = alpha_test(comp1, res.a, int((misc.x >> 8) & 255u));
    bool pass = aop == 0u ? (t0 && t1) : aop == 1u ? (t0 || t1) : aop == 2u ? (t0 != t1) : (t0 == t1);
    if (!pass) discard;

    vec4 outc = vec4(res) / 255.0;
    // Fog: the depth as GX's fog sees it, the pixel's own depth as the EFB
    // takes it (GXSetFog's A, B and C are made for depth from 0 to 1; it was
    // taken relative to the viewport's near and far, so a viewport with a
    // narrower depth range, as games set for layers drawn at one depth, was
    // fogged as if it spanned all of it), its distance into the fog (0 at
    // the start, 1 at the end), then the curve. APPROX: GX's fixed-point steps.
    if (FOG_TYPE != 0u) {
        float zs = gl_FragCoord.z;
        float eye = (FOG_TYPE & 8u) != 0u ? fog_abc.x * zs : fog_abc.x / (fog_abc.y - zs);
        if ((FLAGS & 4u) != 0u) {
            // Range adjustment: the distance grows away from the centre column by k, the
            // table's factor (GXInitFogAdjTable's 256 * sqrt(1 + (x / z)^2), over 256) between
            // its 32-pixel steps (1 at the centre, its last entry beyond).
            float at = min(abs(gl_FragCoord.x - fog_range[2].z) * fog_range[2].w, 10.0);
            int n = int(floor(at));
            float k0 = n == 0 ? 1.0 : fog_range[(n - 1) >> 2][(n - 1) & 3];
            float k1 = fog_range[min(n, 9) >> 2][min(n, 9) & 3];
            eye *= mix(k0, k1, n >= 10 ? 0.0 : at - float(n));
        }
        float ze = eye - fog_abc.z;
        float f = clamp(ze, 0.0, 1.0);
        uint curve = FOG_TYPE & 7u;
        if (curve == 4u) f = 1.0 - exp2(-8.0 * f);
        else if (curve == 5u) f = 1.0 - exp2(-8.0 * f * f);
        else if (curve == 6u) f = exp2(-8.0 * (1.0 - f));
        else if (curve == 7u) f = exp2(-8.0 * (1.0 - f) * (1.0 - f));
        vec3 fc = vec3(misc.z & 255u, (misc.z >> 8) & 255u, (misc.z >> 16) & 255u) / 255.0;
        outc.rgb = mix(outc.rgb, fc, f);
    }
    if ((FLAGS & 1u) != 0u) outc.a = float(misc.y & 255u) / 255.0;  // destination alpha
    // A logic op's other source, where the GPU has no logic ops (gx_vulkan.cpp's kLogicBlend).
    uint help = (FLAGS >> 16) & 3u;
    if (help == 1u) outc = vec4(0.0);
    else if (help == 2u) outc = vec4(1.0);
    else if (help == 3u) outc = 1.0 - outc;
    o_color = outc;
#ifdef GX_Z_TEXTURE
    // GXSetZTexture: the last stage's texel as a depth (8 bits its alpha; 16 bits its alpha above
    // its red, IA8's two bytes; 24 bits red, green and blue, RGBA8's three), plus the bias, in
    // place of the pixel's depth or added to it, within 24 bits. (APPROX: the fog above saw the
    // pixel's own depth.)
    uint ztype = (FLAGS >> 5) & 3u;
    int zt = ztype == 0u ? tex.a : ztype == 1u ? (tex.a << 8 | tex.r) : (tex.r << 16 | tex.g << 8 | tex.b);
    int z = zt + int(misc.w & 0xFFFFFFu);
    if (((FLAGS >> 3) & 3u) == 1u) z += int(gl_FragCoord.z * 16777215.0 + 0.5);
    gl_FragDepth = float(z & 0xFFFFFF) / 16777215.0;
#endif
}
