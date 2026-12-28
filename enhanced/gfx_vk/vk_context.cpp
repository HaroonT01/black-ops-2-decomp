// enhanced/gfx_vk/vk_context.cpp: command contexts and their constant rings (vk_context.h).
#ifdef T6_VULKAN
#include "enhanced/gfx_vk/vk_context.h"

#include <string.h>

namespace gfx {
namespace {

bool AddRingBuffer(CommandContext *context, ConstantRing *ring, VkDeviceSize size)
{
	if (ring->count == RING_MAX_BUFFERS)
		return false;
	BufferDesc desc = {};
	desc.size = size;
	desc.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
		VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
	desc.kind = BUFFER_DYNAMIC;
	if (!CreateBuffer(context->resources, &desc, &ring->buffers[ring->count]))
		return false;
	++ring->count;
	return true;
}

}  // namespace

bool CreateContext(CommandContext *context, Device *device, Resources *resources, ContextKind kind, VkDeviceSize ringSize)
{
	memset(context, 0, sizeof(*context));
	context->device = device;
	context->resources = resources;
	context->kind = kind;
	context->ringSize = ringSize != 0 ? ringSize : 4ull << 20;
	context->frame = UINT32_MAX;
	context->alignment = device->properties.limits.minUniformBufferOffsetAlignment;
	if (context->alignment < device->properties.limits.minStorageBufferOffsetAlignment)  // (powers of two, both)
		context->alignment = device->properties.limits.minStorageBufferOffsetAlignment;
	if (context->alignment == 0)
		context->alignment = 1;
	for (uint32_t slot = 0; slot < FRAME_SLOTS; ++slot)
	{
		VkCommandPoolCreateInfo poolInfo = {};
		poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
		poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
		poolInfo.queueFamilyIndex = device->queueFamily;
		VkCommandBufferAllocateInfo allocateInfo = {};
		allocateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
		allocateInfo.level = kind == CONTEXT_IMMEDIATE ? VK_COMMAND_BUFFER_LEVEL_PRIMARY : VK_COMMAND_BUFFER_LEVEL_SECONDARY;
		allocateInfo.commandBufferCount = 1;
		if (device->vk.CreateCommandPool(device->handle, &poolInfo, nullptr, &context->pools[slot]) != VK_SUCCESS)
		{
			context->pools[slot] = VK_NULL_HANDLE;
			DestroyContext(context);
			return false;
		}
		allocateInfo.commandPool = context->pools[slot];
		if (device->vk.AllocateCommandBuffers(device->handle, &allocateInfo, &context->commands[slot]) != VK_SUCCESS
			|| !AddRingBuffer(context, &context->rings[slot], context->ringSize))
		{
			DestroyContext(context);
			return false;
		}
		context->made[slot][0] = context->commands[slot];
		context->madeCount[slot] = 1;
	}
	return true;
}

void DestroyContext(CommandContext *context)
{
	Device *device = context->device;
	if (device == nullptr)
		return;
	for (uint32_t slot = 0; slot < FRAME_SLOTS; ++slot)
	{
		ConstantRing *ring = &context->rings[slot];
		for (uint32_t i = 0; i < ring->count; ++i)
			DestroyBuffer(context->resources, &ring->buffers[i]);
		for (uint32_t i = 0; i < context->sets[slot].count; ++i)
			device->vk.DestroyDescriptorPool(device->handle, context->sets[slot].pools[i], nullptr);  // and every set from it
		if (context->pools[slot] != VK_NULL_HANDLE)
			device->vk.DestroyCommandPool(device->handle, context->pools[slot], nullptr);  // frees its command buffer
	}
	memset(context, 0, sizeof(*context));
}

VkCommandBuffer BeginContext(CommandContext *context, uint32_t slot, const PassFormats *pass)
{
	if (context->recording || slot >= FRAME_SLOTS)
		return VK_NULL_HANDLE;
	const Device *device = context->device;
	if (context->kind == CONTEXT_DEFERRED && context->frame == device->frameNumber && context->slot == slot)
	{
		const uint32_t next = ++context->recordings;
		if (next == CONTEXT_MAX_RECORDINGS)
		{
			--context->recordings;
			return VK_NULL_HANDLE;
		}
		if (next == context->madeCount[slot])
		{
			VkCommandBufferAllocateInfo allocate = {};
			allocate.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
			allocate.commandPool = context->pools[slot];
			allocate.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
			allocate.commandBufferCount = 1;
			if (device->vk.AllocateCommandBuffers(device->handle, &allocate, &context->made[slot][next]) != VK_SUCCESS)
				return VK_NULL_HANDLE;
			++context->madeCount[slot];
		}
		context->commands[slot] = context->made[slot][next];
	}
	else
	{
		if (device->vk.ResetCommandPool(device->handle, context->pools[slot], 0) != VK_SUCCESS)
			return VK_NULL_HANDLE;
		context->recordings = 0;
		context->commands[slot] = context->made[slot][0];
		ConstantRing *ring = &context->rings[slot];
		ring->current = 0;
		ring->used = 0;
		SetPools &sets = context->sets[slot];
		for (uint32_t i = 0; i < sets.count && i <= sets.current; ++i)
			device->vk.ResetDescriptorPool(device->handle, sets.pools[i], 0);
		sets.current = sets.used = 0;
	}
	context->frame = device->frameNumber;
	context->pendingCount = 0;
	context->indirectDraws = 0;
	++context->epoch;
	VkCommandBufferBeginInfo begin = {};
	begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	VkCommandBufferInheritanceInfo inheritance = {};
	VkCommandBufferInheritanceRenderingInfo rendering = {};
	if (context->kind == CONTEXT_DEFERRED)
	{
		inheritance.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO;
		begin.pInheritanceInfo = &inheritance;
		if (pass != nullptr)
		{
			if (pass->colorCount > CONTEXT_MAX_COLOR_TARGETS)
				return VK_NULL_HANDLE;
			rendering.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO;
			rendering.colorAttachmentCount = pass->colorCount;
			rendering.pColorAttachmentFormats = pass->colors;
			rendering.depthAttachmentFormat = pass->depth;
			rendering.stencilAttachmentFormat = pass->stencil;
			rendering.rasterizationSamples = pass->samples != 0 ? pass->samples : VK_SAMPLE_COUNT_1_BIT;
			inheritance.pNext = &rendering;
			begin.flags |= VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
		}
	}
	VkCommandBuffer commands = context->commands[slot];
	if (device->vk.BeginCommandBuffer(commands, &begin) != VK_SUCCESS)
		return VK_NULL_HANDLE;
	context->slot = slot;
	context->recording = true;
	return commands;
}

bool EndContext(CommandContext *context)
{
	if (!context->recording)
		return false;
	FlushDraws(context);
	context->recording = false;
	return context->device->vk.EndCommandBuffer(context->commands[context->slot]) == VK_SUCCESS;
}

void FlushDraws(CommandContext *context)
{
	const uint32_t count = context->pendingCount;
	if (count == 0)
		return;
	context->pendingCount = 0;
	const Device *device = context->device;
	const VkCommandBuffer commands = context->commands[context->slot];
	Constants list;
	if (device->multiDrawIndirect && count >= INDIRECT_MINIMUM && AllocateConstants(context, count * sizeof(context->pending[0]), &list))
	{
		memcpy(list.data, context->pending, count * sizeof(context->pending[0]));
		device->vk.CmdDrawIndexedIndirect(commands, list.buffer, list.offset, count, sizeof(context->pending[0]));
		++context->indirectDraws;
		return;
	}
	for (uint32_t i = 0; i < count; ++i)
	{
		const VkDrawIndexedIndirectCommand &draw = context->pending[i];
		device->vk.CmdDrawIndexed(commands, draw.indexCount, draw.instanceCount, draw.firstIndex, draw.vertexOffset, draw.firstInstance);
	}
}

bool AllocateConstants(CommandContext *context, VkDeviceSize size, Constants *constants)
{
	if (!context->recording || size == 0)
		return false;
	ConstantRing *ring = &context->rings[context->slot];
	for (;;)
	{
		Buffer *buffer = &ring->buffers[ring->current];
		const VkDeviceSize offset = (ring->used + context->alignment - 1) / context->alignment * context->alignment;
		if (offset + size <= buffer->size)
		{
			ring->used = offset + size;
			constants->data = static_cast<unsigned char *>(buffer->memory.mapped) + offset;
			constants->buffer = buffer->handle;
			constants->offset = offset;
			return true;
		}
		// full: the next buffer, made twice as large (and large enough) the first time it is needed
		if (ring->current + 1 == ring->count)
		{
			VkDeviceSize grown = buffer->size * 2;
			while (grown < size)
				grown *= 2;
			if (!AddRingBuffer(context, ring, grown))
				return false;
		}
		++ring->current;
		ring->used = 0;
	}
}

VkDescriptorSet AllocateSet(CommandContext *context, VkDescriptorSetLayout layout)
{
	const Device *device = context->device;
	SetPools &sets = context->sets[context->slot];
	if (!context->recording)
		return VK_NULL_HANDLE;
	if (sets.count != 0 && sets.used == SET_FIRST_POOL << sets.current)
	{
		++sets.current;
		sets.used = 0;
	}
	if (sets.current == sets.count)
	{
		if (sets.count == SET_MAX_POOLS)
			return VK_NULL_HANDLE;
		// room for any mix of the draws' sets (4 constant buffers, the camera, 16 textures, the records) and the compute ones (3 buffers)
		const uint32_t size = SET_FIRST_POOL << sets.count;
		const VkDescriptorPoolSize kinds[3] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, size * 5}, {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, size * 16},
			{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, size * 3}};
		VkDescriptorPoolCreateInfo info = {};
		info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		info.maxSets = size;
		info.poolSizeCount = 3;
		info.pPoolSizes = kinds;
		if (device->vk.CreateDescriptorPool(device->handle, &info, nullptr, &sets.pools[sets.count]) != VK_SUCCESS)
			return VK_NULL_HANDLE;
		++sets.count;
	}
	VkDescriptorSetAllocateInfo allocate = {};
	allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
	allocate.descriptorPool = sets.pools[sets.current];
	allocate.descriptorSetCount = 1;
	allocate.pSetLayouts = &layout;
	VkDescriptorSet set = VK_NULL_HANDLE;
	if (device->vk.AllocateDescriptorSets(device->handle, &allocate, &set) != VK_SUCCESS)
		return VK_NULL_HANDLE;
	++sets.used;
	return set;
}

}  // namespace gfx
#endif  // T6_VULKAN
