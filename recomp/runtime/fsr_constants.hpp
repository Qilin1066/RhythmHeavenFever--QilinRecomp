// FSR 1 (AMD FidelityFX Super Resolution, GPUOpen, MIT): the
// constants its two compute passes take (shaders/post/fsr.comp, compiled into shaders/spirv:
// gx_vulkan.cpp's FSR passes; after Billy Hatcher QilinRecomp's).
#pragma once

#include <cstdint>

namespace qilin::rt::gx::fsr {

// EASU, scaling an in_w × in_h image to out_w × out_h: con0-con3.
void easu_constants(uint32_t in_w, uint32_t in_h, uint32_t out_w, uint32_t out_h, uint32_t out[16]);
// RCAS at `sharpness` 0 (least) to 1 (most): con0, the rest zero.
void rcas_constants(float sharpness, uint32_t out[16]);

}  // namespace qilin::rt::gx::fsr
