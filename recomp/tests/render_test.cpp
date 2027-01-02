// The renderer (gx_vulkan.cpp) end to end, without the game: GX state and draws made by hand go through the
// Sink the game's natives use, on a Vulkan device and a window that is never shown; the picture VIFlush puts on
// the screen is read back and checked, at internal resolutions of 1x, 2x and 3x. Exit 77 (skipped) without a
// Vulkan 1.3 device or a display. The data folder is one of the test's own, made and removed here.
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "coherence.hpp"
#include "gx.hpp"
#include "gx_vulkan.hpp"
#include "machine.hpp"
#include "native.hpp"
#include "pause.hpp"
#include "settings.hpp"

// What `qilin lift --runtime` would supply: nothing is called here.
namespace qilin::rt {
extern const FnEntry g_functions[] = {{0, nullptr}};
extern const size_t g_function_count = 0;
extern const NativeEntry g_natives[] = {{0, nullptr, nullptr}};
extern const size_t g_native_count = 0;
extern const Symbol g_symbols[] = {{0, nullptr}};
extern const size_t g_symbol_count = 0;
}  // namespace qilin::rt

namespace {
namespace rt = qilin::rt;
namespace gx = qilin::rt::gx;

void set_env(const char* name, const std::string& value) {
#if defined(_WIN32)
    _putenv_s(name, value.c_str());
#else
    setenv(name, value.c_str(), 1);
#endif
}

int failures = 0;
std::string when;  // the internal resolution, for the messages
void check(bool ok, const std::string& what) {
    std::printf("%s %s%s\n", ok ? "ok  " : "FAIL", what.c_str(), when.c_str());
    std::fflush(stdout);
    if (!ok) ++failures;
}

constexpr uint32_t kXfb = 0x81000000u, kXfb2 = 0x81100000u, kTexels = 0x80100000u, kCopies = 0x80400000u;

struct V {
    float x, y, z;  // EFB pixels, and the depth from 0 to 1
    uint8_t r = 255, g = 255, b = 255, a = 255;
    float s = 0, t = 0;
};

// The state GXInit and a plain 2D setup leave: vertex colours through one TEV stage, no depth test.
gx::State plain() {
    gx::State s;
    s.desc[gx::kPos] = gx::kDirect, s.fmt[0][gx::kPos] = {1, gx::kF32, 0};
    s.desc[gx::kClr0] = gx::kDirect, s.fmt[0][gx::kClr0] = {1, gx::kRgba8, 0};
    s.mtx[0] = s.mtx[5] = s.mtx[10] = 1.0f;
    s.nrm_mtx[0] = s.nrm_mtx[4] = s.nrm_mtx[8] = 1.0f;
    s.projection_type = 1;
    s.projection = {2.0f / 640.0f, -1.0f, -2.0f / 528.0f, 1.0f, 1.0f, -1.0f};  // (the depth is the vertex's z)
    s.viewport[2] = 640, s.viewport[3] = 528, s.viewport[5] = 1;
    s.scissor[2] = 640, s.scissor[3] = 528;
    s.num_chans = 1, s.chan[0].mat_src = s.chan[2].mat_src = 1;
    s.num_tev_stages = 1, s.tev[0].channel = 4;
    s.tev[0].color_in[3] = 10, s.tev[0].alpha_in[3] = 5;  // the raster colour
    for (auto& t : s.swap_table) t = {0, 1, 2, 3};
    s.z_enable = false;
    s.disp_src[2] = 640, s.disp_src[3] = 528, s.disp_dst_width = 640, s.disp_dst_height = 528;
    s.clear_color = {0, 0, 0, 255};
    return s;
}
void with_depth(gx::State& s, bool update = true) { s.z_enable = true, s.z_update = update, s.z_func = 3; }
// Stage 0 from map 0 through coordinate 0: the texture's colour alone, or times the vertices'.
void with_texture(gx::State& s, uint32_t image, uint16_t w, uint16_t h, uint32_t format, uint32_t mode0 = 0, bool times = false) {
    s.desc[gx::kTex0] = gx::kDirect, s.fmt[0][gx::kTex0] = {1, gx::kF32, 0};
    s.num_texgens = 1;
    s.tex[0] = {};
    s.tex[0].loaded = true, s.tex[0].image = image, s.tex[0].width = w, s.tex[0].height = h, s.tex[0].format = gx::texture_unit_format(format), s.tex[0].mode0 = mode0;
    s.tev[0].coord = 0, s.tev[0].map = 0;
    const uint8_t c[4] = {15, 8, 10, 15}, a[4] = {7, 4, 5, 7}, ca[4] = {15, 15, 15, 8}, aa[4] = {7, 7, 7, 4};
    std::copy_n(times ? c : ca, 4, s.tev[0].color_in), std::copy_n(times ? a : aa, 4, s.tev[0].alpha_in);
}
void blend(gx::State& s, uint8_t type, uint8_t src = 1, uint8_t dst = 0) { s.blend_type = type, s.blend_src = src, s.blend_dst = dst; }
void scissor(gx::State& s, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) { s.scissor[0] = x0, s.scissor[1] = y0, s.scissor[2] = x1 - x0, s.scissor[3] = y1 - y0; }

void put(std::vector<uint8_t>& out, float f) {
    const uint32_t v = std::bit_cast<uint32_t>(f);
    out.insert(out.end(), {uint8_t(v >> 24), uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v)});
}
void draw(const gx::State& s, uint8_t primitive, const std::vector<V>& vs) {
    gx::Draw d;
    d.primitive = primitive, d.count = uint16_t(vs.size());
    for (const V& v : vs) {
        put(d.vertices, v.x), put(d.vertices, v.y), put(d.vertices, v.z);
        if (s.desc[gx::kNrm] != gx::kNone) put(d.vertices, 0), put(d.vertices, 0), put(d.vertices, 1);
        d.vertices.insert(d.vertices.end(), {v.r, v.g, v.b, v.a});
        if (s.desc[gx::kTex0] != gx::kNone) put(d.vertices, v.s), put(d.vertices, v.t);
    }
    d.vertex_size = vs.empty() ? 0 : uint32_t(d.vertices.size() / vs.size());
    gx::sink().draw(s, d);
}
struct C {
    uint8_t r, g, b, a = 255;
};
void quad(const gx::State& s, float x0, float y0, float x1, float y1, float z, C c, float s1 = 1, float t1 = 1) {
    draw(s, gx::kQuads, {{x0, y0, z, c.r, c.g, c.b, c.a, 0, 0}, {x1, y0, z, c.r, c.g, c.b, c.a, s1, 0}, {x1, y1, z, c.r, c.g, c.b, c.a, s1, t1}, {x0, y1, z, c.r, c.g, c.b, c.a, 0, t1}});
}

// The picture on the screen.
struct Shown {
    gx::Picture p;
    unsigned scale = 1;
    const uint8_t* raw(int x, int y) const {
        static const uint8_t none[4] = {1, 2, 3, 4};
        if (x < 0 || y < 0 || uint32_t(x) >= p.width || uint32_t(y) >= p.height) return none;
        return p.rgba.data() + 4 * (size_t(y) * p.width + size_t(x));
    }
    const uint8_t* at(int x, int y) const { return raw(x * int(scale) + int(scale) / 2, y * int(scale) + int(scale) / 2); }
};
std::string rgb(const uint8_t* p) { return std::to_string(p[0]) + "," + std::to_string(p[1]) + "," + std::to_string(p[2]); }
bool is(const uint8_t* p, int r, int g, int b, int within = 1) { return std::abs(p[0] - r) <= within && std::abs(p[1] - g) <= within && std::abs(p[2] - b) <= within; }

