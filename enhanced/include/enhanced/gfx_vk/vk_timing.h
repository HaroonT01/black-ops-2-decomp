// enhanced/include/enhanced/gfx_vk/vk_timing.h: how long the graphics card takes for each part of a frame (P0222,
// com_frameTiming 1). The render thread marks where a part begins; the GPU writes its clock there, and the times are read
// when the frame's slot is used again, so nothing waits for them. Off, a mark is one branch and no command.
//
// A mark waits for the commands before it, so a part's time is what it adds to the frame. Marks are the render thread's
// alone: what a worker recorded is timed as a whole, between the marks around where it runs.
#pragma once
#ifdef T6_EXPLICIT
#include "enhanced/gfx_vk/vk_device.h"

namespace gfx {

enum GpuPart : uint8_t
{
	GPU_PART_OTHER,        // uploads, movies, 3D menu parts, and whatever else comes before the scene
	GPU_PART_MODELS,       // animated models bent (vk_skin.h)
	GPU_PART_SHADOWS,      // sun and spot shadow maps
	GPU_PART_DEPTH,        // the scene's clear, the weapon's hole and the depth prepass
	GPU_PART_OPAQUE,       // the world, static models and entities
	GPU_PART_OCCLUSION,    // the opaque scene's resolves and ambient occlusion
	GPU_PART_TRANSPARENT,  // glass, water, decals and effects
	GPU_PART_POST,         // bloom, depth of field, grading and antialiasing
	GPU_PART_HUD,          // the composite, the HUD and menus
	GPU_PARTS,
};

enum : uint32_t { GPU_MARKS = 64 };  // a frame: a view has eight

struct GpuTimer
{
	Device *device;
	TimestampPool pool;            // GPU_MARKS for each frame slot
	double millisecondsPerTick;    // 0: this GPU's queue has no clock
	bool on;                       // for the frame being recorded
	uint32_t slot;
	uint32_t count[FRAME_SLOTS];   // marks in the slot's last frame
	GpuPart parts[FRAME_SLOTS][GPU_MARKS];
	uint32_t draws[FRAME_SLOTS][GPU_MARKS];  // the frame's draws before the mark
};

// What a finished frame took: each part's milliseconds and draws, and the whole's milliseconds.
typedef void (*GpuTimesFunction)(const float parts[GPU_PARTS], const uint32_t draws[GPU_PARTS], float whole);

void CreateGpuTimer(GpuTimer *timer, Device *device);  // the renderer goes on without it when it can't be made
void DestroyGpuTimer(GpuTimer *timer);
// The frame's first command, once the slot's previous frame has finished: gives that one's times to `report`.
void BeginGpuTimes(GpuTimer *timer, Commands commands, uint32_t slot, bool on, GpuTimesFunction report);
// What follows is `part`, after `draws` draws of the frame. Outside any pass.
void MarkGpuPart(GpuTimer *timer, Commands commands, GpuPart part, uint32_t draws);
void EndGpuTimes(GpuTimer *timer, Commands commands, uint32_t draws);

}  // namespace gfx
#endif  // T6_EXPLICIT
