// enhanced/gfx_vk/vk_buffer.cpp: the engine's vertex and index buffers (vk_buffer.h).
#ifdef T6_EXPLICIT
#include "enhanced/gfx_vk/vk_buffer.h"
#include "enhanced/gfx_vk/vk_lock.h"

#include <string.h>

namespace gfx {
namespace {

// A copy can be written in `frame` if it was never taken, or was last taken two or more frames ago (those frames have
// left the GPU once the current one began). Frame numbers wrap: compared by difference.
bool CopyFree(const EngineBuffer *buffer, uint32_t region, uint32_t frame)
{
	return !buffer->regionTaken[region]
		|| static_cast<int32_t>(frame - buffer->regionFrame[region]) >= static_cast<int32_t>(FRAME_SLOTS);
}

uint32_t TakeRange(BufferStore *store, uint32_t offset, uint32_t size, uint32_t previous, uint32_t next, bool free)
{
	const uint32_t index = store->freeRange;
	store->freeRange = store->ranges[index].next;
	store->ranges[index] = {offset, size, previous, next, free};
	if (previous != BUFFER_NO_PAGE)
		store->ranges[previous].next = index;
	if (next != BUFFER_NO_PAGE)
		store->ranges[next].previous = index;
	return index;
}

void DropRange(BufferStore *store, uint32_t index)
{
	const PageRange range = store->ranges[index];
	if (range.previous != BUFFER_NO_PAGE)
		store->ranges[range.previous].next = range.next;
	if (range.next != BUFFER_NO_PAGE)
		store->ranges[range.next].previous = range.previous;
	store->ranges[index].next = store->freeRange;
	store->freeRange = index;
}

uint32_t RangeSize(uint32_t size, EngineBufferUse use)
{
	const uint32_t alignment = use == ENGINE_INDEX_BUFFER ? 16u : static_cast<uint32_t>(VERTEX_DATA_ALIGNMENT);
	return (size + alignment - 1) / alignment * alignment;
}

// A piece of a page for `buffer`: the first that fits, on a new page when none does. False when there is no page to make.
bool TakePiece(BufferStore *store, EngineBuffer *buffer)
{
	const uint32_t size = RangeSize(buffer->size, buffer->use);
	uint32_t empty = BUFFER_PAGES;
	for (uint32_t p = 0; p < BUFFER_PAGES; ++p)
	{
		BufferPage &page = store->pages[p];
		if (page.buffer.handle == nullptr)
		{
			empty = empty == BUFFER_PAGES ? p : empty;
			continue;
		}
		if (page.use != buffer->use)
			continue;
		for (uint32_t r = page.first; r != BUFFER_NO_PAGE; r = store->ranges[r].next)
		{
			if (!store->ranges[r].free || store->ranges[r].size < size)
				continue;
			PageRange &range = store->ranges[r];
			if (range.size > size)
				TakeRange(store, range.offset + size, range.size - size, r, range.next, true);
			range.size = size;
			range.free = false;
			++page.used;
			buffer->buffer = page.buffer;
			buffer->page = p;
			buffer->range = r;
			buffer->base = range.offset;
			return true;
		}
	}
	if (empty == BUFFER_PAGES)
		return false;
	BufferPage &page = store->pages[empty];
	BufferDesc desc = {};
	desc.size = BUFFER_PAGE_SIZE;
	desc.usage = buffer->use == ENGINE_INDEX_BUFFER ? BUFFER_USE_INDICES : BUFFER_USE_VERTICES;
	desc.kind = BUFFER_STATIC;
	if (!CreateBuffer(store->resources, &desc, &page.buffer))
	{
		memset(&page, 0, sizeof(page));
		return false;
	}
	page.use = buffer->use;
	page.used = 0;
	page.first = TakeRange(store, 0, BUFFER_PAGE_SIZE, BUFFER_NO_PAGE, BUFFER_NO_PAGE, true);
	return TakePiece(store, buffer);
}

void ReturnPiece(BufferStore *store, const EngineBuffer *buffer)
{
	BufferPage &page = store->pages[buffer->page];
	const uint32_t index = buffer->range;
	store->ranges[index].free = true;
	// joined with a free neighbour on either side (the first range stays the page's first)
	const uint32_t next = store->ranges[index].next, previous = store->ranges[index].previous;
	if (next != BUFFER_NO_PAGE && store->ranges[next].free)
	{
		store->ranges[index].size += store->ranges[next].size;
		DropRange(store, next);
	}
	if (previous != BUFFER_NO_PAGE && store->ranges[previous].free)
	{
		store->ranges[previous].size += store->ranges[index].size;
		DropRange(store, index);
	}
	if (--page.used == 0)
	{
		DropRange(store, page.first);
		DestroyBuffer(store->resources, &page.buffer);
		memset(&page, 0, sizeof(page));
	}
}

void GiveBack(BufferStore *store, EngineBuffer *buffer)
{
	if (buffer->page != BUFFER_NO_PAGE)
		ReturnPiece(store, buffer);
	else
		DestroyBuffer(store->resources, &buffer->buffer);
	memset(buffer, 0, sizeof(*buffer));
	store->freeBuffers[store->freeCount++] = static_cast<uint32_t>(buffer - store->buffers);
}

}  // namespace

void InitBufferStore(BufferStore *store, Resources *resources)
{
	memset(store, 0, sizeof(*store));
	store->resources = resources;
	for (uint32_t i = 0; i < BUFFER_POOL_SIZE; ++i)
		store->freeBuffers[i] = BUFFER_POOL_SIZE - 1 - i;
	store->freeCount = BUFFER_POOL_SIZE;
	const uint32_t ranges = sizeof(store->ranges) / sizeof(store->ranges[0]);
	for (uint32_t i = 0; i < ranges; ++i)
		store->ranges[i].next = i + 1;  // (the last is never reached)
}

void DestroyBufferStore(BufferStore *store)
{
	if (store->resources == nullptr)
		return;
	Lock lock(&store->lock);
	FlushUploads(store->resources);
	for (uint32_t i = 0; i < BUFFER_POOL_SIZE; ++i)
		if (store->buffers[i].buffer.handle != nullptr && store->buffers[i].page == BUFFER_NO_PAGE)
			DestroyBuffer(store->resources, &store->buffers[i].buffer);
	for (BufferPage &page : store->pages)
		if (page.buffer.handle != nullptr)
			DestroyBuffer(store->resources, &page.buffer);
	store->resources = nullptr;
}

namespace {

EngineBuffer *NewBuffer(BufferStore *store, uint32_t size, EngineBufferUse use, bool dynamic, decltype(BufferDesc::usage) usage, const void *initial)
{
	Lock lock(&store->lock);
	if (store->freeCount == 0)
		return nullptr;
	EngineBuffer *buffer = &store->buffers[store->freeBuffers[store->freeCount - 1]];
	memset(buffer, 0, sizeof(*buffer));
	buffer->size = size;
	buffer->regions = dynamic ? DYNAMIC_REGIONS : 1;
	buffer->use = use;
	buffer->dynamic = dynamic;
	buffer->page = BUFFER_NO_PAGE;
	if (initial != nullptr && !dynamic && size <= BUFFER_PAGE_SIZE / 2 && TakePiece(store, buffer))
	{
		if (UploadBuffer(store->resources, &buffer->buffer, buffer->base, initial, size))
		{
			--store->freeCount;
			return buffer;
		}
		ReturnPiece(store, buffer);
		return nullptr;
	}
	BufferDesc desc = {};
	desc.size = static_cast<DeviceSize>(size) * buffer->regions;
	desc.usage = usage;
	desc.kind = dynamic ? BUFFER_DYNAMIC : BUFFER_STATIC;
	if (!CreateBuffer(store->resources, &desc, &buffer->buffer))
		return nullptr;
	if (initial != nullptr && !dynamic && !UploadBuffer(store->resources, &buffer->buffer, 0, initial, size))
	{
		DestroyBuffer(store->resources, &buffer->buffer);
		return nullptr;
	}
	--store->freeCount;
	return buffer;
}

}  // namespace

EngineBuffer *CreateEngineBuffer(BufferStore *store, uint32_t size, EngineBufferUse use, bool dynamic, const void *initial)
{
	if (size == 0 || (!dynamic && initial == nullptr))
		return nullptr;
	return NewBuffer(store, size, use, dynamic, use == ENGINE_INDEX_BUFFER ? BUFFER_USE_INDICES : BUFFER_USE_VERTICES, initial);
}

EngineBuffer *CreateGpuVertexBuffer(BufferStore *store, uint32_t size)
{
	return size != 0 ? NewBuffer(store, size, ENGINE_VERTEX_BUFFER, false, BUFFER_USE_VERTICES | BUFFER_USE_STORAGE, nullptr) : nullptr;
}

void *MapEngineBuffer(BufferStore *store, EngineBuffer *buffer, bool discard, uint32_t frame)
{
	if (buffer == nullptr || !buffer->dynamic || buffer->buffer.memory.mapped == nullptr)
		return nullptr;
	Lock lock(&store->lock);
	uint32_t region = buffer->region;
	if (discard)
	{
		// a fresh copy, as WRITE_DISCARD renames the buffer
		region = (buffer->region + 1) % buffer->regions;
		if (!CopyFree(buffer, region, frame))
		{
			++store->refusedDiscards;
			return nullptr;
		}
		buffer->region = region;
	}
	buffer->regionFrame[region] = frame;
	buffer->regionTaken[region] = true;
	return static_cast<unsigned char *>(buffer->buffer.memory.mapped) + EngineBufferOffset(buffer);
}

void ReleaseEngineBuffer(BufferStore *store, EngineBuffer *buffer, uint32_t frame)
{
	if (buffer == nullptr)
		return;
	Lock lock(&store->lock);
	if (store->releasedCount == BUFFER_RELEASE_QUEUE)
	{
		WaitDeviceIdle(store->resources->device);
		for (uint32_t i = 0; i < store->releasedCount; ++i)
			GiveBack(store, store->released[i].buffer);
		store->releasedCount = 0;
	}
	store->released[store->releasedCount].buffer = buffer;
	store->released[store->releasedCount].frame = frame;
	++store->releasedCount;
}

void CollectReleasedBuffers(BufferStore *store, uint32_t finishedFrame)
{
	Lock lock(&store->lock);
	uint32_t kept = 0;
	for (uint32_t i = 0; i < store->releasedCount; ++i)
	{
		if (static_cast<int32_t>(finishedFrame - store->released[i].frame) >= 0)
			GiveBack(store, store->released[i].buffer);
		else
			store->released[kept++] = store->released[i];
	}
	store->releasedCount = kept;
}

uint32_t LiveBufferCount(const BufferStore *store)
{
	return BUFFER_POOL_SIZE - store->freeCount;
}

}  // namespace gfx
#endif  // T6_EXPLICIT