Shown shown(uint32_t xfb = kXfb, bool black = false) {
    gx::sink().show_display(xfb, black);
    Shown out;
    out.scale = gx::internal_scale();
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!gx::read_shown_picture(out.p)) {
        if (std::chrono::steady_clock::now() > until) {
            check(false, "the picture can't be read back");
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return out;
}
// The frame's end as a game makes it: the EFB copied to the frame buffer and cleared (black, the far plane), and shown.
Shown finish(bool clear = true) {
    gx::sink().copy_display(plain(), kXfb, clear);
    return shown();
}
// GXCopyTex of a rectangle; `s` for what the clear and the pixel format need.
void copy_texture(gx::State s, uint32_t dest, uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint32_t format, bool clear = false, bool half = false) {
    s.tex_src[0] = x, s.tex_src[1] = y, s.tex_src[2] = w, s.tex_src[3] = h;
    s.tex_dst_width = half ? w / 2 : w, s.tex_dst_height = half ? h / 2 : h, s.tex_dst_format = format, s.tex_dst_mipmap = half;
    gx::sink().copy_texture(s, dest, clear);
}
// A copy drawn over the picture at (x, y), as large as it is.
void paste(uint32_t image, uint16_t w, uint16_t h, uint32_t format, float x, float y) {
    gx::State s = plain();
    with_texture(s, image, w, h, format);
    quad(s, x, y, x + w, y + h, 0, {255, 255, 255});
}
void clear_of(uint16_t x, uint16_t y, uint16_t w, uint16_t h, C c, uint32_t z = 0xFFFFFF, uint32_t to = kXfb2) {
    gx::State s = plain();
    s.disp_src[0] = x, s.disp_src[1] = y, s.disp_src[2] = w, s.disp_src[3] = h;
    s.clear_color = {c.r, c.g, c.b, c.a}, s.clear_z = z;
    gx::sink().copy_display(s, to, true);
}

// ---- the cases ----
void primitives() {
    const gx::State s = plain();
    quad(s, 100, 100, 200, 150, 0, {255, 0, 0});
    draw(s, gx::kTriangles, {{300, 100, 0, 0, 255, 0}, {400, 100, 0, 0, 255, 0}, {300, 200, 0, 0, 255, 0}});
    draw(s, gx::kTriangleStrip, {{100, 300, 0, 0, 0, 255}, {100, 400, 0, 0, 0, 255}, {200, 300, 0, 0, 0, 255}, {200, 400, 0, 0, 0, 255}});
    draw(s, gx::kTriangleFan, {{300, 300, 0, 255, 255, 0}, {400, 300, 0, 255, 255, 0}, {400, 400, 0, 255, 255, 0}, {300, 400, 0, 255, 255, 0}});
    gx::State l = s;
    l.line_width = 6, l.point_size = 10;
    draw(l, gx::kLines, {{450, 100, 0}, {550, 100, 0}});
    draw(l, gx::kLineStrip, {{500, 200, 0}, {500, 300, 0}, {500, 400, 0}});
    draw(l, gx::kPoints, {{600, 300, 0}});
    const Shown p = finish();
    check(is(p.at(100, 100), 255, 0, 0) && is(p.at(199, 149), 255, 0, 0) && is(p.at(99, 100), 0, 0, 0) && is(p.at(200, 120), 0, 0, 0) && is(p.at(150, 150), 0, 0, 0) &&
              is(p.at(150, 99), 0, 0, 0),
          "a quad covers its pixels and no other");
    check(is(p.at(310, 110), 0, 255, 0) && is(p.at(390, 190), 0, 0, 0), "a triangle");
    check(is(p.at(105, 395), 0, 0, 255) && is(p.at(195, 305), 0, 0, 255) && is(p.at(195, 395), 0, 0, 255) && is(p.at(105, 305), 0, 0, 255), "a strip");
    check(is(p.at(305, 395), 255, 255, 0) && is(p.at(395, 305), 255, 255, 0) && is(p.at(350, 350), 255, 255, 0), "a fan");
    check(is(p.at(500, 97), 255, 255, 255) && is(p.at(500, 102), 255, 255, 255) && is(p.at(480, 96), 0, 0, 0) && is(p.at(480, 103), 0, 0, 0) && is(p.at(497, 250), 255, 255, 255) &&
              is(p.at(502, 350), 255, 255, 255) && is(p.at(503, 250), 0, 0, 0),
          "lines six pixels wide");
    check(is(p.at(595, 295), 255, 255, 255) && is(p.at(604, 304), 255, 255, 255) && is(p.at(594, 300), 0, 0, 0) && is(p.at(605, 300), 0, 0, 0), "a point of ten pixels");
}

void placing() {
    gx::State s = plain();
    scissor(s, 100, 100, 150, 140);
    quad(s, 50, 50, 300, 300, 0, {255, 0, 0});
    s = plain();
    s.scissor_offset[0] = 100, s.scissor_offset[1] = 50, scissor(s, 300, 150, 400, 250);
    quad(s, 0, 0, 640, 528, 0, {0, 255, 0});
    s = plain();
    s.viewport[0] = 400, s.viewport[1] = 300, s.viewport[2] = 160, s.viewport[3] = 132;  // the whole space in a quarter
    quad(s, 0, 0, 640, 264, 0, {0, 0, 255});
    s.viewport[1] = 500, s.viewport[3] = -132;  // upside down: from 500 up to 368
    s.viewport[0] = 100;
    quad(s, 0, 0, 640, 264, 0, {255, 255, 0});
    Shown p = finish();
    check(is(p.at(100, 100), 255, 0, 0) && is(p.at(149, 139), 255, 0, 0) && is(p.at(99, 120), 0, 0, 0) && is(p.at(150, 120), 0, 0, 0) && is(p.at(120, 140), 0, 0, 0), "the scissor");
    check(is(p.at(200, 100), 0, 255, 0) && is(p.at(299, 199), 0, 255, 0) && is(p.at(300, 150), 0, 0, 0) && is(p.at(199, 150), 0, 0, 0), "the scissor box's offset");
    check(is(p.at(401, 301), 0, 0, 255) && is(p.at(559, 365), 0, 0, 255) && is(p.at(480, 367), 0, 0, 0), "a viewport");
    check(is(p.at(180, 498), 255, 255, 0) && is(p.at(180, 435), 255, 255, 0) && is(p.at(180, 432), 0, 0, 0), "a viewport upside down");
    for (const uint8_t cull : {uint8_t(1), uint8_t(2), uint8_t(3)}) {
        s = plain(), s.cull = cull;
        const float x = 100.0f * cull;
        quad(s, x, 100, x + 50, 150, 0, {255, 255, 255});                                                          // clockwise: the front
        draw(s, gx::kQuads, {{x, 200, 0}, {x, 250, 0}, {x + 50, 250, 0}, {x + 50, 200, 0}});                        // the back
    }
    p = finish();
    check(is(p.at(120, 120), 0, 0, 0) && is(p.at(120, 220), 255, 255, 255) && is(p.at(220, 120), 255, 255, 255) && is(p.at(220, 220), 0, 0, 0) && is(p.at(320, 120), 0, 0, 0) &&
              is(p.at(320, 220), 0, 0, 0),
          "culling the front, the back, all");
}

void depth() {
    gx::State s = plain();
    with_depth(s);
    quad(s, 100, 100, 200, 200, 0.3f, {0, 255, 0});
    quad(s, 100, 100, 300, 200, 0.6f, {255, 0, 0});
    with_depth(s, false);
    quad(s, 300, 100, 400, 200, 0.2f, {0, 0, 255});  // (writes no depth)
    with_depth(s);
    quad(s, 350, 100, 450, 200, 0.6f, {255, 255, 0});
    s.z_func = 6;  // greater or equal
    quad(s, 100, 150, 150, 200, 0.5f, {255, 255, 255});
    Shown p = finish();
    check(is(p.at(120, 120), 0, 255, 0) && is(p.at(250, 120), 255, 0, 0), "the depth test keeps what is nearer");
    check(is(p.at(320, 120), 0, 0, 255) && is(p.at(370, 120), 255, 255, 0), "a draw without depth updates hides nothing");
    check(is(p.at(120, 170), 255, 255, 255) && is(p.at(170, 170), 0, 255, 0), "the depth compared the other way");
    // The alpha test's dropped pixels: with Z before texturing their depth is written, after it not.
    for (const bool before : {false, true}) {
        s = plain(), with_depth(s);
        s.z_comp_before_tex = before, s.alpha_comp0 = 4, s.alpha_ref0 = 128;
        quad(s, 100, 100, 200, 200, 0.2f, {0, 255, 0, 100}), quad(s, 300, 100, 400, 200, 0.2f, {0, 255, 0, 200});
        s = plain(), with_depth(s);
        quad(s, 0, 0, 640, 528, 0.5f, {255, 0, 0});
        p = finish();
        check(is(p.at(150, 150), before ? 0 : 255, 0, 0) && is(p.at(350, 150), 0, 255, 0) && is(p.at(500, 150), 255, 0, 0),
              std::string("a pixel the alpha test drops, Z ") + (before ? "before" : "after") + " texturing: " + rgb(p.at(150, 150)));
    }
    // Depth and colour stay from frame to frame where nothing clears them.
    s = plain(), with_depth(s);
    quad(s, 100, 100, 200, 200, 0.3f, {0, 255, 0});
    finish(false);
    quad(s, 100, 100, 300, 200, 0.6f, {255, 0, 0});
    p = finish();
    check(is(p.at(150, 150), 0, 255, 0) && is(p.at(250, 150), 255, 0, 0), "an EFB that isn't cleared keeps its colour and depth");
}

// Values GX has no name for: each ended the game. The draw goes on, and so does everything after it.
void odd_values() {
    std::vector<std::pair<std::string, std::function<void(gx::State&)>>> odd = {
        {"a blend mode", [](gx::State& s) { s.blend_type = 5; }},
        {"a TEV colour op", [](gx::State& s) { s.tev[0].color_op = 5; }},
        {"a TEV alpha op", [](gx::State& s) { s.tev[0].alpha_op = 5; }},
        {"a konst colour", [](gx::State& s) { s.tev[0].kcolor_sel = 9; }},
        {"a konst alpha", [](gx::State& s) { s.tev[0].kalpha_sel = 9; }},
        {"a TEV output", [](gx::State& s) { s.tev[0].color_out = 4; }},
        {"a Z texture op", [](gx::State& s) { s.ztex_op = 3; }},
        {"an indirect stage", [](gx::State& s) { s.tev[0].ind_stage = 9; }},
        {"a viewport of negative width", [](gx::State& s) { s.viewport[2] = -640; }},
        {"a texture coordinate's source", [](gx::State& s) { s.num_texgens = 1, s.texgen[0].src = 30; }},
        {"a texture coordinate's kind", [](gx::State& s) { s.num_texgens = 1, s.texgen[0].type = 15; }},
        {"a texture matrix", [](gx::State& s) { s.num_texgens = 1, s.texgen[0].mtx = 63; }},
    };
    float x = 0;
    for (const auto& [name, set] : odd) {
        gx::State s = plain();
        set(s);
        quad(s, x, 0, x + 40, 100, 0, {0, 255, 0});
        x += 50;
    }
    quad(plain(), 0, 200, 640, 300, 0, {200, 100, 50});
    const Shown p = finish();
    check(is(p.at(20, 250), 200, 100, 50) && is(p.at(600, 250), 200, 100, 50), "draws with values GX has no name for don't end the game, nor spoil the next one");
    x = 0;
    for (const auto& each : odd) {
        const bool drawn = each.first != "a viewport of negative width";
        check(is(p.at(int(x) + 20, 50), 0, drawn ? 255 : 0, 0), each.first + " GX has no name for: " + rgb(p.at(int(x) + 20, 50)));
        x += 50;
    }
}

void blending() {
    gx::State s = plain();
    quad(s, 0, 0, 640, 100, 0, {200, 100, 50});
    blend(s, 1, 4, 5);
    quad(s, 0, 0, 100, 100, 0, {0, 255, 255, 128});
    blend(s, 1, 1, 1);
    quad(s, 100, 0, 200, 100, 0, {100, 100, 100});
    blend(s, 3);
    quad(s, 200, 0, 300, 100, 0, {50, 150, 0});
    blend(s, 1, 2, 0);  // the destination's colour times the source
    quad(s, 300, 0, 400, 100, 0, {128, 128, 128});
    s = plain(), s.color_update = false;
    quad(s, 400, 0, 500, 100, 0, {255, 255, 255});
    Shown p = finish();
    check(is(p.at(50, 50), 100, 178, 153), "alpha blending: " + rgb(p.at(50, 50)));
    check(is(p.at(150, 50), 255, 200, 150), "additive blending: " + rgb(p.at(150, 50)));
    check(is(p.at(250, 50), 150, 0, 50), "subtraction: " + rgb(p.at(250, 50)));
    check(is(p.at(350, 50), 100, 50, 25), "the destination's colour as a factor: " + rgb(p.at(350, 50)));
    check(is(p.at(450, 50), 200, 100, 50), "no colour updates");
    // The EFB's alpha as a factor: GX_PF_RGBA6_Z24 keeps it, GX_PF_RGB8_Z24 reads it as 255. GXSetDstAlpha.
    for (const uint8_t format : {uint8_t(0), uint8_t(1)}) {
        s = plain(), s.pixel_fmt = format;
        quad(s, 0, 0, 100, 100, 0, {0, 0, 0, 64});
        s.dst_alpha_enable = true, s.dst_alpha = 200;
        quad(s, 100, 0, 200, 100, 0, {0, 0, 0, 64});
        blend(s, 1, 4, 5);
        quad(s, 200, 0, 300, 100, 0, {0, 0, 0, 64});
        s.dst_alpha_enable = false, blend(s, 1, 6, 0);
        quad(s, 0, 0, 300, 50, 0, {255, 255, 255});
        p = finish();
        const int a = format ? 64 : 255, b = format ? 200 : 255;
        check(is(p.at(50, 20), a, a, a) && is(p.at(150, 20), b, b, b) && is(p.at(250, 20), b, b, b),
              "the EFB's alpha, pixel format " + std::to_string(format) + ": " + rgb(p.at(50, 20)) + " | " + rgb(p.at(150, 20)) + " | " + rgb(p.at(250, 20)));
    }
    // The constant with each kind of blending, over a depth: written where the draw is seen, there alone.
    struct Kind {
        uint8_t type, src, dst;
        const char* name;
        int colour;
    };
    constexpr Kind kinds[] = {{0, 1, 0, "no blending", 100}, {1, 1, 1, "added", 150}, {1, 4, 5, "by the source's alpha", 63}, {1, 4, 7, "by both alphas", 45}, {3, 0, 0, "subtracted", 0}};
    for (const Kind& c : kinds) {
        s = plain(), s.pixel_fmt = 1, with_depth(s);
        quad(s, 0, 0, 200, 100, 0.5f, {50, 50, 50, 150}), quad(s, 100, 0, 200, 100, 0.1f, {50, 50, 50, 150});
        blend(s, c.type, c.src, c.dst), s.dst_alpha_enable = true, s.dst_alpha = 90;
        quad(s, 0, 0, 200, 100, 0.3f, {100, 100, 100, 64}), quad(s, 0, 50, 200, 100, 0.2f, {0, 0, 0, 0});
        copy_texture(s, kCopies, 0, 0, 200, 40, 0x27);
        paste(kCopies, 200, 40, gx::kTexI8, 0, 200);
        p = finish();
        check(is(p.at(50, 20), c.colour, c.colour, c.colour) && is(p.at(150, 20), 50, 50, 50) && is(p.at(50, 220), 90, 90, 90) && is(p.at(150, 220), 150, 150, 150),
              std::string("a constant alpha, ") + c.name + ": " + rgb(p.at(50, 20)) + " | " + rgb(p.at(50, 220)) + " | " + rgb(p.at(150, 220)));
    }
    // Draws alike become one, others not: the order stays.
    s = plain(), blend(s, 1, 1, 1);
    for (int i = 0; i < 10; ++i) quad(s, 100, 100, 200, 200, 0, {20, 0, 0});
    blend(s, 0);
    quad(s, 150, 100, 200, 200, 0, {0, 0, 200});
    blend(s, 1, 1, 1);
    for (int i = 0; i < 5; ++i) quad(s, 100, 100, 200, 200, 0, {0, 30, 0});
    p = finish();
    check(is(p.at(120, 150), 200, 150, 0) && is(p.at(180, 150), 0, 150, 200), "draws in their order: " + rgb(p.at(120, 150)) + " | " + rgb(p.at(180, 150)));
    if (gx::has_logic_ops()) {
        s = plain();
        quad(s, 0, 0, 100, 100, 0, {0xF0, 0x0F, 0xFF});
        s.blend_type = 2, s.logic_op = 6;
        quad(s, 0, 0, 100, 100, 0, {0x3C, 0x3C, 0x3C});
        p = finish();
        check(is(p.at(50, 50), 0xCC, 0x33, 0xC3, 0), "a logic op (XOR): " + rgb(p.at(50, 50)));
    }
}

// Each logic op on zeros and ones: the GPU's own, and the blending that stands in for them where it has none (they
// stopped the game there).
void logic_ops() {
    const bool own = gx::has_logic_ops();
    for (int op = 0; op < 16; ++op)
        for (int c = 0; c < 4; ++c) {
            const uint8_t s = c & 1 ? 255 : 0, d = c & 2 ? 255 : 0;
            const float x = 40.0f * float(op), y = 40.0f * float(c);
            gx::State st = plain();
            quad(st, x, y, x + 40, y + 40, 0, {d, d, d});
            st.blend_type = 2, st.logic_op = uint8_t(op);
            quad(st, x, y, x + 40, y + 40, 0, {s, s, s});
        }
    const Shown p = finish();
    std::string wrong;
    for (int op = 0; op < 16; ++op)
        for (int c = 0; c < 4; ++c) {
            const bool s = c & 1, d = c & 2;
            const bool out[16] = {false, s && d, s && !d, s, !s && d, d, s != d, s || d, !(s || d), s == d, !d, s || !d, !s, !s || d, !(s && d), true};
            if (!own && ((op == 11 && !s && !d) || (op == 14 && s && !d))) continue;  // (blending can't)
            const int to = out[op] ? 255 : 0;
            if (!is(p.at(40 * op + 20, 40 * c + 20), to, to, to)) wrong += " " + std::to_string(op) + "/" + std::to_string(c);
        }
    check(wrong.empty(), std::string("the logic ops, ") + (own ? "the GPU's own" : "by blending") + (wrong.empty() ? "" : ": wrong:" + wrong));
}

void tev() {
    gx::State s = plain();
    s.kcolor[0] = {40, 80, 120, 160}, s.tev[0].kcolor_sel = 12, s.tev[0].kalpha_sel = 28;
    s.tev[0].color_in[3] = 14;
    quad(s, 0, 0, 100, 100, 0, {255, 255, 255});
    s.tev[0].color_in[0] = 14, s.tev[0].color_in[3] = 10;  // the raster colour and the constant added, then doubled
    s.tev[0].color_scale = 1;
    quad(s, 100, 0, 200, 100, 0, {10, 20, 30});
    // Two stages: the constant into a register, then the raster colour less it.
    s = plain(), s.num_tev_stages = 2, s.tev[1] = s.tev[0];
    s.tev_color[1] = {50, 60, 70, 255};
    s.tev[0].color_in[3] = 2, s.tev[0].color_out = 2;
    s.tev[1].color_in[0] = 4, s.tev[1].color_op = 1;
    quad(s, 200, 0, 300, 100, 0, {200, 50, 100});
    // Red and blue exchanged by a swap table.
    s = plain(), s.swap_table[1] = {2, 1, 0, 3}, s.tev[0].ras_swap = 1;
    quad(s, 300, 0, 400, 100, 0, {200, 50, 100});
    // Linear fog, orthographic: half way.
    s = plain(), s.fog_type = 10, s.fog_regs[0] = 0;
    const auto f = gx::fog_registers(10, 0, 1, 0, 1);
    std::copy(f.begin(), f.end(), s.fog_regs), s.fog_color = {255, 0, 0, 0};
    quad(s, 400, 0, 500, 100, 0.5f, {0, 255, 0});
    // The alpha test: between two values.
    s = plain(), s.alpha_comp0 = 4, s.alpha_ref0 = 50, s.alpha_op = 0, s.alpha_comp1 = 1, s.alpha_ref1 = 100;
    quad(s, 500, 0, 520, 100, 0, {255, 255, 255, 50}), quad(s, 520, 0, 540, 100, 0, {255, 255, 255, 75}), quad(s, 540, 0, 560, 100, 0, {255, 255, 255, 100});
    // A light straight on: the ambient and the light on a white material.
    s = plain(), s.desc[gx::kNrm] = gx::kDirect, s.has_nrm = true, s.fmt[0][gx::kNrm] = {0, gx::kF32, 0};
    s.chan[0] = {true, 0, 0, 2, 2, 1}, s.amb[0] = {64, 0, 0, 255}, s.mat[0] = {255, 255, 255, 255};
    s.lights[0].loaded = true, s.lights[0].pos[2] = 1e7f, s.lights[0].color = {100, 50, 0, 255};
    quad(s, 0, 200, 100, 300, 0, {1, 2, 3});
    const Shown p = finish();
    check(is(p.at(50, 50), 40, 80, 120), "a constant colour: " + rgb(p.at(50, 50)));
    check(is(p.at(150, 50), 100, 200, 255), "added, doubled, limited: " + rgb(p.at(150, 50)));
    check(is(p.at(250, 50), 150, 0, 30), "two stages: " + rgb(p.at(250, 50)));
    check(is(p.at(350, 50), 100, 50, 200), "a swap table: " + rgb(p.at(350, 50)));
    check(is(p.at(450, 50), 128, 127, 0, 3), "fog half way: " + rgb(p.at(450, 50)));
    check(is(p.at(510, 50), 0, 0, 0) && is(p.at(530, 50), 255, 255, 255) && is(p.at(550, 50), 0, 0, 0), "the alpha test, two compares");
    check(is(p.at(50, 250), 164, 50, 0, 2), "a light and the ambient: " + rgb(p.at(50, 250)));
}

void rgba8_tile(uint32_t at, const std::array<C, 16>& texels) {
    uint8_t* p = rt::g_mem + at;
    for (size_t i = 0; i < 16; ++i) p[2 * i] = texels[i].a, p[2 * i + 1] = texels[i].r, p[32 + 2 * i] = texels[i].g, p[33 + 2 * i] = texels[i].b;
    rt::note_guest_write(at, 64);
}

// State with something missing (each stopped the game): the draw goes on as the console's does.
void missing_state() {
    const C c{200, 100, 50};
    std::array<C, 16> t{};
    t.fill({10, 200, 90});
    rgba8_tile(kTexels + 0x900, t);
    float x = 0;
    const auto next = [&](const gx::State& s) { quad(s, x, 0, x + 40, 40, 0, c), x += 40; };
    gx::State s = plain();
    with_texture(s, kTexels + 0x900, 4, 4, gx::kTexRgba8, 0, true);
    s.tex[0].loaded = false;
    next(s);  // 0: a map with nothing loaded
    s.tex_scale_manual[0] = true, s.tex_scale_s[0] = s.tex_scale_t[0] = 4;
    next(s);  // 1: and a coordinate scaled by hand
    s = plain();
    with_texture(s, 0x100, 4, 4, gx::kTexRgba8, 0, true);
    next(s);  // 2: a texture outside memory
    s.tex[0].image = 0x817FFFF0u, s.tex[0].width = s.tex[0].height = 64;
    next(s);  // 3: one that runs out of it
    s = plain();
    with_texture(s, kTexels + 0x900, 4, 4, gx::kTexC8, 0, true);
    s.tex[0].tlut = 3;
    next(s);  // 4: a palette never loaded
    s.tlut[3].loaded = true, s.tlut[3].data = 0x100, s.tlut[3].entries = 256;
    next(s);  // 5: one outside memory
    s = plain();
    with_texture(s, kTexels + 0x900, 4, 4, gx::kTexRgba8);
    s.tev[0].ind_mtx = 1, s.tev[0].ind_alpha = 1;
    next(s);  // 6: an indirect stage that is off
    s.num_ind_stages = 1, s.ind[0].coord = 0xFF, s.ind[0].map = 0xFF;
    next(s);  // 7: on, without a map or a coordinate
    s.ind[0].coord = 5, s.ind[0].map = 5;
    next(s);  // 8: a map with nothing loaded, a coordinate that isn't generated
    s.tev[0].ind_add_prev = true;
    next(s);  // 9: adding to a stage before the first
    // 10: colours from outside memory: zeros.
    quad(plain(), 400, 0, 440, 40, 0, {255, 255, 255});
    s = plain();
    s.desc[gx::kClr0] = gx::kIndex8, s.arrays[gx::kClr0].base = 0x81800000u, s.arrays[gx::kClr0].stride = 4;
    gx::Draw d;
    d.primitive = gx::kQuads, d.count = 4, d.vertex_size = 13;
    for (const auto& [px, py] : {std::pair{400.0f, 0.0f}, {440.0f, 0.0f}, {440.0f, 40.0f}, {400.0f, 40.0f}})
        put(d.vertices, px), put(d.vertices, py), put(d.vertices, 0), d.vertices.push_back(9);
    gx::sink().draw(s, d);
    quad(plain(), 440, 0, 480, 40, 0, c);  // 11: and a draw like any other after them
    const Shown p = finish();
    static const char* const kCases[12] = {"a map with nothing loaded", "one with its coordinate scaled by hand", "a texture outside memory", "a texture past memory's end",
                                           "a palette never loaded", "a palette outside memory", "an indirect stage that is off", "an indirect stage without a map",
                                           "an indirect stage whose map has nothing loaded", "adding to a stage before the first", "colours outside memory", "a draw after them"};
    for (int i = 0; i < 12; ++i) {
        const C to = i == 10 ? C{0, 0, 0} : i >= 6 && i <= 9 ? t[0] : c;
        const uint8_t* const at = p.at(40 * i + 20, 20);
        check(is(at, to.r, to.g, to.b), std::string("drawn all the same, ") + kCases[i] + ": " + rgb(at));
    }
}
void textures() {
    std::array<C, 16> t{};
    for (size_t i = 0; i < 16; ++i) t[i] = {uint8_t(16 * i), uint8_t(255 - 16 * i), uint8_t(i % 2 ? 255 : 0), uint8_t(i < 8 ? 255 : 128)};
    rgba8_tile(kTexels, t);
    gx::State s = plain();
    with_texture(s, kTexels, 4, 4, gx::kTexRgba8);
    quad(s, 0, 0, 40, 40, 0, {255, 255, 255});
    with_texture(s, kTexels, 4, 4, gx::kTexRgba8, 1 | 2 << 2);  // repeated across, mirrored down
    quad(s, 100, 0, 180, 80, 0, {255, 255, 255}, 2, 2);
    with_texture(s, kTexels, 4, 4, gx::kTexRgba8, 0, true);
    quad(s, 200, 0, 240, 40, 0, {128, 64, 255});
    // An indexed one, twice with two palettes.
    uint8_t* c4 = rt::g_mem + kTexels + 0x100;
    for (int i = 0; i < 32; ++i) c4[i] = 0x01;
    uint8_t* pal = rt::g_mem + kTexels + 0x200;
    const uint8_t two[2][4] = {{0xF8, 0x00, 0x07, 0xE0}, {0x00, 0x1F, 0xFF, 0xFF}};  // RGB565: red, green; blue, white
    for (int i = 0; i < 2; ++i) {
        std::memcpy(pal + 0x40 * i, two[i], 4);
        with_texture(s, kTexels + 0x100, 8, 8, gx::kTexC4);
        s.tex[0].tlut = 0, s.tlut[0] = {}, s.tlut[0].loaded = true, s.tlut[0].data = kTexels + 0x200 + 0x40 * uint32_t(i), s.tlut[0].format = 1, s.tlut[0].entries = 16;
        quad(s, 300.0f + 100.0f * float(i), 0, 380.0f + 100.0f * float(i), 80, 0, {255, 255, 255});
    }
    Shown p = finish();
    bool nearest = true, wrapped = true;
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) nearest = nearest && is(p.at(10 * x + 5, 10 * y + 5), t[size_t(4 * y + x)].r, t[size_t(4 * y + x)].g, t[size_t(4 * y + x)].b, 0);
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) {
            const C c = t[size_t(4 * (y < 4 ? y : 7 - y) + x % 4)];
            wrapped = wrapped && is(p.at(100 + 10 * x + 5, 10 * y + 5), c.r, c.g, c.b, 0);
        }
    check(nearest, "a texture's texels in their places");
    check(wrapped, "repeated across, mirrored down");
    check(is(p.at(235, 35), 240 * 128 / 255, 15 * 64 / 255, 255, 2), "a texture times the vertices' colour: " + rgb(p.at(235, 35)));
    check(is(p.at(305, 5), 255, 0, 0) && is(p.at(315, 5), 0, 255, 0) && is(p.at(405, 5), 0, 0, 255) && is(p.at(415, 5), 255, 255, 255), "an indexed texture with two palettes");
    // Rewritten and flushed: the new texels.
    for (C& c : t) c = {9, 99, 199, 255};
    rgba8_tile(kTexels, t);
    s = plain(), with_texture(s, kTexels, 4, 4, gx::kTexRgba8);
    quad(s, 0, 0, 40, 40, 0, {255, 255, 255});
    p = finish();
    check(is(p.at(20, 20), 9, 99, 199, 0), "a texture written again: " + rgb(p.at(20, 20)));
}

