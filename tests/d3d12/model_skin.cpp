// tests/d3d12/model_skin.cpp: the Direct3D 12 renderer's skinning shader (tools/shaders/model_skin.hlsl, as compiled into
// the game) on Microsoft's own Direct3D 12, WARP: every vertex must be the CPU reference's, bit for bit
// (tests/vulkan/skin_reference.h, which tests/enhanced/test_model_skin.py checks against the game's code).
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <cstdio>
#include <vector>
#include "../vulkan/skin_reference.h"
#include "enhanced/gfx_dx12/model_skin_dxbc.h"

namespace {

void Must(HRESULT result, const char *what)
{
	if (SUCCEEDED(result))
		return;
	std::printf("FAIL %s: %08lx\n", what, static_cast<unsigned long>(result));
	std::exit(1);
}

ID3D12Device *device;

ID3D12Resource *Make(D3D12_HEAP_TYPE type, UINT64 size, const void *data)
{
	D3D12_HEAP_PROPERTIES heap = {};
	heap.Type = type;
	D3D12_RESOURCE_DESC desc = {};
	desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
	desc.Width = size;
	desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
	desc.SampleDesc.Count = 1;
	desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
	desc.Flags = type == D3D12_HEAP_TYPE_DEFAULT ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
	ID3D12Resource *buffer;
	Must(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
		type == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ : type == D3D12_HEAP_TYPE_READBACK ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_COMMON,
		nullptr, IID_PPV_ARGS(&buffer)), "buffer");
	if (data != nullptr)
	{
		void *mapped;
		Must(buffer->Map(0, nullptr, &mapped), "map");
		memcpy(mapped, data, size);
		buffer->Unmap(0, nullptr);
	}
	return buffer;
}

}  // namespace

int main()
{
	IDXGIFactory4 *factory;
	IDXGIAdapter *warp;
	Must(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "factory");
	Must(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)), "WARP");
	Must(D3D12CreateDevice(warp, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)), "device");

	uint32_t seed = 777;
	auto random = [&seed]() { return seed = seed * 1664525u + 1013904223u; };
	auto real = [&](float range) { return (static_cast<float>(random() >> 8) / 8388608.0f - 1.0f) * range; };
	const uint32_t BONES = 100, COUNT = 50001, FIRST = 7, FIRST_BONE = 3, FIRST_OUT = 11;
	std::vector<SkinInput> models(FIRST + COUNT);
	std::vector<float> bones((FIRST_BONE + BONES) * 12);
	for (size_t i = 0; i < bones.size(); ++i)
		bones[i] = real(i % 12 < 9 ? 1.0f : 5000.0f);
	for (SkinInput &v : models)
	{
		for (float &x : v.xyz)
			x = real(100.0f);
		v.sign = random() & 256 ? 1.0f : -1.0f;
		v.color = random(), v.texCoord = random(), v.normal = random(), v.tangent = random();
		v.bones = (random() >> 8) % BONES;
		v.weights = v.lastWeight = 0;
		const uint32_t others = (random() >> 8) % 4;
		for (uint32_t i = 1; i <= others; ++i)
		{
			v.bones |= (random() >> 8) % BONES << (8 * i);
			const uint32_t weight = (random() >> 8) % 21845;
			if (i < 3)
				v.weights |= weight << (16 * (i - 1));
			else
				v.lastWeight = weight;
		}
	}

	// as dx_skin.cpp's CreateSkinPipeline
	D3D12_ROOT_PARAMETER parameters[4] = {};
	parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
	parameters[0].Constants = {0, 0, 4};
	parameters[1].ParameterType = parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
	parameters[2].Descriptor.ShaderRegister = 1;
	parameters[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
	D3D12_ROOT_SIGNATURE_DESC desc = {};
	desc.NumParameters = 4;
	desc.pParameters = parameters;
	ID3DBlob *blob, *errors;
	ID3D12RootSignature *signature;
	Must(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors), "root signature");
	Must(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&signature)), "root signature");
	D3D12_COMPUTE_PIPELINE_STATE_DESC info = {};
	info.pRootSignature = signature;
	info.CS = {MODEL_SKIN_CS, sizeof(MODEL_SKIN_CS)};
	ID3D12PipelineState *pipeline;
	Must(device->CreateComputePipelineState(&info, IID_PPV_ARGS(&pipeline)), "the skinning pipeline");

	D3D12_COMMAND_QUEUE_DESC queueDesc = {};
	ID3D12CommandQueue *queue;
	ID3D12CommandAllocator *allocator;
	ID3D12GraphicsCommandList *list;
	ID3D12Fence *fence;
	Must(device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue)), "queue");
	Must(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)), "allocator");
	Must(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, pipeline, IID_PPV_ARGS(&list)), "list");
	Must(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "fence");
	const UINT64 size = (FIRST_OUT + COUNT) * 32ull;
	ID3D12Resource *in = Make(D3D12_HEAP_TYPE_UPLOAD, models.size() * 44, models.data()), *palette = Make(D3D12_HEAP_TYPE_UPLOAD, bones.size() * 4, bones.data()),
	               *out = Make(D3D12_HEAP_TYPE_DEFAULT, size, nullptr), *back = Make(D3D12_HEAP_TYPE_READBACK, size, nullptr);
	D3D12_RESOURCE_BARRIER turn = {};
	turn.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	turn.Transition = {out, 0, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS};
	list->ResourceBarrier(1, &turn);
	list->SetComputeRootSignature(signature);
	const uint32_t job[4] = {FIRST, FIRST_BONE, FIRST_OUT, COUNT};
	list->SetComputeRoot32BitConstants(0, 4, job, 0);
	list->SetComputeRootShaderResourceView(1, in->GetGPUVirtualAddress());
	list->SetComputeRootShaderResourceView(2, palette->GetGPUVirtualAddress());
	list->SetComputeRootUnorderedAccessView(3, out->GetGPUVirtualAddress());
	list->Dispatch((COUNT + 63) / 64, 1, 1);
	turn.Transition = {out, 0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE};
	list->ResourceBarrier(1, &turn);
	list->CopyResource(back, out);
	Must(list->Close(), "close");
	ID3D12CommandList *const lists[] = {list};
	queue->ExecuteCommandLists(1, lists);
	Must(queue->Signal(fence, 1), "signal");
	Must(fence->SetEventOnCompletion(1, nullptr), "wait");
	void *mapped;
	Must(back->Map(0, nullptr, &mapped), "map");
	const SkinOutput *got = static_cast<const SkinOutput *>(mapped) + FIRST_OUT;
	uint32_t wrong = 0;
	for (uint32_t i = 0; i < COUNT; ++i)
	{
		SkinOutput expected;
		SkinVertex(models[FIRST + i], &bones[FIRST_BONE * 12], &expected);
		if (memcmp(&expected, &got[i], 32) != 0 && wrong++ < 3)
			std::printf("vertex %u: %.9g %.9g %.9g %08x %08x, not %.9g %.9g %.9g %08x %08x\n", i, got[i].xyz[0], got[i].xyz[1], got[i].xyz[2],
				got[i].normal, got[i].tangent, expected.xyz[0], expected.xyz[1], expected.xyz[2], expected.normal, expected.tangent);
	}
	std::printf("%s %u vertices, %u different\n", wrong == 0 ? "ok  " : "FAIL", COUNT, wrong);
	return wrong != 0;
}
