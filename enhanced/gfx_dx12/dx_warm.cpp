// enhanced/gfx_dx12/dx_warm.cpp: pipelines made before something is drawn with them (dx_warm.h).
#ifdef T6_D3D12
#include "enhanced/gfx_dx12/dx_warm.h"
#include "enhanced/gfx_vk/vk_lock.h"
#include "enhanced/gfx_vk/vk_shader.h"
#include "enhanced/enhanced_files.h"

#include <string.h>

// (tools/recon's windows.h has only what the game's own code uses)
#ifndef FILE_BEGIN
#define FILE_BEGIN 0
#define OPEN_EXISTING 3
#define GENERIC_READ 0x80000000u
#define THREAD_PRIORITY_BELOW_NORMAL (-1)
extern "C" __declspec(dllimport) BOOL WINAPI ReadFile(HANDLE file, void *data, DWORD size, DWORD *read, void *overlapped);
extern "C" __declspec(dllimport) unsigned long long WINAPI GetTickCount64();
extern "C" __declspec(dllimport) DWORD WINAPI SetFilePointer(HANDLE file, long to, long *high, DWORD from);
#endif

namespace gfx {
namespace {

enum : uint32_t
{
	WARM_RECORDS = 8192, WARM_LAYOUTS = 512,
	WARM_TABLE = WARM_RECORDS * 2, SHADER_TABLE = SHADER_POOL_SIZE * 2,
	WARM_MAGIC = 0x31573654,       // "T6W1": another layout of the file has another number
	LOOK_EVERY_MS = 200,           // for shaders loaded since
	SAVE_AFTER_MS = 5000,          // without a new pipeline
};

// A shader by the checksum its container carries, which is the same in every run.
struct Checksum
{
	uint32_t words[4];
};

struct WarmLayout
{
	uint32_t attributeCount;
	VertexAttribute attributes[PIPELINE_MAX_VERTEX_ATTRIBUTES];
};

// What a pipeline is made of, all plain values with no padding: it is compared, and kept in the file, byte for byte.
struct WarmKey
{
	Checksum vertex, pixel;        // zeros: no pixel shader
	uint32_t layout;               // of the layouts
	uint32_t records;              // the shaders are the ones with records (dxbc_records.h)
	uint32_t topology, stateBits0, stateBits1, stencilWriteMask;
	int32_t depthBias;
	float depthBiasSlope;
	PassFormats pass;
};
static_assert(sizeof(WarmKey) == 64 + sizeof(PassFormats), "no padding");

enum WarmState : uint32_t { WARM_IDLE, WARM_MAKING, WARM_READY, WARM_TAKEN };

struct WarmRecord
{
	uint32_t state;
	ID3D12PipelineState *pipeline;  // READY
};

struct FileHeader
{
	uint32_t magic, keySize, layoutSize, layouts, records;
};

uint32_t Mix(const void *data, size_t size)
{
	uint32_t hash = 2166136261u;
	const uint8_t *p = static_cast<const uint8_t *>(data);
	for (size_t at = 0; at + 4 <= size; at += 4)
	{
		uint32_t word;
		memcpy(&word, p + at, 4);
		hash = (hash ^ word) * 16777619u;
		hash ^= hash >> 15;
	}
	return hash;
}

bool Same(const Checksum &a, const Checksum &b) { return memcmp(&a, &b, sizeof(a)) == 0; }
bool None(const Checksum &sum) { return (sum.words[0] | sum.words[1] | sum.words[2] | sum.words[3]) == 0; }

Checksum Name(const ShaderCode *code)
{
	Checksum sum = {};
	if (code != nullptr)
		memcpy(&sum, code->code + 4, sizeof(sum));
	return sum;
}

}  // namespace

struct PipelineWarmer
{
	const PipelineLayout *layout;
	ShaderStore *shaders;
	HANDLE thread;
	volatile bool stop;
	volatile int lock;              // everything below but `found`, which is the thread's own
	uint32_t recordCount, layoutCount;
	uint32_t made, used;            // in advance; and of those, drawn with
	bool changed;                   // since the file
	unsigned long long changedAt;
	WarmKey keys[WARM_RECORDS];
	WarmRecord records[WARM_RECORDS];
	uint32_t table[WARM_TABLE];     // records by their key, a number above; 0 is free
	WarmLayout layouts[WARM_LAYOUTS];
	uint32_t found[SHADER_TABLE];   // the loaded shaders by checksum, a pool slot above
	wchar_t path[600];
};

namespace {

// The key's record, or where it would go in the table.
uint32_t Find(const PipelineWarmer *warmer, const WarmKey &key, uint32_t *slot)
{
	*slot = Mix(&key, sizeof(key)) & (WARM_TABLE - 1);
	for (; warmer->table[*slot] != 0; *slot = (*slot + 1) & (WARM_TABLE - 1))
		if (memcmp(&warmer->keys[warmer->table[*slot] - 1], &key, sizeof(key)) == 0)
			return warmer->table[*slot];
	return 0;
}

bool Add(PipelineWarmer *warmer, const WarmKey &key, WarmState state)
{
	uint32_t slot;
	if (Find(warmer, key, &slot) != 0 || warmer->recordCount == WARM_RECORDS)
		return false;
	warmer->keys[warmer->recordCount] = key;
	warmer->records[warmer->recordCount] = {state, nullptr};
	warmer->table[slot] = ++warmer->recordCount;
	return true;
}

// The layout's number, WARM_LAYOUTS when there is no room for another.
uint32_t LayoutNumber(PipelineWarmer *warmer, const VertexLayout *layout)
{
	WarmLayout mine;
	memset(&mine, 0, sizeof(mine));
	mine.attributeCount = layout->attributeCount;
	memcpy(mine.attributes, layout->attributes, sizeof(VertexAttribute) * layout->attributeCount);
	for (uint32_t i = 0; i < warmer->layoutCount; ++i)
		if (memcmp(&warmer->layouts[i], &mine, sizeof(mine)) == 0)
			return i;
	if (warmer->layoutCount == WARM_LAYOUTS)
		return WARM_LAYOUTS;
	warmer->layouts[warmer->layoutCount] = mine;
	return warmer->layoutCount++;
}

bool ReadAll(HANDLE file, void *data, uint32_t size)
{
	DWORD read = 0;
	return ReadFile(file, data, size, &read, nullptr) && read == size;
}

bool WriteAll(HANDLE file, const void *data, uint32_t size)
{
	DWORD written = 0;
	return WriteFile(file, data, size, &written, nullptr) && written == size;
}

void Load(PipelineWarmer *warmer)
{
	const HANDLE file = CreateFileW(warmer->path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (file == INVALID_HANDLE_VALUE)
		return;
	FileHeader header;
	bool good = ReadAll(file, &header, sizeof(header)) && header.magic == WARM_MAGIC && header.keySize == sizeof(WarmKey) &&
		header.layoutSize == sizeof(WarmLayout) && header.layouts <= WARM_LAYOUTS && header.records <= WARM_RECORDS &&
		ReadAll(file, warmer->layouts, header.layouts * static_cast<uint32_t>(sizeof(WarmLayout)));
	for (uint32_t i = 0; good && i < header.layouts; ++i)
	{
		WarmLayout &layout = warmer->layouts[i];
		good = layout.attributeCount <= PIPELINE_MAX_VERTEX_ATTRIBUTES;
		for (VertexAttribute &attribute : layout.attributes)
			attribute.name[sizeof(attribute.name) - 1] = 0;
	}
	for (uint32_t i = 0; good && i < header.records; ++i)
	{
		WarmKey key;
		good = ReadAll(file, &key, sizeof(key));
		if (good && key.layout < header.layouts && key.pass.colorCount <= CONTEXT_MAX_COLOR_TARGETS && !None(key.vertex))
			Add(warmer, key, WARM_IDLE);
	}
	if (good)
		warmer->layoutCount = header.layouts;
	else
	{
		warmer->recordCount = warmer->layoutCount = 0;
		memset(warmer->table, 0, sizeof(warmer->table));
	}
	CloseHandle(file);
}

// The thread. The records only ever grow at the end, so what is there when the lock is let go stays as it is.
void Save(PipelineWarmer *warmer)
{
	FileHeader header = {WARM_MAGIC, sizeof(WarmKey), sizeof(WarmLayout), 0, 0};
	{
		Lock lock(&warmer->lock);
		header.layouts = warmer->layoutCount;
		header.records = warmer->recordCount;
		warmer->changed = false;
	}
	const HANDLE file = CreateFileW(warmer->path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (file == INVALID_HANDLE_VALUE)
		return;
	// (the header last: a file cut short has none, and is read as nothing)
	const FileHeader blank = {};
	if (WriteAll(file, &blank, sizeof(blank)) && WriteAll(file, warmer->layouts, header.layouts * static_cast<uint32_t>(sizeof(WarmLayout))) &&
	    WriteAll(file, warmer->keys, header.records * static_cast<uint32_t>(sizeof(WarmKey))) &&
	    SetFilePointer(file, 0, nullptr, FILE_BEGIN) == 0)
		WriteAll(file, &header, sizeof(header));
	CloseHandle(file);
}

// A loaded shader's pool slot, SHADER_POOL_SIZE when it isn't loaded.
uint32_t FindShader(const PipelineWarmer *warmer, const Checksum &sum, bool records)
{
	for (uint32_t slot = Mix(&sum, sizeof(sum)) & (SHADER_TABLE - 1); warmer->found[slot] != 0; slot = (slot + 1) & (SHADER_TABLE - 1))
	{
		const Shader &shader = warmer->shaders->shaders[warmer->found[slot] - 1];
		if (Same(Name(records ? shader.modelModule : shader.module), sum))
			return warmer->found[slot] - 1;
	}
	return SHADER_POOL_SIZE;
}

// The store's lock is held: every shader in it by its checksum and by its rewritten one's.
void FindShaders(PipelineWarmer *warmer)
{
	memset(warmer->found, 0, sizeof(warmer->found));
	uint32_t count = 0;
	for (uint32_t i = 0; i < SHADER_POOL_SIZE && count < SHADER_TABLE - SHADER_TABLE / 4; ++i)
	{
		const Shader &shader = warmer->shaders->shaders[i];
		if (shader.id == 0)
			continue;
		const ShaderCode *const codes[] = {shader.module, shader.modelModule};
		for (const ShaderCode *code : codes)
		{
			if (code == nullptr)
				continue;
			const Checksum sum = Name(code);
			uint32_t slot = Mix(&sum, sizeof(sum)) & (SHADER_TABLE - 1);
			while (warmer->found[slot] != 0)
				slot = (slot + 1) & (SHADER_TABLE - 1);
			warmer->found[slot] = i + 1;
			++count;
		}
	}
}

ShaderCode *Copy(const ShaderCode *code)
{
	const size_t size = sizeof(ShaderCode) + code->size;
	ShaderCode *const copy = static_cast<ShaderCode *>(HeapAlloc(GetProcessHeap(), 0, size));
	if (copy != nullptr)
		memcpy(copy, code, size);
	return copy;
}

// One record's pipeline, if its shaders are loaded and nothing was drawn with it yet; or let go, if they are gone.
// `found` is of the store after `loads` and `releases`. False when a shader was released since: what it says may be gone.
bool Warm(PipelineWarmer *warmer, uint32_t index, uint64_t loads, uint32_t releases)
{
	const WarmKey &key = warmer->keys[index];
	WarmRecord &record = warmer->records[index];
	ShaderCode *vertex = nullptr, *pixel = nullptr;
	{
		Lock storeLock(&warmer->shaders->lock);
		if (warmer->shaders->releases != releases)
			return false;
		const uint32_t vs = FindShader(warmer, key.vertex, key.records != 0);
		const uint32_t ps = None(key.pixel) ? 0 : FindShader(warmer, key.pixel, key.records != 0);
		const bool loaded = vs != SHADER_POOL_SIZE && ps != SHADER_POOL_SIZE;
		Lock lock(&warmer->lock);
		if (!loaded && warmer->shaders->lastId != loads)
			return true;  // it may have been loaded since: the next look tells
		if (!loaded)
		{
			// (a pipeline drawn with is the table's, which lets it go when no frame can be using it)
			Release(record.pipeline);
			record.state = WARM_IDLE;
			return true;
		}
		if (record.state != WARM_IDLE)
			return true;
		record.state = WARM_MAKING;
		const auto code = [&](uint32_t slot) { return key.records != 0 ? warmer->shaders->shaders[slot].modelModule : warmer->shaders->shaders[slot].module; };
		vertex = Copy(code(vs));
		pixel = None(key.pixel) ? nullptr : Copy(code(ps));
	}
	ID3D12PipelineState *pipeline = nullptr;
	if (vertex != nullptr && (pixel != nullptr || None(key.pixel)))
	{
		VertexLayout layout = {};
		layout.attributeCount = warmer->layouts[key.layout].attributeCount;
		memcpy(layout.attributes, warmer->layouts[key.layout].attributes, sizeof(layout.attributes));
		PipelineDesc desc;
		memset(&desc, 0, sizeof(desc));
		desc.vertexId = key.records != 0 ? static_cast<uint64_t>(MODEL_VARIANT_ID) : 0;
		desc.topology = key.topology;
		desc.stateBits0 = key.stateBits0;
		desc.stateBits1 = key.stateBits1;
		desc.stencilWriteMask = key.stencilWriteMask;
		desc.depthBias = key.depthBias;
		desc.depthBiasSlope = key.depthBiasSlope;
		desc.pass = key.pass;
		if (!CreatePipeline(warmer->layout, &desc, vertex, pixel, &layout, &pipeline))
			pipeline = nullptr;
	}
	if (vertex != nullptr)
		HeapFree(GetProcessHeap(), 0, vertex);
	if (pixel != nullptr)
		HeapFree(GetProcessHeap(), 0, pixel);
	Lock lock(&warmer->lock);
	if (record.state != WARM_MAKING)
	{
		Release(pipeline);  // a draw didn't wait for it
		return true;
	}
	record.pipeline = pipeline;
	record.state = pipeline != nullptr ? WARM_READY : WARM_TAKEN;
	warmer->made += pipeline != nullptr;
	return true;
}

DWORD WINAPI WarmThread(void *argument)
{
	PipelineWarmer *const warmer = static_cast<PipelineWarmer *>(argument);
	ShaderStore *const shaders = warmer->shaders;
	uint64_t loads = 0;
	uint32_t releases = 0;
	while (!warmer->stop)
	{
		Sleep(LOOK_EVERY_MS);
		if (__atomic_load_n(&shaders->lastId, __ATOMIC_RELAXED) != loads || __atomic_load_n(&shaders->releases, __ATOMIC_RELAXED) != releases)
		{
			{
				Lock lock(&shaders->lock);
				loads = shaders->lastId;
				releases = shaders->releases;
				FindShaders(warmer);
			}
			const uint32_t count = __atomic_load_n(&warmer->recordCount, __ATOMIC_ACQUIRE);
			for (uint32_t i = 0; i < count && !warmer->stop; ++i)
				if (!Warm(warmer, i, loads, releases))
				{
					loads = 0;  // look again
					break;
				}
		}
		if (warmer->changed && GetTickCount64() - warmer->changedAt > SAVE_AFTER_MS)
			Save(warmer);
	}
	return 0;
}

}  // namespace

PipelineWarmer *StartPipelineWarmer(const PipelineLayout *layout, ShaderStore *shaders)
{
	PipelineWarmer *const warmer = static_cast<PipelineWarmer *>(VirtualAlloc(nullptr, sizeof(PipelineWarmer), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
	if (warmer == nullptr)
		return nullptr;
	warmer->layout = layout;
	warmer->shaders = shaders;
	// beside the DLL, and named after it: each of the games has its own
	DWORD length = GetModuleFileNameW(GetModuleHandleW(T6_ENHANCED_DLL), warmer->path, 520);
	const wchar_t ending[] = L"_d3d12.pipelines";
	if (length > 4 && length < 520)
	{
		memcpy(warmer->path + length - 4, ending, sizeof(ending));  // for ".dll"
		Load(warmer);
		warmer->thread = CreateThread(nullptr, 0, WarmThread, warmer, 0, nullptr);
	}
	if (warmer->thread == nullptr)
	{
		VirtualFree(warmer, 0, MEM_RELEASE);
		return nullptr;
	}
	SetThreadPriority(warmer->thread, THREAD_PRIORITY_BELOW_NORMAL);
	return warmer;
}

void StopPipelineWarmer(PipelineWarmer *warmer)
{
	if (warmer == nullptr)
		return;
	warmer->stop = true;
	WaitForSingleObject(warmer->thread, INFINITE);
	CloseHandle(warmer->thread);
	if (warmer->changed)
		Save(warmer);
	for (uint32_t i = 0; i < warmer->recordCount; ++i)
		Release(warmer->records[i].pipeline);
	VirtualFree(warmer, 0, MEM_RELEASE);
}

ID3D12PipelineState *TakeWarmPipeline(PipelineWarmer *warmer, const PipelineDesc *desc, const ShaderCode *vertex, const ShaderCode *pixel,
	const VertexLayout *layout)
{
	WarmKey key;
	memset(&key, 0, sizeof(key));
	key.vertex = Name(vertex);
	key.pixel = Name(pixel);
	key.records = (desc->vertexId & MODEL_VARIANT_ID) != 0;
	key.topology = desc->topology;
	key.stateBits0 = desc->stateBits0;
	key.stateBits1 = desc->stateBits1;
	key.stencilWriteMask = desc->stencilWriteMask;
	key.depthBias = desc->depthBias;
	key.depthBiasSlope = desc->depthBiasSlope;
	key.pass = desc->pass;
	Lock lock(&warmer->lock);
	key.layout = LayoutNumber(warmer, layout);
	if (key.layout == WARM_LAYOUTS)
		return nullptr;
	uint32_t slot;
	const uint32_t number = Find(warmer, key, &slot);
	if (number == 0)
	{
		if (Add(warmer, key, WARM_TAKEN))
		{
			warmer->changed = true;
			warmer->changedAt = GetTickCount64();
		}
		return nullptr;
	}
	WarmRecord &record = warmer->records[number - 1];
	record.state = WARM_TAKEN;
	if (record.pipeline == nullptr)
		return nullptr;
	++warmer->used;
	// (kept here too: another vertex declaration of the same contents asks for the same one)
	record.pipeline->AddRef();
	return record.pipeline;
}

}  // namespace gfx
#endif  // T6_D3D12