void copies() {
    gx::State s = plain();
    s.pixel_fmt = 1;  // (with alpha)
    quad(s, 0, 0, 64, 32, 0, {100, 150, 200, 77}), quad(s, 64, 0, 128, 32, 0, {200, 100, 50, 255});
    struct Case {
        uint32_t format, read;
        int left[3];
        const char* name;
    };
    constexpr Case cases[] = {
        {gx::kTexRgba8, gx::kTexRgba8, {100, 150, 200}, "RGBA8"}, {gx::kTexRgb565, gx::kTexRgb565, {99, 150, 206}, "RGB565"}, {gx::kTexI8, gx::kTexI8, {137, 137, 137}, "I8"},
        {0x28, gx::kTexI8, {100, 100, 100}, "R8"},                {0x29, gx::kTexI8, {150, 150, 150}, "G8"},                  {0x2A, gx::kTexI8, {200, 200, 200}, "B8"},
        {0x27, gx::kTexI8, {77, 77, 77}, "A8"},                   {0x2B, gx::kTexIA8, {150, 150, 150}, "RG8"},
    };
    uint32_t n = 0;
    for (const Case& c : cases) copy_texture(s, kCopies + 0x10000 * n++, 0, 0, 128, 32, c.format);
    n = 0;
    for (const Case& c : cases) paste(kCopies + 0x10000 * n, 128, 32, c.read, float(128 * (n % 4)), float(100 + 50 * (n / 4))), ++n;
    Shown p = finish();
    n = 0;
    for (const Case& c : cases) {
        const uint8_t* q = p.at(int(128 * (n % 4)) + 30, int(100 + 50 * (n / 4)) + 16);
        check(is(q, c.left[0], c.left[1], c.left[2]), std::string("a copy in ") + c.name + ": " + rgb(q)), ++n;
    }
    // Without alpha in the EFB a copy's alpha is 255.
    s = plain();
    quad(s, 0, 0, 64, 32, 0, {100, 150, 200, 77});
    copy_texture(s, kCopies, 0, 0, 64, 32, 0x27);
    paste(kCopies, 64, 32, gx::kTexI8, 200, 200);
    // The depth's copies: 0.3 of 24 bits is 4CCCCD.
    s = plain(), with_depth(s);
    quad(s, 0, 50, 64, 82, 0.3f, {1, 1, 1});
    copy_texture(s, kCopies + 0x10000, 0, 50, 64, 32, gx::kTexZ24X8), copy_texture(s, kCopies + 0x20000, 0, 50, 64, 32, gx::kTexZ8);
    copy_texture(s, kCopies + 0x30000, 0, 50, 64, 32, gx::kTexZ16), copy_texture(s, kCopies + 0x40000, 0, 50, 128, 32, gx::kTexZ8);
    paste(kCopies + 0x10000, 64, 32, gx::kTexZ24X8, 300, 200), paste(kCopies + 0x20000, 64, 32, gx::kTexZ8, 400, 200);
    paste(kCopies + 0x30000, 64, 32, gx::kTexZ16, 500, 200), paste(kCopies + 0x40000, 128, 32, gx::kTexZ8, 300, 300);
    // One narrower than the picture is, then the same place with another size.
    quad(plain(), 0, 400, 16, 416, 0, {255, 0, 0});
    copy_texture(plain(), kCopies + 0x50000, 0, 400, 16, 16, gx::kTexRgb565);
    paste(kCopies + 0x50000, 16, 16, gx::kTexRgb565, 100, 400);
    quad(plain(), 0, 400, 32, 432, 0, {0, 255, 0});
    copy_texture(plain(), kCopies + 0x50000, 0, 400, 32, 32, gx::kTexRgb565);
    paste(kCopies + 0x50000, 32, 32, gx::kTexRgb565, 200, 400);
    p = finish();
    check(is(p.at(230, 216), 255, 255, 255), "an EFB without alpha copies it as 255");
    check(is(p.at(330, 216), 0x4C, 0xCC, 0xCD), "the depth as Z24X8: " + rgb(p.at(330, 216)));
    check(is(p.at(430, 216), 0x4C, 0x4C, 0x4C) && is(p.at(530, 216), 0xCC, 0xCC, 0xCC), "the depth as Z8 and Z16");
    check(is(p.at(330, 316), 0x4C, 0x4C, 0x4C) && is(p.at(400, 316), 255, 255, 255), "beside the draw the depth is the far plane's: " + rgb(p.at(400, 316)));
    check(is(p.at(108, 408), 255, 0, 0) && is(p.at(224, 424), 0, 255, 0), "copies of two sizes to one place in one frame");
    if (gx::internal_scale() == 1) {  // (above it the box is finer than the console's pixels)
        for (int x = 0; x < 64; x += 2) quad(plain(), float(x), 0, float(x + 1), 64, 0, {255, 255, 255});
        copy_texture(plain(), kCopies, 0, 0, 64, 64, gx::kTexRgba8, false, true);
        paste(kCopies, 32, 32, gx::kTexRgba8, 200, 200);
        p = finish();
        check(is(p.at(210, 210), 128, 128, 128) && is(p.at(211, 210), 128, 128, 128), "a halving copy averages: " + rgb(p.at(210, 210)));
    }
    // A texture copy that clears, the alpha alone, the colour alone, all; what it doesn't cover stays.
    s = plain(), s.pixel_fmt = 1, s.clear_color = {10, 20, 30, 40};
    quad(s, 0, 0, 640, 528, 0, {200, 100, 50, 150});
    copy_texture(s, kCopies, 0, 0, 64, 64, gx::kTexRgba8, true);
    s.color_update = false;
    copy_texture(s, kCopies, 100, 0, 64, 64, gx::kTexRgba8, true);
    s.color_update = true, s.alpha_update = false;
    copy_texture(s, kCopies, 200, 0, 64, 64, gx::kTexRgba8, true);
    s.alpha_update = true;
    copy_texture(s, kCopies, 0, 0, 320, 64, 0x27);
    paste(kCopies, 320, 64, gx::kTexI8, 0, 200);
    p = finish();
    check(is(p.at(32, 32), 10, 20, 30) && is(p.at(132, 32), 200, 100, 50) && is(p.at(232, 32), 10, 20, 30) && is(p.at(80, 32), 200, 100, 50) && is(p.at(32, 70), 200, 100, 50),
          "copies' clears: the colour where they are");
    check(is(p.at(32, 232), 40, 40, 40) && is(p.at(132, 232), 40, 40, 40) && is(p.at(232, 232), 150, 150, 150) && is(p.at(80, 232), 150, 150, 150),
          "copies' clears: the alpha: " + rgb(p.at(32, 232)) + " | " + rgb(p.at(132, 232)) + " | " + rgb(p.at(232, 232)));
}

