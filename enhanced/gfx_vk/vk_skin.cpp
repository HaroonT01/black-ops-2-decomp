// enhanced/gfx_vk/vk_skin.cpp: animated models bent by the graphics card (vk_skin.h).
#ifdef T6_EXPLICIT
#include "enhanced/gfx_vk/vk_skin.h"

#include <string.h>

namespace gfx {
namespace {

const void *const SKIN_RELEASED = reinterpret_cast<const void *>(1);

uint32_t Place(const void *surface)
{
	const uint64_t address = reinterpret_cast<uintptr_t>(surface);
	return static_cast<uint32_t>((address >> 4) * 0x9E3779B97F4A7C15ull >> 40) & (SKIN_SURFACES - 1);
}

SkinSurface *Find(ModelSkinner *skinner, const void *surface)
{
	for (uint32_t i = Place(surface);; i = (i + 1) & (SKIN_SURFACES - 1))
	{
		SkinSurface &entry = skinner->surfaces[i];
		if (entry.surface == surface)
			return &entry;
		if (entry.surface == nullptr)
			return nullptr;
	}
}

// A page with room for `count` vertices: one in use, one whose surfaces are all gone, or a new one.
SkinPage *PageFor(ModelSkinner *skinner, uint32_t count)
{
	for (SkinPage &page : skinner->pages)
	{
		if (page.buffer.size == 0)
		{
			BufferDesc desc = {};
			desc.size = static_cast<DeviceSize>(SKIN_PAGE_VERTICES) * SKIN_VERTEX_WORDS * 4;
			desc.usage = BUFFER_USE_STORAGE;
			desc.kind = BUFFER_STATIC;
			if (!CreateBuffer(skinner->resources, &desc, &page.buffer))
				return nullptr;
			page.used = page.live = 0;
		}
		// (a job made before the release may still be recorded in the frame after it)
		else if (page.live == 0 && page.used != 0 && FrameFinished(skinner->resources->device, page.releasedFrame + 1))
			page.used = 0;
		if (page.used + count <= SKIN_PAGE_VERTICES)
			return &page;
	}
	return nullptr;
}

}  // namespace

bool CreateSkinner(ModelSkinner *skinner, Resources *resources)
{
	memset(skinner, 0, sizeof(*skinner));
	skinner->resources = resources;
	for (SkinFrame &frame : skinner->frames)
	{
		frame.bones = static_cast<float *>(AllocateSkinMemory(SKIN_BONES * SKIN_BONE_FLOATS * sizeof(float)));
		if (frame.bones == nullptr)
			return false;
	}
	skinner->ready = CreateSkinPipeline(&skinner->pipeline, resources->device);
	return skinner->ready;
}

void DestroySkinner(ModelSkinner *skinner)
{
	if (skinner->resources == nullptr)
		return;
	DestroySkinPipeline(&skinner->pipeline, skinner->resources->device);
	for (SkinPage &page : skinner->pages)
		if (page.buffer.size != 0)
			DestroyBuffer(skinner->resources, &page.buffer);
	for (SkinFrame &frame : skinner->frames)
		if (frame.bones != nullptr)
			FreeSkinMemory(frame.bones, SKIN_BONES * SKIN_BONE_FLOATS * sizeof(float));
	memset(skinner, 0, sizeof(*skinner));
}

bool FindSkinSurface(ModelSkinner *skinner, const void *surface, uint32_t count, SkinWriteFunction write, SkinSurface *found)
{
	Lock lock(&skinner->lock);
	if (const SkinSurface *entry = Find(skinner, surface))
	{
		*found = *entry;
		return true;
	}
	if (count == 0 || count > SKIN_PAGE_VERTICES || skinner->surfaceCount >= SKIN_SURFACES * 3 / 4)
		return false;
	SkinPage *const page = PageFor(skinner, count);
	if (page == nullptr)
		return false;
	const uint32_t bytes = count * SKIN_VERTEX_WORDS * 4;
	uint32_t *const vertices = static_cast<uint32_t *>(AllocateSkinMemory(bytes));
	if (vertices == nullptr)
		return false;
	write(surface, vertices);
	const bool uploaded = UploadBuffer(skinner->resources, &page->buffer, static_cast<DeviceSize>(page->used) * SKIN_VERTEX_WORDS * 4, vertices, bytes);
	FreeSkinMemory(vertices, bytes);
	if (!uploaded)
		return false;
	uint32_t i = Place(surface);
	while (skinner->surfaces[i].surface != nullptr && skinner->surfaces[i].surface != SKIN_RELEASED)
		i = (i + 1) & (SKIN_SURFACES - 1);
	if (skinner->surfaces[i].surface == nullptr)
		++skinner->surfaceCount;
	skinner->surfaces[i] = {surface, static_cast<uint32_t>(page - skinner->pages), page->used};
	page->used += count;
	++page->live;
	*found = skinner->surfaces[i];
	return true;
}

void ReleaseSkinSurface(ModelSkinner *skinner, const void *surface)
{
	if (!skinner->ready)
		return;
	Lock lock(&skinner->lock);
	SkinSurface *const entry = Find(skinner, surface);
	if (entry == nullptr)
		return;
	SkinPage &page = skinner->pages[entry->page];
	--page.live;
	page.releasedFrame = skinner->resources->device->frameNumber;
	entry->surface = SKIN_RELEASED;
	// places that no search has to pass any more are free again
	const uint32_t at = static_cast<uint32_t>(entry - skinner->surfaces);
	if (skinner->surfaces[(at + 1) & (SKIN_SURFACES - 1)].surface != nullptr)
		return;
	for (uint32_t i = at; skinner->surfaces[i].surface == SKIN_RELEASED; i = (i - 1) & (SKIN_SURFACES - 1))
	{
		skinner->surfaces[i].surface = nullptr;
		--skinner->surfaceCount;
	}
}

float *TakeSkinBones(SkinFrame *frame, uint32_t count, uint32_t *first)
{
	const uint32_t at = __atomic_fetch_add(&frame->boneCount, count, __ATOMIC_RELAXED);
	if (at + count > SKIN_BONES)
		return nullptr;
	*first = at;
	return frame->bones + static_cast<size_t>(at) * SKIN_BONE_FLOATS;
}

bool AddSkinJob(SkinFrame *frame, const SkinSurface &surface, uint32_t firstBone, uint32_t firstOut, uint32_t count)
{
	const uint32_t at = __atomic_fetch_add(&frame->jobCount, 1, __ATOMIC_RELAXED);
	if (at >= SKIN_JOBS)
		return false;
	frame->jobs[at] = {surface.firstVertex, firstBone, firstOut, count, surface.page};
	return true;
}

void AddSkinCopy(SkinFrame *frame, uint32_t offset, uint32_t size)
{
	const uint32_t at = __atomic_fetch_add(&frame->copyCount, 1, __ATOMIC_RELAXED);
	if (at < SKIN_COPIES)
		frame->copies[at] = {offset, size};
}

void RecordSkinning(ModelSkinner *skinner, SkinFrame *frame, CommandContext *context, const Buffer *out, const void *written, uint32_t writtenSize)
{
	const Device *const device = context->device;
	const Commands commands = CurrentCommands(context);
	uint32_t jobs = frame->jobCount < SKIN_JOBS ? frame->jobCount : static_cast<uint32_t>(SKIN_JOBS);
	const uint32_t bones = frame->boneCount < SKIN_BONES ? frame->boneCount : static_cast<uint32_t>(SKIN_BONES);
	uint32_t copies = frame->copyCount;
	SkinCopy whole = {0, writtenSize};
	const SkinCopy *copy = frame->copies;
	if (copies > SKIN_COPIES)
	{
		copies = 1;
		copy = &whole;
	}
	uint32_t bytes = 0;
	for (uint32_t i = 0; i < copies; ++i)
		bytes += copy[i].size;
	Constants staged = {}, palette = {};
	if (bytes != 0 && !AllocateConstants(context, bytes, &staged))
		bytes = 0;
	const uint32_t boneBytes = bones * SKIN_BONE_FLOATS * 4;
	if (jobs != 0 && (boneBytes == 0 || !AllocateConstants(context, boneBytes, &palette)))
		jobs = 0;
	if (bytes != 0 || jobs != 0)
	{
		BeginSkinning(device, commands, out, bytes != 0);
		uint32_t at = 0;
		for (uint32_t i = 0; bytes != 0 && i < copies; ++i)
		{
			memcpy(static_cast<unsigned char *>(staged.data) + at, static_cast<const unsigned char *>(written) + copy[i].offset, copy[i].size);
			CopySkinned(device, commands, staged, at, out, copy[i].offset, copy[i].size);
			at += copy[i].size;
		}
		if (jobs != 0)
		{
			memcpy(palette.data, frame->bones, boneBytes);
			BeginSkinJobs(device, commands, &skinner->pipeline, out, bytes != 0);
			uint32_t page = UINT32_MAX;
			for (uint32_t i = 0; i < jobs; ++i)
			{
				const SkinJob &job = frame->jobs[i];
				if (job.page != page)
				{
					if (!BindSkinPage(context, commands, &skinner->pipeline, &skinner->pages[job.page].buffer, palette, boneBytes, out))
						break;
					page = job.page;
				}
				DispatchSkinJob(device, commands, &skinner->pipeline, job);
			}
		}
		EndSkinning(device, commands, out, jobs != 0);
	}
	ResetSkinFrame(frame);
}

}  // namespace gfx
#endif  // T6_EXPLICIT
