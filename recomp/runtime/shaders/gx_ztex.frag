// GX's pixel pipeline with a Z texture (GXSetZTexture): gx_tev.glsl, writing the pixel's depth
// from the last stage's texel.
#version 450
#extension GL_GOOGLE_include_directive : require
#define GX_Z_TEXTURE 1
#include "gx_tev.glsl"