void displays() {
    // The copy filter on an edge, the gamma, the vertical scale.
    quad(plain(), 0, 200, 640, 528, 0, {255, 255, 255});
    gx::State s = plain();
    s.vfilter_enable = true;
    const uint8_t taps[7] = {8, 8, 10, 12, 10, 8, 8};
    std::copy_n(taps, 7, s.vfilter);
    gx::sink().copy_display(s, kXfb, true);
    Shown p = shown();
    const int edge = 200 * int(p.scale);
    check(is(p.raw(50, edge - 2), 0, 0, 0) && is(p.raw(50, edge - 1), 64, 64, 64) && is(p.raw(50, edge), 191, 191, 191) && is(p.raw(50, edge + 1), 255, 255, 255),
          "the copy filter on an edge: " + rgb(p.raw(50, edge - 1)) + " | " + rgb(p.raw(50, edge)));
    quad(plain(), 0, 0, 640, 528, 0, {64, 128, 255});
    s = plain(), s.gamma = 2;
    gx::sink().copy_display(s, kXfb, true);
    p = shown();
    check(is(p.at(50, 50), 136, 186, 255), "the display copy's gamma: " + rgb(p.at(50, 50)));
    quad(plain(), 0, 0, 640, 132, 0, {255, 0, 0}), quad(plain(), 0, 132, 640, 264, 0, {0, 255, 0});
    s = plain(), s.disp_src[3] = 264, s.disp_yscale = 128;
    gx::sink().copy_display(s, kXfb, true);
    p = shown();
    check(p.p.height == 527 * p.scale && is(p.at(50, 260), 255, 0, 0) && is(p.at(50, 267), 0, 255, 0), "a display copy twice as high: " + std::to_string(p.p.height));
    // The frame buffer VI scans is the one shown; black; and back.
    quad(plain(), 0, 0, 640, 528, 0, {255, 0, 0});
    gx::sink().copy_display(plain(), kXfb, true);
    quad(plain(), 0, 0, 640, 528, 0, {0, 255, 0});
    gx::sink().copy_display(plain(), kXfb2, true);
    p = shown(kXfb);
    check(is(p.at(50, 50), 255, 0, 0), "the frame buffer VI scans is shown");
    p = shown(kXfb2);
    check(is(p.at(50, 50), 0, 255, 0), "and the other after it");
    p = shown(kXfb2, true);
    check(is(p.at(50, 50), 0, 0, 0), "a blanked screen is black");
    p = shown(kXfb2);
    check(is(p.at(50, 50), 0, 255, 0), "and the picture comes back");
    finish();
}

