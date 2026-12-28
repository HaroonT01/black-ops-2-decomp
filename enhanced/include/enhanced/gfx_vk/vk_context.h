// enhanced/include/enhanced/gfx_vk/vk_context.h: command contexts (docs/vulkan-renderer.md, "Constants", "Threads").
//
// The Direct3D build records on the immediate context (the render thread) and on deferred contexts (the worker
// threads, one each), and plays the workers' command lists back on the render thread in a fixed order. Here the
// immediate context records a primary command buffer and each deferred context a secondary one, which the render
// thread executes in the engine's order, inside the pass when the worker drew into one. Nothing is captured and
// replayed.
//
// Each context owns, per frame slot, a command pool and a ring of persistently mapped constant memory: a dirty constant
// buffer is copied into the ring and bound by offset (R_DrawIndexedPrimitive re-uploads a dirty one whole). A ring that
// fills during a frame moves on to another buffer, twice as large, kept for the slot's later frames. A slot is begun
// again only once its previous frame has left the GPU (BeginFrame waits for that).
//
// A context belongs to the one thread recording it. Freestanding: no C++ library.
#pragma once
#ifdef T6_D3D12
#include "enhanced/gfx_dx12/dx_context.h"  // the Direct3D 12 renderer's
#endif
#ifdef T6_VULKAN
#include "enhanced/gfx_vk/vk_resources.h"

namespace gfx {

enum ContextKind : uint32_t
{
	CONTEXT_IMMEDIATE,  // primary command buffers: the render thread
	CONTEXT_DEFERRED,   // secondary command buffers: a worker, executed by the immediate context
};

enum : uint32_t { RING_MAX_BUFFERS = 8, CONTEXT_MAX_COLOR_TARGETS = 8, CONTEXT_MAX_RECORDINGS = 16 };

struct ConstantRing
{
	Buffer buffers[RING_MAX_BUFFERS];
	uint32_t count;      // buffers made so far for the slot
	uint32_t current;    // the one being filled
	VkDeviceSize used;   // bytes taken from it
};

// Descriptor sets for one recording: each written once, given out from pools that are reset when the slot is recorded again.
// (Not pushed descriptors: Intel's Windows driver 101.9261 loses some of what is pushed; P0228.)
enum : uint32_t { SET_MAX_POOLS = 8, SET_FIRST_POOL = 512 };
struct SetPools
{
	VkDescriptorPool pools[SET_MAX_POOLS];  // each twice the size of the one before
	uint32_t count, current, used;
};

// The attachments of the pass a deferred context draws into (the secondary command buffer inherits it).
struct PassFormats
{
	uint32_t colorCount;
	VkFormat colors[CONTEXT_MAX_COLOR_TARGETS];
	VkFormat depth;      // VK_FORMAT_UNDEFINED when none
	VkFormat stencil;    // the depth format again when it has stencil, else VK_FORMAT_UNDEFINED
	VkSampleCountFlagBits samples;
};

// Draws that differ only in their geometry's place and their models, not yet recorded: consecutive ones become one
// indirect draw (P0226). Anything else recorded first flushes them (CurrentCommands).
enum : uint32_t { PENDING_DRAWS = 128, INDIRECT_MINIMUM = 4 };

struct CommandContext
{
	Device *device;
	Resources *resources;
	ContextKind kind;
	VkDeviceSize ringSize;       // the first ring buffer's size
	VkDeviceSize alignment;      // of what is taken from a ring: a uniform or a storage buffer's
	VkCommandPool pools[FRAME_SLOTS];
	VkCommandBuffer commands[FRAME_SLOTS];  // the one being recorded, or recorded last
	// A worker's may be begun again in the frame: what it recorded before has yet to run, so it goes on in another command
	// buffer, the ring and the sets where they were.
	VkCommandBuffer made[FRAME_SLOTS][CONTEXT_MAX_RECORDINGS];
	uint32_t madeCount[FRAME_SLOTS], recordings;
	uint32_t frame;              // the frame it last recorded in
	ConstantRing rings[FRAME_SLOTS];
	SetPools sets[FRAME_SLOTS];
	uint32_t slot;               // the slot being recorded
	uint32_t epoch;              // recordings begun: what was allocated from the ring in an earlier one may be gone
	bool recording;
	uint32_t pendingCount;
	VkDrawIndexedIndirectCommand pending[PENDING_DRAWS];
	uint32_t indirectDraws;      // indirect draws recorded (for tests and statistics)
};

// A context with its pools and first ring buffers (`ringSize` 0 picks 4 MiB).
bool CreateContext(CommandContext *context, Device *device, Resources *resources, ContextKind kind, VkDeviceSize ringSize);
// The GPU must be done with both slots.
void DestroyContext(CommandContext *context);

// Starts recording into `slot`'s command buffer, after resetting the slot's pool and ring. A deferred context that draws
// inside a pass names the pass's attachments in `pass`; one that records outside a pass (copies, clears of its own)
// passes null. The immediate context ignores `pass`. Null on failure.
VkCommandBuffer BeginContext(CommandContext *context, uint32_t slot, const PassFormats *pass);
bool EndContext(CommandContext *context);
// What an ended immediate context recorded, in the order to submit it.
inline const VkCommandBuffer *ContextCommands(const CommandContext *context, uint32_t *count)
{
	*count = 1;
	return &context->commands[context->slot];
}
// The pending draws recorded.
void FlushDraws(CommandContext *context);
// The command buffer being recorded, with the draws that came before recorded in it.
inline VkCommandBuffer CurrentCommands(CommandContext *context)
{
	if (context->pendingCount != 0)
		FlushDraws(context);
	return context->commands[context->slot];
}

// `size` bytes of constant memory for this frame: where to write them, and the buffer and offset to bind.
struct Constants
{
	void *data;
	VkBuffer buffer;
	VkDeviceSize offset;
};
bool AllocateConstants(CommandContext *context, VkDeviceSize size, Constants *constants);
// A set for this recording, not written yet; null when none can be had.
VkDescriptorSet AllocateSet(CommandContext *context, VkDescriptorSetLayout layout);

}  // namespace gfx
#endif  // T6_VULKAN
