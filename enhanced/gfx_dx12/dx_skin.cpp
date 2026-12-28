// enhanced/gfx_dx12/dx_skin.cpp: the skinning shader in Direct3D 12 (vk_skin.h).
#ifdef T6_D3D12
#include "enhanced/gfx_vk/vk_skin.h"
#include "enhanced/gfx_dx12/model_skin_dxbc.h"

#include <string.h>

namespace gfx {
namespace {

void Turn(Commands commands, const Buffer *buffer, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
	D3D12_RESOURCE_BARRIER barrier = {};
	barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	barrier.Transition = {buffer->handle, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
	commands->ResourceBarrier(1, &barrier);
}

}  // namespace

bool CreateSkinPipeline(SkinPipeline *pipeline, Device *device)
{
	memset(pipeline, 0, sizeof(*pipeline));
	D3D12_ROOT_PARAMETER parameters[4] = {};
	parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
	parameters[0].Constants = {0, 0, 4};
	parameters[1].ParameterType = parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
	parameters[2].Descriptor.ShaderRegister = 1;
	parameters[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
	D3D12_ROOT_SIGNATURE_DESC desc = {};
	desc.NumParameters = 4;
	desc.pParameters = parameters;
	ID3DBlob *blob = nullptr, *errors = nullptr;
	bool made = SUCCEEDED(device->host.serializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)) &&
	            SUCCEEDED(device->handle->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature),
	                reinterpret_cast<void **>(&pipeline->signature)));
	Release(blob);
	Release(errors);
	if (made)
	{
		D3D12_COMPUTE_PIPELINE_STATE_DESC info = {};
		info.pRootSignature = pipeline->signature;
		info.CS = {MODEL_SKIN_CS, sizeof(MODEL_SKIN_CS)};
		made = SUCCEEDED(device->handle->CreateComputePipelineState(&info, __uuidof(ID3D12PipelineState), reinterpret_cast<void **>(&pipeline->handle)));
	}
	if (!made)
		DestroySkinPipeline(pipeline, device);
	return made;
}

void DestroySkinPipeline(SkinPipeline *pipeline, Device *)
{
	Release(pipeline->handle);
	Release(pipeline->signature);
}

// (a buffer is in the common state again after each submission)
void BeginSkinning(const Device *, Commands commands, const Buffer *out, bool copies)
{
	Turn(commands, out, D3D12_RESOURCE_STATE_COMMON, copies ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
}

void CopySkinned(const Device *, Commands commands, const Constants &from, uint32_t fromOffset, const Buffer *out, uint32_t offset, uint32_t size)
{
	commands->CopyBufferRegion(out->handle, offset, from.buffer->handle, from.offset + fromOffset, size);
}

void BeginSkinJobs(const Device *, Commands commands, const SkinPipeline *pipeline, const Buffer *out, bool copies)
{
	if (copies)
		Turn(commands, out, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
	commands->SetComputeRootSignature(pipeline->signature);
	commands->SetPipelineState(pipeline->handle);
}

bool BindSkinPage(CommandContext *, Commands commands, const SkinPipeline *, const Buffer *page, const Constants &bones, uint32_t, const Buffer *out)
{
	commands->SetComputeRootShaderResourceView(1, page->address);
	commands->SetComputeRootShaderResourceView(2, bones.buffer->address + bones.offset);
	commands->SetComputeRootUnorderedAccessView(3, out->address);
	return true;
}

void DispatchSkinJob(const Device *, Commands commands, const SkinPipeline *, const SkinJob &job)
{
	commands->SetComputeRoot32BitConstants(0, 4, &job, 0);
	commands->Dispatch((job.count + 63) / 64, 1, 1);
}

void EndSkinning(const Device *, Commands commands, const Buffer *out, bool jobs)
{
	Turn(commands, out, jobs ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
}

}  // namespace gfx
#endif  // T6_D3D12