// Clears and what follows them: nothing between, copies of what was cleared, draws that reach past them, a frame between.
void clears() {
    clear_of(0, 0, 640, 528, {255, 0, 0}, 0x800000), clear_of(0, 100, 640, 200, {0, 255, 0}), clear_of(100, 150, 50, 50, {0, 0, 255});
    Shown p = finish(false);
    check(is(p.at(50, 50), 255, 0, 0) && is(p.at(50, 150), 0, 255, 0) && is(p.at(120, 170), 0, 0, 255) && is(p.at(50, 350), 255, 0, 0), "clears of different parts, nothing drawn");
    gx::State s = plain();
    with_depth(s);
    quad(s, 300, 0, 400, 528, 0.75f, {255, 255, 255});  // (the first clear's depth is half way: hidden but where the second was)
    p = finish();
    check(is(p.at(350, 50), 255, 0, 0) && is(p.at(350, 150), 255, 255, 255) && is(p.at(350, 400), 255, 0, 0), "and their depths, a frame later");
    clear_of(0, 0, 640, 528, {50, 60, 70}, 0x400000);
    copy_texture(plain(), kCopies, 0, 0, 64, 32, gx::kTexRgba8), copy_texture(plain(), kCopies + 0x10000, 0, 0, 64, 32, gx::kTexZ8);
    clear_of(0, 0, 640, 528, {0, 0, 0});
    paste(kCopies, 64, 32, gx::kTexRgba8, 100, 100), paste(kCopies + 0x10000, 64, 32, gx::kTexZ8, 200, 100);
    p = finish();
    check(is(p.at(130, 116), 50, 60, 70) && is(p.at(230, 116), 64, 64, 64) && is(p.at(300, 300), 0, 0, 0), "copies of a cleared EFB: " + rgb(p.at(130, 116)) + " | " + rgb(p.at(230, 116)));
    // A clear of the picture's part, a small draw in it, then one over everything.
    quad(plain(), 0, 0, 640, 528, 0, {9, 9, 9});
    clear_of(0, 0, 608, 448, {255, 0, 0});
    s = plain(), scissor(s, 100, 100, 200, 200);
    quad(s, 0, 0, 640, 528, 0, {0, 255, 0});
    s = plain(), blend(s, 1, 1, 1);
    quad(s, 0, 0, 640, 528, 0, {0, 0, 100});
    p = finish();
    check(is(p.at(50, 50), 255, 0, 100) && is(p.at(150, 150), 0, 255, 100) && is(p.at(620, 50), 9, 9, 109) && is(p.at(50, 500), 9, 9, 109),
          "a clear of a part, a small draw, one over everything: " + rgb(p.at(50, 50)) + " | " + rgb(p.at(150, 150)) + " | " + rgb(p.at(620, 50)));
    // The colour alone and the alpha alone, over a clear with nothing drawn between.
    s = plain(), s.pixel_fmt = 1, s.clear_color = {1, 2, 3, 200};
    gx::sink().copy_display(s, kXfb2, true);
    s.clear_color = {100, 110, 120, 7}, s.alpha_update = false, s.disp_src[2] = 320;
    gx::sink().copy_display(s, kXfb2, true);
    s.alpha_update = true, s.color_update = false, s.disp_src[2] = 160;
    gx::sink().copy_display(s, kXfb2, true);
    copy_texture(s, kCopies, 0, 0, 640, 32, 0x27);
    paste(kCopies, 640, 32, gx::kTexI8, 0, 300);
    p = finish();
    check(is(p.at(80, 50), 100, 110, 120) && is(p.at(240, 50), 100, 110, 120) && is(p.at(500, 50), 1, 2, 3) && is(p.at(80, 310), 7, 7, 7) && is(p.at(240, 310), 200, 200, 200) &&
              is(p.at(500, 310), 200, 200, 200),
          "clears of the colour or the alpha over a whole one");
    // Draws into two parts far from each other: the rest stays.
    quad(plain(), 0, 0, 640, 528, 0, {40, 40, 40});
    copy_texture(plain(), kCopies, 0, 0, 16, 16, gx::kTexRgba8);
    s = plain(), scissor(s, 0, 0, 20, 20);
    quad(s, 0, 0, 640, 528, 0, {255, 0, 0});
    scissor(s, 600, 500, 640, 528);
    quad(s, 0, 0, 640, 528, 0, {0, 255, 0});
    p = finish();
    check(is(p.at(10, 10), 255, 0, 0) && is(p.at(620, 510), 0, 255, 0) && is(p.at(300, 300), 40, 40, 40) && is(p.at(20, 20), 40, 40, 40), "two small draws far apart leave the rest");
}

// What the passes are for: a frame over a cleared EFB is one, reads nothing back and covers only what was cleared.
void passes() {
    const uint64_t k = gx::internal_scale();
    const auto frame = [](uint32_t height, bool past) {
        gx::State s = plain();
        s.disp_src[3] = uint16_t(height), scissor(s, 0, 0, 640, height);
        quad(s, 0, 0, 640, 528, 0, {0, 0, 200});
        scissor(s, 100, 100, 200, 200);
        quad(s, 0, 0, 640, 528, 0, {0, 200, 0});
        if (past) scissor(s, 0, 0, 640, 528), quad(s, 300, 0, 310, 528, 0, {200, 0, 0});
        gx::sink().copy_display(s, kXfb, true);
        return shown();
    };
    finish(), frame(456, false);
    const gx::EfbTraffic a = gx::efb_traffic();
    Shown p = frame(456, false);
    const gx::EfbTraffic b = gx::efb_traffic();
    const uint64_t one = 640 * 456 * 4 * k * k, whole = 640 * 528 * 4 * k * k;
    const auto said = [](const gx::EfbTraffic& from, const gx::EfbTraffic& to) {
        return std::to_string(to.passes - from.passes) + " passes, " + std::to_string(to.read - from.read) + " bytes read, " + std::to_string(to.written - from.written) + " written";
    };
    const char* mode = std::getenv("QILIN_EFB_PASSES");
    const bool planned = !mode || std::strcmp(mode, "whole") != 0;
    check(is(p.at(50, 50), 0, 0, 200) && is(p.at(150, 150), 0, 200, 0) && (!planned || (b.passes - a.passes == 1 && b.read == a.read && b.written - a.written == one)),
          "a frame over a cleared EFB: " + said(a, b));
    frame(456, true);
    const gx::EfbTraffic c = gx::efb_traffic();
    check(!planned || (c.passes - b.passes == 1 && c.read - b.read == 2 * whole && c.written - b.written == 2 * whole), "one with a draw past what was cleared: " + said(b, c));
    p = finish();
    check(is(p.at(305, 500), 200, 0, 0) && is(p.at(305, 400), 0, 0, 0) && is(p.at(290, 500), 0, 0, 0), "and that draw is there, below the frame's picture");
    // The depth is written back where something may read it later: drawn, and not cleared by the copy.
    for (const bool draws : {true, false}) {
        gx::State s = plain();
        with_depth(s, draws);
        const gx::EfbTraffic d = gx::efb_traffic();
        quad(s, 100, 100, 200, 200, 0.3f, {0, 255, 0});
        finish(false);
        const gx::EfbTraffic e = gx::efb_traffic();
        s = plain(), with_depth(s), scissor(s, 100, 100, 300, 200);
        quad(s, 100, 100, 300, 200, 0.6f, {255, 0, 0});
        const Shown q = finish(false);
        const gx::EfbTraffic f = gx::efb_traffic();
        scissor(s, 0, 0, 640, 528), quad(s, 400, 100, 500, 200, 0.6f, {0, 0, 255});
        gx::State only_a_part = plain();
        only_a_part.disp_src[3] = 150;
        gx::sink().copy_display(only_a_part, kXfb, true);  // (its clear leaves the lines below)
        quad(s, 400, 100, 500, 200, 0.7f, {255, 255, 0});
        const Shown last = finish();
        // (the first of each has the clear before it still to store)
        check(!planned || (e.written - d.written == 2 * whole && f.written - e.written == 2 * 200 * 100 * 4 * k * k), "the depth stored where it is read later: " + said(d, e) + "; " + said(e, f));
        check(is(q.at(150, 150), draws ? 0 : 255, draws ? 255 : 0, 0) && is(q.at(250, 150), 255, 0, 0), "and it is there");
        check(is(last.at(450, 120), 255, 255, 0) && is(last.at(450, 180), 0, 0, 255), "also below a copy that clears a part");
    }
    {
        gx::State s = plain();
        with_depth(s, false);
        quad(s, 0, 0, 640, 528, 0, {9, 9, 9});
        finish(false);
        const gx::EfbTraffic d = gx::efb_traffic();
        scissor(s, 100, 100, 200, 200), quad(s, 100, 100, 200, 200, 0.3f, {0, 255, 0});
        finish(false);
        const gx::EfbTraffic e = gx::efb_traffic();
        check(!planned || e.written - d.written == 100 * 100 * 4 * k * k, "a depth only read isn't stored: " + said(d, e));
        finish();
    }
    // A texture written again between two draws of it; and another one new meanwhile, for which the pass isn't cut.
    {
        std::array<C, 16> t{};
        gx::State s = plain();
        const gx::EfbTraffic d = gx::efb_traffic();
        for (int i = 0; i < 3; ++i) {
            t.fill(i == 0 ? C{255, 0, 0} : i == 1 ? C{0, 255, 0} : C{0, 0, 255});
            const uint32_t at = i == 2 ? kTexels + 0x400 : kTexels;
            rgba8_tile(at, t);
            with_texture(s, at, 4, 4, gx::kTexRgba8);
            quad(s, 100.0f * float(i), 0, 100.0f * float(i) + 50, 50, 0, {255, 255, 255});
        }
        const Shown q = finish();
        const gx::EfbTraffic e = gx::efb_traffic();
        check(is(q.at(25, 25), 255, 0, 0) && is(q.at(125, 25), 0, 255, 0) && is(q.at(225, 25), 0, 0, 255) && (!planned || e.passes - d.passes <= 2),
              "a texture written again between its draws: " + said(d, e));
    }
}

