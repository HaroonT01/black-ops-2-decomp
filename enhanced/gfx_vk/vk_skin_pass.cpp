// enhanced/gfx_vk/vk_skin_pass.cpp: the skinning shader in Vulkan (vk_skin.h).
#ifdef T6_VULKAN
#include "enhanced/gfx_vk/vk_skin.h"
#include "enhanced/gfx_vk/model_skin_spv.h"

#include <string.h>

namespace gfx {
namespace {

void Barrier(const Device *device, VkCommandBuffer commands, const Buffer *buffer, VkPipelineStageFlags2 from, VkAccessFlags2 written,
             VkPipelineStageFlags2 to, VkAccessFlags2 next)
{
	VkBufferMemoryBarrier2 barrier = {};
	barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
	barrier.srcStageMask = from;
	barrier.srcAccessMask = written;
	barrier.dstStageMask = to;
	barrier.dstAccessMask = next;
	barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.buffer = buffer->handle;
	barrier.size = VK_WHOLE_SIZE;
	if (device->test & TEST_WIDE_BUFFERS)
	{
		barrier.srcStageMask = barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
		barrier.srcAccessMask = barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
	}
	VkDependencyInfo dependency = {};
	dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dependency.bufferMemoryBarrierCount = 1;
	dependency.pBufferMemoryBarriers = &barrier;
	device->vk.CmdPipelineBarrier2(commands, &dependency);
}

}  // namespace

bool CreateSkinPipeline(SkinPipeline *pipeline, Device *device)
{
	memset(pipeline, 0, sizeof(*pipeline));
	if (!device->compute)
		return false;
	VkDescriptorSetLayoutBinding bindings[3] = {};
	for (uint32_t i = 0; i < 3; ++i)
		bindings[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
	VkDescriptorSetLayoutCreateInfo setInfo = {};
	setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
	setInfo.bindingCount = 3;
	setInfo.pBindings = bindings;
	const VkPushConstantRange constants = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
	VkPipelineLayoutCreateInfo layoutInfo = {};
	layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
	layoutInfo.setLayoutCount = 1;
	layoutInfo.pSetLayouts = &pipeline->setLayout;
	layoutInfo.pushConstantRangeCount = 1;
	layoutInfo.pPushConstantRanges = &constants;
	VkShaderModuleCreateInfo moduleInfo = {};
	moduleInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
	moduleInfo.codeSize = sizeof(MODEL_SKIN_SPV);
	moduleInfo.pCode = MODEL_SKIN_SPV;
	VkShaderModule module = VK_NULL_HANDLE;
	bool made = device->vk.CreateDescriptorSetLayout(device->handle, &setInfo, nullptr, &pipeline->setLayout) == VK_SUCCESS &&
	            device->vk.CreatePipelineLayout(device->handle, &layoutInfo, nullptr, &pipeline->layout) == VK_SUCCESS &&
	            device->vk.CreateShaderModule(device->handle, &moduleInfo, nullptr, &module) == VK_SUCCESS;
	if (made)
	{
		VkComputePipelineCreateInfo info = {};
		info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
		info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
		info.stage.module = module;
		info.stage.pName = "main";
		info.layout = pipeline->layout;
		made = device->vk.CreateComputePipelines(device->handle, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline->handle) == VK_SUCCESS;
		device->vk.DestroyShaderModule(device->handle, module, nullptr);
	}
	if (!made)
		DestroySkinPipeline(pipeline, device);
	return made;
}

void DestroySkinPipeline(SkinPipeline *pipeline, Device *device)
{
	if (pipeline->handle != VK_NULL_HANDLE)
		device->vk.DestroyPipeline(device->handle, pipeline->handle, nullptr);
	if (pipeline->layout != VK_NULL_HANDLE)
		device->vk.DestroyPipelineLayout(device->handle, pipeline->layout, nullptr);
	if (pipeline->setLayout != VK_NULL_HANDLE)
		device->vk.DestroyDescriptorSetLayout(device->handle, pipeline->setLayout, nullptr);
	memset(pipeline, 0, sizeof(*pipeline));
}

void BeginSkinning(const Device *device, VkCommandBuffer commands, const Buffer *out, bool copies)
{
	Barrier(device, commands, out, VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT, 0,
	        copies ? VK_PIPELINE_STAGE_2_COPY_BIT : VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
	        copies ? VK_ACCESS_2_TRANSFER_WRITE_BIT : VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
}

void CopySkinned(const Device *device, VkCommandBuffer commands, const Constants &from, uint32_t fromOffset, const Buffer *out, uint32_t offset, uint32_t size)
{
	const VkBufferCopy region = {from.offset + fromOffset, offset, size};
	device->vk.CmdCopyBuffer(commands, from.buffer, out->handle, 1, &region);
}

void BeginSkinJobs(const Device *device, VkCommandBuffer commands, const SkinPipeline *pipeline, const Buffer *out, bool copies)
{
	if (copies)
		Barrier(device, commands, out, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
		        VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
	device->vk.CmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline->handle);
}

bool BindSkinPage(CommandContext *context, VkCommandBuffer commands, const SkinPipeline *pipeline, const Buffer *page, const Constants &bones,
                  uint32_t boneBytes, const Buffer *out)
{
	const VkDescriptorBufferInfo buffers[3] = {{page->handle, 0, VK_WHOLE_SIZE}, {bones.buffer, bones.offset, boneBytes}, {out->handle, 0, VK_WHOLE_SIZE}};
	const Device *const device = context->device;
	const VkDescriptorSet set = AllocateSet(context, pipeline->setLayout);
	if (set == VK_NULL_HANDLE)
		return false;
	VkWriteDescriptorSet writes[3] = {};
	for (uint32_t i = 0; i < 3; ++i)
	{
		writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[i].dstSet = set;
		writes[i].dstBinding = i;
		writes[i].descriptorCount = 1;
		writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		writes[i].pBufferInfo = &buffers[i];
	}
	device->vk.UpdateDescriptorSets(device->handle, 3, writes, 0, nullptr);
	device->vk.CmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline->layout, 0, 1, &set, 0, nullptr);
	return true;
}

void DispatchSkinJob(const Device *device, VkCommandBuffer commands, const SkinPipeline *pipeline, const SkinJob &job)
{
	device->vk.CmdPushConstants(commands, pipeline->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, &job);
	device->vk.CmdDispatch(commands, (job.count + 63) / 64, 1, 1);
}

void EndSkinning(const Device *device, VkCommandBuffer commands, const Buffer *out, bool jobs)
{
	Barrier(device, commands, out, jobs ? VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT : VK_PIPELINE_STAGE_2_COPY_BIT,
	        jobs ? VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT : VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT,
	        VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT);
}

}  // namespace gfx
#endif  // T6_VULKAN
