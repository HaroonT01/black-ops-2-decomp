// enhanced/include/enhanced/gfx_vk/vk_skin.h: animated models bent by the graphics card (P0223; docs/gpu-skinning.md).
//
// The engine bends every animated surface on the CPU into the frame's skinned vertex cache, one buffer that all its
// draws read. Here a compute shader (tools/shaders/model_skin.comp and .hlsl) fills that buffer. What it needs per
// surface, the vertices in their base pose with their bones and weights, goes to the GPU once, the first time a surface
// is bent; a frame adds only its bones and a job for each surface. A surface the shader doesn't take is still bent by the
// CPU into the engine's own copy of the cache, and that part of it is copied into the buffer before the jobs run.
#pragma once
#ifdef T6_EXPLICIT
#include "enhanced/gfx_vk/vk_buffer.h"
#include "enhanced/gfx_vk/vk_context.h"
#include "enhanced/gfx_vk/vk_skin_pipeline.h"

namespace gfx {

enum : uint32_t
{
	SKIN_VERTEX_WORDS = 11,         // a vertex as the shader reads it (model_skin.comp)
	SKIN_BONE_FLOATS = 12,
	SKIN_PAGE_VERTICES = 95232,     // 4 MiB of them; a surface has at most 65,535
	SKIN_PAGES = 64,
	SKIN_SURFACES = 32768,          // a power of two
	SKIN_JOBS = 8192,               // a frame's
	SKIN_BONES = 32768,
	SKIN_COPIES = 4096,
	SKIN_FRAMES = 2,                // the front end's and the render thread's
};

struct SkinPage
{
	Buffer buffer;
	uint32_t used, live;            // vertices taken, surfaces that have some of them
	uint32_t releasedFrame;         // of the last surface released
};

// Where a surface's vertices are; `surface` is its address, which names it.
struct SkinSurface
{
	const void *surface;            // null: a free place; SKIN_RELEASED: one that was used
	uint32_t page, firstVertex;
};

struct SkinJob
{
	uint32_t firstVertex, firstBone, firstOut, count;  // the shader's constants
	uint32_t page;
};

struct SkinCopy
{
	uint32_t offset, size;
};

// What one frame's front end asks for. Written by its workers, read by the render thread once they are all done.
struct SkinFrame
{
	float *bones;                   // SKIN_BONES * SKIN_BONE_FLOATS
	volatile uint32_t boneCount, jobCount, copyCount;
	SkinJob jobs[SKIN_JOBS];
	SkinCopy copies[SKIN_COPIES];
};

struct ModelSkinner
{
	Resources *resources;
	SkinPipeline pipeline;
	volatile int lock;              // the pages and the surfaces
	SkinPage pages[SKIN_PAGES];
	SkinSurface surfaces[SKIN_SURFACES];
	uint32_t surfaceCount;          // places not free
	SkinFrame frames[SKIN_FRAMES];
	bool ready;
};

// False when the GPU can't do it (no compute on the queue): everything is then bent by the CPU.
bool CreateSkinner(ModelSkinner *skinner, Resources *resources);
void DestroySkinner(ModelSkinner *skinner);

// Any thread. The surface's place, made if it is new by `write`, which writes its vertices (SKIN_VERTEX_WORDS each) to
// where it is told. False when there is no room.
typedef void (*SkinWriteFunction)(const void *surface, uint32_t *vertices);
bool FindSkinSurface(ModelSkinner *skinner, const void *surface, uint32_t count, SkinWriteFunction write, SkinSurface *found);
// The surface is about to be unloaded.
void ReleaseSkinSurface(ModelSkinner *skinner, const void *surface);

// Any worker, for the frame being built. Room for `count` bones, null when there is none (`first` names them to a job).
float *TakeSkinBones(SkinFrame *frame, uint32_t count, uint32_t *first);
bool AddSkinJob(SkinFrame *frame, const SkinSurface &surface, uint32_t firstBone, uint32_t firstOut, uint32_t count);
// `size` bytes at `offset` of the engine's copy were written by the CPU. With no room for more, the whole copy goes.
void AddSkinCopy(SkinFrame *frame, uint32_t offset, uint32_t size);
inline void ResetSkinFrame(SkinFrame *frame) { frame->boneCount = frame->jobCount = frame->copyCount = 0; }

// The render thread, outside any pass, before anything draws from `out`: the copies from `written` (the engine's copy,
// `writtenSize` bytes of it in use), then the jobs. Resets the frame.
void RecordSkinning(ModelSkinner *skinner, SkinFrame *frame, CommandContext *context, const Buffer *out, const void *written, uint32_t writtenSize);

// -- each renderer's own (vk_skin_pass.cpp, dx_skin.cpp)
bool CreateSkinPipeline(SkinPipeline *pipeline, Device *device);
void DestroySkinPipeline(SkinPipeline *pipeline, Device *device);
// Between what used `out` in earlier frames and this frame's writes; the copies; between them and the jobs; the jobs;
// and between all of them and the draws.
void BeginSkinning(const Device *device, Commands commands, const Buffer *out, bool copies);
void CopySkinned(const Device *device, Commands commands, const Constants &from, uint32_t fromOffset, const Buffer *out, uint32_t offset, uint32_t size);
void BeginSkinJobs(const Device *device, Commands commands, const SkinPipeline *pipeline, const Buffer *out, bool copies);
bool BindSkinPage(CommandContext *context, Commands commands, const SkinPipeline *pipeline, const Buffer *page, const Constants &bones, uint32_t boneBytes, const Buffer *out);
void DispatchSkinJob(const Device *device, Commands commands, const SkinPipeline *pipeline, const SkinJob &job);
void EndSkinning(const Device *device, Commands commands, const Buffer *out, bool jobs);

}  // namespace gfx
#endif  // T6_EXPLICIT