// More vertices in a frame than the ring holds (its buffers grow), every quad in its place.
void many() {
    gx::State s = plain();
    std::vector<V> vs;
    for (int y = 0; y < 120; ++y)
        for (int x = 0; x < 128; ++x) {
            const float l = float(4 * x), t = float(4 * y);
            const uint8_t r = uint8_t(2 * x), g = uint8_t(2 * y);
            for (const auto& [dx, dy] : {std::pair{0.0f, 0.0f}, {4.0f, 0.0f}, {4.0f, 4.0f}, {0.0f, 4.0f}}) vs.push_back({l + dx, t + dy, 0, r, g, 0});
        }
    for (int i = 0; i < 4; ++i) draw(s, gx::kQuads, vs), s.fog_color.r = uint8_t(i + 1), s.cull = uint8_t(i % 2 ? 2 : 0);
    const Shown p = finish();
    int wrong = 0;
    for (int y = 0; y < 120; ++y)
        for (int x = 0; x < 128; ++x) wrong += !is(p.at(4 * x + 2, 4 * y + 2), 2 * x, 2 * y, 0, 0);
    check(wrong == 0, "61,440 quads in a frame: " + std::to_string(wrong) + " in the wrong place or colour");
}

// The graphics device lost, as a driver that stopped leaves it: the game parks, everything is made again, and the
// picture is the one it was: textures, and a copy of the EFB made once, long before.
void lost_device() {
    constexpr uint32_t kStill = kCopies + 0x200000;
    std::array<C, 16> t{};
    t.fill({10, 200, 90});
    rgba8_tile(kTexels + 0x800, t);
    quad(plain(), 0, 0, 64, 32, 0, {100, 150, 200}), quad(plain(), 64, 0, 128, 32, 0, {200, 100, 50});
    copy_texture(plain(), kStill, 0, 0, 128, 32, gx::kTexRgba8);
    finish();
    const auto frame = [&] {
        gx::State s = plain();
        quad(s, 0, 0, 640, 528, 0.5f, {30, 40, 50});
        with_texture(s, kTexels + 0x800, 4, 4, gx::kTexRgba8);
        quad(s, 300, 300, 400, 400, 0, {255, 255, 255});
        paste(kStill, 128, 32, gx::kTexRgba8, 100, 100);
        return finish();
    };
    Shown before;
    const size_t kept = gx::copies_kept();
    for (int i = 0; i < 90; ++i) before = frame();
    check(gx::copies_kept() > kept, "a copy made once is read back");
    check(is(before.at(120, 116), 100, 150, 200) && is(before.at(200, 116), 200, 100, 50) && is(before.at(350, 350), 10, 200, 90), "the picture before the loss");
    // The main loop's part, beside the game's thread, which parks at its frame's end.
    std::atomic<bool> done{false};
    std::atomic<int> times{0};
    std::thread main_loop([&] {
        while (!done) {
            if (gx::device_lost() && rt::game_parked()) {
                gx::let_go_device({});
                if (gx::card_there() && gx::start_again()) ++times, rt::request_lost_pause(false);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
    gx::lose_device();
    for (int i = 0; i < 200 && !times; ++i) {
        quad(plain(), 0, 0, 640, 528, 0, {255, 0, 255});
        gx::sink().copy_display(plain(), kXfb, true);
        gx::sink().show_display(kXfb, false);
    }
    done = true;
    main_loop.join();
    check(times == 1 && !gx::device_lost(), "the device lost, and made again " + std::to_string(times) + " time(s)");
    Shown after = frame();
    check(after.p.rgba == before.p.rgba, "the same picture after it");
    // Lost with draws of a pass in hand, a clear owed and a batch open: none of them comes back.
    quad(plain(), 0, 0, 640, 528, 0, {255, 0, 0});
    gx::sink().copy_display(plain(), kXfb2, true);
    for (int i = 0; i < 100; ++i) {
        gx::State s = plain();
        s.fog_color.r = uint8_t(i), s.cull = uint8_t(i % 2 ? 2 : 0);
        quad(s, float(i), 0, 640, 528, 0, {255, 0, 0});
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    gx::let_go_device({});
    check(gx::device_lost() && gx::start_again() && !gx::device_lost(), "again, in the middle of a frame");
    rt::request_lost_pause(false);
    const Shown empty = finish();
    check(is(empty.at(320, 260), 0, 0, 0, 0), "nothing of that frame is drawn");
    after = frame();
    check(after.p.rgba == before.p.rgba, "and the same picture after it");
}

// The picture's last passes with the player's own colours, with SMAA and without: they run, the memory of what is
// turned off goes, and the game's own picture (as a screenshot has it) is the same.
void own_colours() {
    const rt::Settings before = rt::settings();
    const auto frame = [] {
        gx::State s = plain();
        quad(s, 0, 0, 640, 528, 0, {180, 90, 40});
        return finish();
    };
    const std::vector<uint8_t> plainly = frame().p.rgba;
    bool same = true;
    for (int way = 0; way < 6; ++way) {
        rt::Settings& s = rt::settings();
        s.look = way & 1 ? rt::Look::crt : rt::Look::plain;
        s.smaa = way == 2 || way == 3, s.smooth = way != 4;
        s.brightness = 120, s.contrast = 80, s.gamma = 140, s.saturation = 150, s.colour_aid = rt::ColourAid(1 + way % 3);
        gx::apply_display_settings();
        same = same && frame().p.rgba == plainly && frame().p.rgba == plainly;
    }
    rt::settings() = before;
    gx::apply_display_settings();
    check(same && frame().p.rgba == plainly, "the player's colours change the window's picture alone");
}

// Micro Row (#16): its practice draws into a texture as large as the picture (CDynTex: cleared to zeros and flushed
// when it is made, flushed and copied to in every frame). The game itself makes that texture anew, at the same place
// and with the same zeros, never copies to it, and draws it over everything: see-through on the console. The copy
// stayed in its place, and the practice's last picture hid the whole game.
void texture_made_anew() {
    constexpr uint32_t kAt = kCopies + 0x100000, kBytes = 640 * 456 * 4;
    const auto made = [] { std::memset(rt::g_mem + kAt, 0, kBytes), rt::note_guest_write(kAt, kBytes); };
    const auto over = [] {
        gx::State s = plain();
        with_texture(s, kAt, 640, 456, gx::kTexRgba8);
        blend(s, 1, 4, 5);  // (over what is there, by its alpha)
        quad(s, 0, 0, 640, 456, 0, {255, 255, 255});
    };
    for (unsigned scene = 0; scene < 2; ++scene) {  // (and a second time, as after a retry)
        made();
        for (const C c : {C{200, 0, 0}, C{0, 0, 200}}) {
            quad(plain(), 0, 0, 640, 528, 0, c);
            rt::note_guest_write(kAt, kBytes);
            copy_texture(plain(), kAt, 0, 0, 640, 456, gx::kTexRgba8, true);
            over();
            const Shown p = finish();
            check(is(p.at(320, 228), c.r, c.g, c.b), "a picture drawn through a texture in every frame: " + rgb(p.at(320, 228)));
        }
        made();
        for (unsigned frame = 0; frame < 2; ++frame) {
            quad(plain(), 0, 0, 640, 528, 0, {0, 200, 0});
            over();
            const Shown p = finish();
            check(is(p.at(320, 228), 0, 200, 0) && is(p.at(4, 4), 0, 200, 0), "that texture made anew is empty (#16): " + rgb(p.at(320, 228)));
        }
    }
}

// A copy into a part of a texture, copies read as a part of a larger texture or at another place, a texture's
// smaller level made by a copy, one copy over another, and a texture loaded again where a copy was.
void copied_parts() {
    constexpr uint32_t kAt = kCopies + 0x300000;
    std::array<C, 16> yellow{}, plain_grey{};
    yellow.fill({200, 200, 0}), plain_grey.fill({90, 90, 90});
    const auto fill = [](uint32_t at, uint32_t tiles, const std::array<C, 16>& t) {
        for (uint32_t i = 0; i < tiles; ++i) rgba8_tile(at + 64 * i, t);
        rt::note_guest_write(at, 64 * tiles);
    };
    const auto colours = [] {
        quad(plain(), 0, 0, 16, 16, 0, {255, 0, 0}), quad(plain(), 16, 0, 32, 16, 0, {0, 255, 0}), quad(plain(), 32, 0, 48, 16, 0, {0, 0, 255});
    };
    const auto copy = [](uint32_t dest, uint16_t x, uint16_t w, uint16_t h, uint16_t across) {
        gx::State s = plain();
        s.tex_src[0] = x, s.tex_src[1] = 0, s.tex_src[2] = w, s.tex_src[3] = h;
        s.tex_dst_width = across, s.tex_dst_height = across == w ? h : uint16_t{32}, s.tex_dst_format = gx::kTexRgba8;
        gx::sink().copy_texture(s, dest, false);
    };
    // 16x16 into the corner of a 32x32 texture, and another beside it, one row of tiles down (4 tiles on, 8 across).
    fill(kAt, 64, yellow);
    colours();
    copy(kAt, 0, 16, 16, 32);
    paste(kAt, 32, 32, gx::kTexRgba8, 100, 100);
    copy(kAt + 64 * 12, 16, 16, 16, 32);
    paste(kAt, 32, 32, gx::kTexRgba8, 200, 100);
    // The same again with another colour: the picture follows (not stuck on the first).
    copy(kAt, 32, 16, 16, 32);
    paste(kAt, 32, 32, gx::kTexRgba8, 300, 100);
    Shown p = finish();
    check(is(p.at(108, 108), 255, 0, 0) && is(p.at(124, 108), 200, 200, 0) && is(p.at(108, 124), 200, 200, 0) && is(p.at(115, 115), 255, 0, 0) && is(p.at(116, 115), 200, 200, 0),
          "a copy into the corner of a texture leaves the rest: " + rgb(p.at(108, 108)) + " | " + rgb(p.at(124, 108)));
    check(is(p.at(208, 108), 255, 0, 0) && is(p.at(224, 102), 200, 200, 0) && is(p.at(217, 105), 0, 255, 0) && is(p.at(231, 119), 0, 255, 0) && is(p.at(224, 121), 200, 200, 0),
          "a second copy beside it: " + rgb(p.at(217, 105)) + " | " + rgb(p.at(224, 121)));
    check(is(p.at(308, 108), 0, 0, 255) && is(p.at(317, 105), 0, 255, 0), "made again, it shows the new picture: " + rgb(p.at(308, 108)));
    // A copy read as its lower half alone; a texture taller than the copy; a smaller copy over the last.
    fill(kAt, 64, yellow);
    quad(plain(), 0, 0, 16, 8, 0, {255, 0, 0}), quad(plain(), 0, 8, 16, 16, 0, {0, 255, 0});
    copy(kAt, 0, 16, 16, 16);
    paste(kAt + 64 * 8, 16, 8, gx::kTexRgba8, 100, 200);
    paste(kAt, 16, 32, gx::kTexRgba8, 200, 200);
    copy(kAt, 0, 16, 4, 16);
    paste(kAt, 16, 16, gx::kTexRgba8, 300, 200);
    paste(kAt, 16, 4, gx::kTexRgba8, 400, 200);
    p = finish();
    check(is(p.at(108, 204), 0, 255, 0), "the lower half of a copy: " + rgb(p.at(108, 204)));
    check(is(p.at(208, 204), 255, 0, 0) && is(p.at(208, 212), 0, 255, 0) && is(p.at(208, 224), 200, 200, 0), "a texture taller than its copy: " + rgb(p.at(208, 204)) + " | " + rgb(p.at(208, 224)));
    check(is(p.at(308, 202), 255, 0, 0) && is(p.at(308, 212), 0, 255, 0) && is(p.at(408, 202), 255, 0, 0), "a smaller copy leaves the rest of the one before: " + rgb(p.at(308, 212)));
    // The smaller level of a texture, drawn at half its size.
    fill(kAt, 64, yellow);
    quad(plain(), 0, 0, 16, 16, 0, {255, 0, 0}), quad(plain(), 16, 0, 24, 8, 0, {0, 0, 255});
    copy(kAt, 0, 16, 16, 16), copy(kAt + 64 * 16, 16, 8, 8, 8);
    gx::State s = plain();
    with_texture(s, kAt, 16, 16, gx::kTexRgba8, 1u << 5);  // (the nearest level)
    s.tex[0].mipmap = true, s.tex[0].mode1 = 16u << 8;      // (up to the second)
    quad(s, 100, 300, 116, 316, 0, {255, 255, 255}), quad(s, 200, 300, 200 + 8.0f / float(gx::internal_scale()), 300 + 8.0f / float(gx::internal_scale()), 0, {255, 255, 255});
    p = finish();
    check(is(p.at(108, 308), 255, 0, 0) && is(p.raw(200 * int(p.scale) + 4, 300 * int(p.scale) + 4), 0, 0, 255), "a smaller level made by a copy: " + rgb(p.raw(200 * int(p.scale) + 4, 300 * int(p.scale) + 4)));
    // The same texture loaded again, byte for byte, where a copy was made meanwhile; and a flush of nothing new.
    fill(kAt, 16, plain_grey);
    paste(kAt, 16, 16, gx::kTexRgba8, 100, 400);
    colours();
    copy(kAt, 0, 16, 16, 16);
    rt::note_guest_write(kAt, 64 * 16);
    paste(kAt, 16, 16, gx::kTexRgba8, 200, 400);
    fill(kAt, 16, plain_grey);
    paste(kAt, 16, 16, gx::kTexRgba8, 300, 400);
    p = finish();
    check(is(p.at(108, 408), 90, 90, 90) && is(p.at(208, 408), 255, 0, 0) && is(p.at(308, 408), 90, 90, 90),
          "a texture loaded again where a copy was: " + rgb(p.at(208, 408)) + " | " + rgb(p.at(308, 408)));
}

// Copies that change their size at one place, read in another format under a newer one, over whose memory the game
// writes without a flush, with no memory for what they are put together in, and of nothing.
void copied_oddly() {
    constexpr uint32_t kAt = kCopies + 0x340000;
    std::array<C, 16> yellow{}, plain_grey{};
    yellow.fill({200, 200, 0}), plain_grey.fill({90, 90, 90});
    const auto fill = [](uint32_t at, uint32_t tiles, const std::array<C, 16>& t) {
        for (uint32_t i = 0; i < tiles; ++i) rgba8_tile(at + 64 * i, t);
    };
    const auto copy = [](uint32_t dest, uint16_t x, uint16_t w, uint16_t h, uint16_t across, uint32_t stride = 0, bool half = false, bool clear = false) {
        gx::State s = plain();
        s.tex_src[0] = x, s.tex_src[1] = 0, s.tex_src[2] = w, s.tex_src[3] = h;
        s.tex_dst_width = across, s.tex_dst_height = h, s.tex_dst_format = gx::kTexRgba8, s.tex_dst_stride = stride, s.tex_dst_mipmap = half;
        gx::sink().copy_texture(s, dest, clear);
    };
    const auto colours = [] { quad(plain(), 0, 0, 32, 32, 0, {255, 0, 0}), quad(plain(), 32, 0, 64, 32, 0, {0, 0, 255}); };
    // In a wider texture: growing, each covers the one before; shrinking, none does.
    fill(kAt, 64, yellow);
    finish();
    colours();
    const size_t before = gx::copies_held();
    for (uint16_t n = 4; n <= 28; n = uint16_t(n + 4)) copy(kAt, 0, n, n, 32);
    const size_t grown = gx::copies_held() - before;
    paste(kAt, 32, 32, gx::kTexRgba8, 100, 100);
    for (uint16_t round = 0; round < 2; ++round)
        for (uint16_t h = 28; h >= 4; h = uint16_t(h - 4))
            for (uint16_t w = 28; w >= 4; w = uint16_t(w - 4)) copy(kAt, 32, w, h, 32);
    const size_t shrunk = gx::copies_held() - before;
    paste(kAt, 32, 32, gx::kTexRgba8, 200, 100);
    Shown p = finish();
    check(grown == 1 && is(p.at(102, 102), 255, 0, 0) && is(p.at(126, 126), 255, 0, 0) && is(p.at(130, 110), 200, 200, 0), "copies that grow at one place: " + std::to_string(grown) + ", " + rgb(p.at(126, 126)));
    check(shrunk <= 8 && is(p.at(202, 102), 0, 0, 255) && is(p.at(230, 110), 200, 200, 0), "copies that shrink at one place: " + std::to_string(shrunk) + ", " + rgb(p.at(202, 102)));
    // A copy in another format of as many bytes, a newer one over its first tile.
    quad(plain(), 0, 0, 32, 32, 0, {220, 220, 220});
    copy_texture(plain(), kAt + 0x4000, 0, 0, 16, 16, gx::kTexIA8);
    copy_texture(plain(), kAt + 0x4000, 0, 0, 4, 4, gx::kTexIA8);
    paste(kAt + 0x4000, 16, 16, gx::kTexRgb5A3, 100, 200);
    p = finish();
    check(p.at(102, 202)[0] > 150 && p.at(112, 212)[0] > 150, "a copy read in another format under a newer one: " + rgb(p.at(102, 202)) + " | " + rgb(p.at(112, 212)));
    // The game writes a texture where a copy was, and doesn't flush it.
    fill(kAt, 64, yellow);
    colours();
    copy(kAt, 0, 16, 16, 16);
    paste(kAt, 16, 32, gx::kTexRgba8, 100, 300);
    p = finish();
    check(is(p.at(108, 308), 255, 0, 0) && is(p.at(108, 324), 200, 200, 0), "a texture taller than its copy, again: " + rgb(p.at(108, 308)));
    fill(kAt + 0x8000, 16, plain_grey);
    std::memcpy(rt::g_mem + kAt, rt::g_mem + kAt + 0x8000, 64 * 16);
    paste(kAt, 16, 32, gx::kTexRgba8, 100, 300);
    p = finish();
    check(is(p.at(108, 308), 90, 90, 90) && is(p.at(108, 324), 200, 200, 0), "a texture written over a copy without a flush: " + rgb(p.at(108, 308)));
    // No memory to put it together in: what is there, and the game goes on. Then there is some again.
    fill(kAt + 0xC000, 64, yellow);
    colours();
    copy(kAt + 0xC000, 0, 16, 16, 32);
    gx::composites_fail(true);
    paste(kAt + 0xC000, 32, 32, gx::kTexRgba8, 100, 400);
    gx::composites_fail(false);
    paste(kAt + 0xC000, 32, 32, gx::kTexRgba8, 200, 400);
    p = finish();
    check(is(p.at(124, 424), 200, 200, 0) && is(p.at(208, 408), 255, 0, 0) && is(p.at(224, 424), 200, 200, 0), "no memory for a texture with a copy in it: " + rgb(p.at(124, 424)) + " | " + rgb(p.at(208, 408)));
    // Rows closer than the copy is wide, and no stride at all: what the console doesn't write stays.
    const auto untouched = [](uint32_t from, uint32_t to) {
        for (uint32_t a = from; a < to; a += 64)
            if (std::memcmp(rt::g_mem + a, rt::g_mem + kAt + 64 * 63, 64) != 0) return false;
        return true;
    };
    fill(kAt, 64, yellow);
    colours();
    copy(kAt, 0, 16, 16, 16, 128);
    check(untouched(kAt + 3 * 128 + 256, kAt + 64 * 64), "a copy with a narrow stride writes no more than the console's");
    fill(kAt, 64, yellow);
    copy(kAt, 0, 16, 16, 16, gx::kCopyStrideUnset);
    check(untouched(kAt + 256, kAt + 64 * 64), "a copy with no stride writes no more than the console's");
    paste(kAt, 16, 16, gx::kTexRgba8, 300, 400);
    // Over 1024 texels from row to row.
    fill(kAt, 64, yellow);
    copy(kAt, 0, 16, 8, 16, 2048 / 4 * 64);
    check(untouched(kAt + 256, kAt + 64 * 64), "a copy with a wide stride writes its rows alone");
    paste(kAt, 16, 4, gx::kTexRgba8, 400, 400);
    p = finish();
    check(is(p.at(308, 408), 255, 0, 0) && is(p.at(408, 402), 255, 0, 0), "and both are drawn: " + rgb(p.at(308, 408)) + " | " + rgb(p.at(408, 402)));
    // Nothing to copy: nothing happens (but the clear, inside the EFB).
    fill(kAt, 64, yellow);
    copy(kAt, 0, 0, 16, 16), copy(kAt, 0, 16, 0, 16), copy(kAt, 0, 16, 16, 0), copy(kAt, 0, 1, 16, 16, 0, true), copy(kAt, 632, 16, 16, 16, 0, false, true);
    paste(kAt, 16, 16, gx::kTexRgba8, 500, 400);
    p = finish();
    check(is(p.at(508, 408), 200, 200, 0), "copies of nothing: " + rgb(p.at(508, 408)));
    // To the frame buffer too: the picture before it stays (it ended the game).
    quad(plain(), 0, 0, 640, 528, 0, {0, 200, 0});
    gx::sink().copy_display(plain(), kXfb, false);
    quad(plain(), 0, 0, 640, 528, 0, {200, 0, 0});
    gx::State outside = plain();
    outside.disp_src[0] = 16;
    gx::sink().copy_display(outside, kXfb, true);
    p = shown();
    check(is(p.at(320, 228), 0, 200, 0), "a display copy from outside the picture: " + rgb(p.at(320, 228)));
    // To an address between two of GX's: the 32 bytes it lies in, and none past the copy's last.
    fill(kAt, 64, yellow);
    colours();
    copy(kAt + 20, 0, 16, 16, 16);
    check(untouched(kAt + 64 * 16, kAt + 64 * 64), "a copy to an address between two of GX's writes no more than the console's");
    paste(kAt, 16, 16, gx::kTexRgba8, 100, 100);
    p = finish();
    check(is(p.at(108, 108), 255, 0, 0), "and is drawn: " + rgb(p.at(108, 108)));
    // Mirrored: made through the uncached address, read through the cached one; and written over there by the game.
    fill(kAt, 64, yellow);
    colours();
    copy((kAt & 0x1FFFFFFFu) | 0xC0000000u, 0, 16, 16, 16);
    paste(kAt, 16, 16, gx::kTexRgba8, 100, 100);
    fill(kAt, 64, yellow);
    paste(kAt, 16, 16, gx::kTexRgba8, 200, 100);
    p = finish();
    check(is(p.at(108, 108), 255, 0, 0) && is(p.at(208, 108), 200, 200, 0), "a copy through the uncached mirror: " + rgb(p.at(108, 108)) + " | " + rgb(p.at(208, 108)));
}

// The system short of memory: a texture put together with copies goes with both its images, and is made again.
void given_back() {
    constexpr uint32_t kAt = kCopies + 0x350000;
    std::array<C, 16> yellow{};
    yellow.fill({200, 200, 0});
    size_t held[3] = {};
    for (size_t& n : held) {
        for (uint32_t i = 0; i < 64; ++i) rgba8_tile(kAt + 64 * i, yellow);
        quad(plain(), 0, 0, 32, 32, 0, {255, 0, 0});
        gx::State s = plain();
        s.tex_src[0] = 0, s.tex_src[1] = 0, s.tex_src[2] = 16, s.tex_src[3] = 16;
        s.tex_dst_width = 32, s.tex_dst_height = 16, s.tex_dst_format = gx::kTexRgba8, s.tex_dst_stride = 0;
        gx::sink().copy_texture(s, kAt, false);
        paste(kAt, 32, 32, gx::kTexRgba8, 100, 100);
        const Shown p = finish();
        check(is(p.at(108, 108), 255, 0, 0) && is(p.at(124, 124), 200, 200, 0), "a texture with a copy in it, given back before: " + rgb(p.at(108, 108)) + " | " + rgb(p.at(124, 124)));
        for (int frame = 0; frame < 4; ++frame) finish();
        gx::low_memory(true);
        n = gx::images_held();
    }
    check(held[1] == held[2], "textures given back leave no image behind: " + std::to_string(held[1]) + ", then " + std::to_string(held[2]));
}

// Copies the render thread and the GPU come to late (a slow GPU, a hidden window): the game goes on at once and puts
// something else in their memory. Those bytes stay, and are drawn. (A mark written as the copy is made wiped them.)
void copied_late() {
    constexpr uint32_t kAt = kCopies + 0x380000, kBytes = 64 * 16;  // 16x16 RGBA8
    std::array<C, 16> yellow{}, plain_grey{};
    yellow.fill({200, 200, 0}), plain_grey.fill({90, 90, 90});
    const auto fill = [](const std::array<C, 16>& t) {
        for (uint32_t i = 0; i < 16; ++i) rgba8_tile(kAt + 64 * i, t);
    };
    const auto holds = [](uint8_t v) { return std::all_of(rt::g_mem + kAt, rt::g_mem + kAt + kBytes, [v](uint8_t b) { return b == v; }); };
    // Data of the CPU's own, not flushed.
    fill(yellow);
    finish();
    quad(plain(), 0, 0, 16, 16, 0, {255, 0, 0});
    gx::hold_render_thread(true);
    copy_texture(plain(), kAt, 0, 0, 16, 16, gx::kTexRgba8);
    std::memset(rt::g_mem + kAt, 0x5A, kBytes);
    gx::hold_render_thread(false);
    finish(), finish(), finish();
    check(holds(0x5A), "what the game wrote after a copy made late stays");
    // A texture, after the copy was drawn with.
    fill(yellow);
    quad(plain(), 0, 0, 16, 16, 0, {255, 0, 0});
    gx::hold_render_thread(true);
    copy_texture(plain(), kAt, 0, 0, 16, 16, gx::kTexRgba8);
    paste(kAt, 16, 16, gx::kTexRgba8, 100, 100);
    fill(plain_grey);
    const std::vector<uint8_t> written(rt::g_mem + kAt, rt::g_mem + kAt + kBytes);
    paste(kAt, 16, 16, gx::kTexRgba8, 200, 100);
    gx::hold_render_thread(false);
    const Shown p = finish();
    check(is(p.at(108, 108), 255, 0, 0) && is(p.at(208, 108), 90, 90, 90) && std::equal(written.begin(), written.end(), rt::g_mem + kAt),
          "a texture written after a copy made late: " + rgb(p.at(108, 108)) + " | " + rgb(p.at(208, 108)));
    // Every frame slot still waiting: the copy begins a frame, so the game waits in it, and goes on only after.
    gx::hold_render_thread(true);
    for (unsigned i = 0; i < 2; ++i) {
        gx::sink().copy_display(plain(), kXfb, true);
        gx::sink().show_display(kXfb, false);
    }
    std::atomic<bool> let_go{false};
    std::thread later([&let_go] {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        let_go = true;
        gx::hold_render_thread(false);
    });
    copy_texture(plain(), kAt, 0, 0, 16, 16, gx::kTexRgba8);
    const bool waited = let_go;
    std::memset(rt::g_mem + kAt, 0xA5, kBytes);
    later.join();
    finish(), finish();
    check(waited && holds(0xA5), "what the game wrote after a copy that waited for a frame stays");
}

void idle_copy() {
    constexpr uint32_t kUnchanged = kCopies + 0x10000, kChanged = kUnchanged + 0x1000;
    std::array<C, 16> initial{};
    initial.fill({200, 0, 0});
    for (uint32_t address : {kUnchanged, kChanged}) rgba8_tile(address, initial);
    quad(plain(), 0, 0, 8, 4, 0, {0, 200, 0});
    copy_texture(plain(), kUnchanged, 0, 0, 4, 4, gx::kTexRgba8);
    copy_texture(plain(), kChanged, 4, 0, 4, 4, gx::kTexRgba8);
    finish();
    rt::note_guest_write(kUnchanged + 128, 1);  // a write reported on the same page
    initial.fill({0, 0, 200});
    rgba8_tile(kChanged, initial);
    for (unsigned frame = 0; frame < 660; ++frame) {
        gx::sink().copy_display(plain(), kXfb, false);
        gx::sink().show_display(kXfb, false);
    }
    paste(kUnchanged, 4, 4, gx::kTexRgba8, 100, 100);
    paste(kChanged, 4, 4, gx::kTexRgba8, 200, 100);
    const Shown result = finish();
    check(is(result.at(101, 101), 0, 200, 0), "idle EFB copy survives a write elsewhere on the same page");
    check(is(result.at(201, 101), 0, 0, 200), "idle EFB copy gives way when the texture bytes change");
}

// The window's surface lost before a graphics card is chosen (the screen changes its mode as the game starts): another is
// made, a card is found and draws. No card could show the lost one, which ended the start.
int first_surfaces(SDL_Window* window) {
    if (!gx::card_there()) {
        std::printf("no Vulkan 1.3 device: skipped\n");
        return 77;
    }
    set_env("QILIN_TEST_LOSE_FIRST_SURFACES", "3");
    const bool started = gx::init_vulkan(window);
    check(started, "the first three surfaces are lost: the game starts on the fourth" + (started ? std::string() : " (" + gx::init_problem() + ")"));
    if (started) {
        quad(plain(), 100, 100, 150, 150, 0, {0, 200, 0});
        check(is(finish().at(120, 120), 0, 200, 0), "and draws");
    }
    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}

int run(SDL_Window* window, std::string_view only) {
    if (only == "--first-surfaces") return first_surfaces(window);
    if (!gx::init_vulkan(window)) {
        std::printf("no Vulkan 1.3 device: skipped (%s)\n", gx::init_problem().c_str());
        return 77;
    }
    if (only == "--idle-copy") {
        idle_copy();
        return failures ? 1 : 0;
    }
    for (const uint32_t scale : {1u, 2u, 3u, 1u}) {
        // (A clear not yet drawn over as the resolution changes: the new EFB is black.)
        clear_of(0, 0, 640, 528, {255, 0, 255});
        shown(kXfb2);
        rt::settings().internal_scale = scale;
        gx::apply_display_settings();
        when = ", " + std::to_string(gx::internal_scale()) + "x";
        const Shown p = finish();
        check(p.scale != scale || p.p.width == 640 * scale, "the picture's width: " + std::to_string(p.p.width));
        primitives(), placing(), depth(), blending(), odd_values(), logic_ops(), missing_state(), tev(), textures(), copies(), texture_made_anew(), copied_parts(), copied_oddly(), copied_late(), given_back(), displays(), clears(), passes(), many();
        if (scale == 2) own_colours();
        // (The device after the first loss is taken as one without logic ops, the one after the second as it is.)
        set_env("QILIN_TEST_NO_LOGIC_OPS", scale == 1 ? "1" : "0");
        if (scale < 3) lost_device(), logic_ops(), displays(), copies(), clears(), passes();
    }
    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
}  // namespace

int main(int argc, char** argv) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path folder = fs::temp_directory_path(ec) / ("qilin-render-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    set_env("BEATTHEBEAT_SAVE_DIR", folder.string());
    int code = 77;
    if (!rt::map_guest_memory()) {
        std::printf("no room for the guest's memory: skipped\n");
    } else if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::printf("no display: skipped (%s)\n", SDL_GetError());
    } else if (SDL_Window* window = SDL_CreateWindow("render test", 640, 480, SDL_WINDOW_VULKAN | SDL_WINDOW_HIDDEN); !window) {
        std::printf("no window for Vulkan: skipped (%s)\n", SDL_GetError());
    } else {
        try {
            code = run(window, argc == 2 ? std::string_view(argv[1]) : std::string_view());
        } catch (const rt::Stop& s) {
            std::printf("FAIL stopped: kind %u, value %08X\n", unsigned(s.kind), unsigned(s.value));
            code = 1;
        }
    }
    // (CI's machine with a software Vulkan driver: a skip there would be the renderer's tests not run, unnoticed.)
    if (code == 77 && std::getenv("QILIN_REQUIRE_GRAPHICS")) code = 1;
    std::fflush(stdout), std::fflush(stderr);
    fs::remove_all(folder, ec);
    // The render thread waits for work for ever, as when the game ends.
    std::_Exit(code);
}
