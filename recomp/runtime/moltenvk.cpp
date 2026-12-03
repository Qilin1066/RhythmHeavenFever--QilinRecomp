// MoltenVK, linked in statically on iPadOS and iOS (QILIN_IOS builds only):
// its own vkGetInstanceProcAddr, for the renderer (gx_vulkan.cpp), which on
// the desktops gets it from SDL's loading of the system's Vulkan. Apps can't
// load a library of their own there. This file is apart because the
// renderer's function pointers have Vulkan's names (in its own namespace).
// Runtime code: no std::format.
#include <vulkan/vulkan_core.h>  // VK_NO_PROTOTYPES is defined: the types only

extern "C" VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char* name);

namespace qilin::rt::gx {

PFN_vkGetInstanceProcAddr moltenvk_loader() { return &vkGetInstanceProcAddr; }

}  // namespace qilin::rt::gx
