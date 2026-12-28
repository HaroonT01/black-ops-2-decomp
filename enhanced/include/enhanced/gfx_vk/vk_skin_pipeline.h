// enhanced/include/enhanced/gfx_vk/vk_skin_pipeline.h: what the two renderers' skinning pipelines are made of (vk_skin.h),
// and the memory it keeps.
#pragma once
#ifdef T6_EXPLICIT
#include "enhanced/gfx_vk/vk_device.h"
#ifndef _WIN32
#include <stdlib.h>
#endif

namespace gfx {

#ifdef T6_D3D12
struct SkinPipeline
{
	ID3D12RootSignature *signature;
	ID3D12PipelineState *handle;
};
#else
struct SkinPipeline
{
	VkDescriptorSetLayout setLayout;
	VkPipelineLayout layout;
	VkPipeline handle;
};
#endif

#ifdef _WIN32
inline void *AllocateSkinMemory(size_t size) { return VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); }
inline void FreeSkinMemory(void *memory, size_t) { VirtualFree(memory, 0, MEM_RELEASE); }
#else
inline void *AllocateSkinMemory(size_t size) { return calloc(1, size); }
inline void FreeSkinMemory(void *memory, size_t) { free(memory); }
#endif

}  // namespace gfx
#endif  // T6_EXPLICIT
