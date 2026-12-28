// enhanced/include/enhanced/gfx_vk/vk_buffer.h: the engine's vertex and index buffers (docs/vulkan-renderer.md, "Static
// geometry", "Dynamic geometry"; an engine ID3D11Buffer pointer holds an EngineBuffer from here).
//
// Static buffers (a zone's vertex and index data, Load_VertexBuffer / Load_IndexBuffer) are device-local and filled
// once through staging. Dynamic ones (D3D11_USAGE_DYNAMIC: the frame's 2D and effect geometry, the skinned vertices)
// are written by the CPU the way the engine maps them: a map with WRITE_DISCARD wants memory the GPU is not reading,
// which Direct3D gives by renaming the buffer; here a dynamic buffer has DYNAMIC_REGIONS copies in one persistently
// mapped VkBuffer, a discard moves on to the next copy, and a draw binds the buffer at the current copy's offset
// (EngineBufferOffset). WRITE_NO_OVERWRITE stays in the current copy. A copy is taken again only once the frames
// that used it have finished (frames before the one before the current, BeginFrame having waited for those); a frame
// that discards one buffer more often than that allows gets no memory (null) instead of memory the GPU may be reading,
// and the store counts it.
//
// Static buffers up to BUFFER_PAGE_SIZE / 2 share pages (P0226): one VkBuffer or ID3D12Resource holds many of them, so a
// draw reaches its geometry by a first index and a base vertex (BaseVertex) and the next one needs no buffer bound.
//
// Releases are deferred to the end of the frame they happen in, as for textures. Freestanding: no C++ library.
#pragma once
#ifdef T6_EXPLICIT
#include "enhanced/gfx_vk/vk_resources.h"

namespace gfx {

enum : uint32_t { BUFFER_POOL_SIZE = 65536, BUFFER_RELEASE_QUEUE = 8192, DYNAMIC_REGIONS = 8 };
// Vertex data starts at a multiple of every stride a first stream has (32, 36 and 44 bytes): the same vertex 0 for all.
enum : uint32_t { BUFFER_PAGE_SIZE = 32u << 20, BUFFER_PAGES = 64, BUFFER_NO_PAGE = 0xFFFFFFFFu, VERTEX_DATA_ALIGNMENT = 3168 };

enum EngineBufferUse : uint32_t
{
	ENGINE_VERTEX_BUFFER,
	ENGINE_INDEX_BUFFER,  // 16-bit indices
};

struct EngineBuffer
{
	Buffer buffer;
	uint32_t size;                          // what the engine asked for: one copy
	uint32_t regions;                       // 1 for a static buffer
	uint32_t region;                        // the copy being written and drawn from
	uint32_t regionFrame[DYNAMIC_REGIONS];  // the frame each copy was last taken in
	bool regionTaken[DYNAMIC_REGIONS];      // whether it has been taken at all (every frame number is a real frame)
	EngineBufferUse use;
	bool dynamic;
	uint32_t page;                          // the page it is a part of (`buffer` is then the page's), or BUFFER_NO_PAGE
	uint32_t range;                         // its piece of the page
	uint32_t base;                          // where that starts
	uint32_t vertexStep;                    // the world's vertices (WorldVertexOffset): their size, else 0
};

// Where vertices the engine has at `offset` of the world's first stream are in `buffer`. The map compiler puts each group of
// them at a multiple of 16 bytes; the GPU's copy has it at the next multiple of a vertex's size (P0226, enhanced/gfx_d3d/
// r_bsp.cpp), so one binding reaches every group. The groups stay in order and apart: what is rounded up only moves on.
inline uint32_t WorldVertexOffset(const EngineBuffer *buffer, uint32_t offset)
{
	return buffer != nullptr && buffer->vertexStep != 0 ? (offset + buffer->vertexStep - 1) / buffer->vertexStep * buffer->vertexStep : offset;
}

// Pieces of a page in address order, used and free.
struct PageRange
{
	uint32_t offset, size;
	uint32_t previous, next;
	bool free;
};

struct BufferPage
{
	Buffer buffer;
	EngineBufferUse use;
	uint32_t first;                         // its first range
	uint32_t used;                          // ranges in use
};

struct ReleasedBuffer
{
	EngineBuffer *buffer;
	uint32_t frame;
};

struct BufferStore
{
	Resources *resources;
	volatile int lock;
	EngineBuffer buffers[BUFFER_POOL_SIZE];
	BufferPage pages[BUFFER_PAGES];
	PageRange ranges[BUFFER_POOL_SIZE * 2 + BUFFER_PAGES];  // never more: a used piece leaves at most one free one after it
	uint32_t freeRange;                     // the unused ones, chained through `next`
	uint32_t freeBuffers[BUFFER_POOL_SIZE];
	uint32_t freeCount;
	ReleasedBuffer released[BUFFER_RELEASE_QUEUE];
	uint32_t releasedCount;
	uint32_t refusedDiscards;               // maps refused for want of a free copy
};

void InitBufferStore(BufferStore *store, Resources *resources);
// The GPU must be idle: destroys every buffer still alive.
void DestroyBufferStore(BufferStore *store);

// A buffer of `size` bytes, static (filled from `initial`, which must then not be null) or dynamic (empty).
EngineBuffer *CreateEngineBuffer(BufferStore *store, uint32_t size, EngineBufferUse use, bool dynamic, const void *initial);

// A static vertex buffer the GPU itself fills (vk_skin.h): its contents are undefined until then.
EngineBuffer *CreateGpuVertexBuffer(BufferStore *store, uint32_t size);

// Map: the start of the copy to write in `frame` (the engine adds its own offset). A discard moves to the next copy;
// null when that copy may still be in use, or for a static buffer.
void *MapEngineBuffer(BufferStore *store, EngineBuffer *buffer, bool discard, uint32_t frame);
// Where the current copy starts in the VkBuffer: the offset to bind it at.
inline DeviceSize EngineBufferOffset(const EngineBuffer *buffer)
{
	return static_cast<DeviceSize>(buffer->region) * buffer->size + buffer->base;
}

// The vertices to skip so that every stream can be bound near its buffer's start: the most that all of them allow. Taking
// `count` * stride from each stream's offset and drawing with a base vertex of `count` more reads the same vertices.
template <class Offset>
inline uint32_t BaseVertex(const Offset *offsets, const uint32_t *strides, uint32_t streams)
{
	uint32_t vertices = 0xFFFFFFFFu;
	for (uint32_t i = 0; i < streams; ++i)
		if (strides[i] != 0 && offsets[i] / strides[i] < vertices)
			vertices = static_cast<uint32_t>(offsets[i] / strides[i]);
	return vertices != 0xFFFFFFFFu ? vertices : 0;
}

void ReleaseEngineBuffer(BufferStore *store, EngineBuffer *buffer, uint32_t frame);
void CollectReleasedBuffers(BufferStore *store, uint32_t finishedFrame);
uint32_t LiveBufferCount(const BufferStore *store);

}  // namespace gfx
#endif  // T6_EXPLICIT
