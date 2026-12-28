// enhanced/gfx_vk/vk_timing.cpp: the GPU's time for each part of a frame (vk_timing.h).
#ifdef T6_EXPLICIT
#include "enhanced/gfx_vk/vk_timing.h"

#include <string.h>

namespace gfx {

void CreateGpuTimer(GpuTimer *timer, Device *device)
{
	memset(timer, 0, sizeof(*timer));
	timer->device = device;
	if (!CreateTimestampPool(device, GPU_MARKS * FRAME_SLOTS, &timer->pool, &timer->millisecondsPerTick))
		timer->millisecondsPerTick = 0.0;
}

void DestroyGpuTimer(GpuTimer *timer)
{
	if (timer->millisecondsPerTick != 0.0)
		DestroyTimestampPool(timer->device, &timer->pool);
	memset(timer, 0, sizeof(*timer));
}

void BeginGpuTimes(GpuTimer *timer, Commands commands, uint32_t slot, bool on, GpuTimesFunction report)
{
	timer->on = false;
	if (timer->millisecondsPerTick == 0.0)
		return;
	const uint32_t first = slot * GPU_MARKS, count = timer->count[slot];
	timer->count[slot] = 0;
	uint64_t ticks[GPU_MARKS];
	if (count >= 2 && report != nullptr && ReadTimestamps(timer->device, &timer->pool, first, count, ticks))
	{
		float parts[GPU_PARTS] = {};
		uint32_t draws[GPU_PARTS] = {};
		bool forward = true;  // (a clock can start again when the GPU has slept)
		for (uint32_t i = 0; i + 1 < count; ++i)
		{
			forward = forward && ticks[i + 1] >= ticks[i];
			draws[timer->parts[slot][i]] += timer->draws[slot][i + 1] - timer->draws[slot][i];
			parts[timer->parts[slot][i]] += static_cast<float>(static_cast<double>(ticks[i + 1] - ticks[i]) * timer->millisecondsPerTick);
		}
		if (forward)
			report(parts, draws, static_cast<float>(static_cast<double>(ticks[count - 1] - ticks[0]) * timer->millisecondsPerTick));
	}
	if (!on)
		return;
	timer->on = true;
	timer->slot = slot;
	ResetTimestamps(timer->device, &timer->pool, first, GPU_MARKS);
	MarkGpuPart(timer, commands, GPU_PART_OTHER, 0);
}

void MarkGpuPart(GpuTimer *timer, Commands commands, GpuPart part, uint32_t draws)
{
	if (!timer->on)
		return;
	uint32_t &count = timer->count[timer->slot];
	if (count == GPU_MARKS - 1)  // the last place is the frame's end
		return;
	timer->parts[timer->slot][count] = part;
	timer->draws[timer->slot][count] = draws;
	WriteTimestamp(timer->device, commands, &timer->pool, timer->slot * GPU_MARKS + count);
	++count;
}

void EndGpuTimes(GpuTimer *timer, Commands commands, uint32_t draws)
{
	if (!timer->on)
		return;
	const uint32_t first = timer->slot * GPU_MARKS, count = timer->count[timer->slot];
	WriteTimestamp(timer->device, commands, &timer->pool, first + count);
	timer->draws[timer->slot][count] = draws;
	timer->count[timer->slot] = count + 1;
	FinishTimestamps(commands, &timer->pool, first, count + 1);
	timer->on = false;
}

}  // namespace gfx
#endif  // T6_EXPLICIT
