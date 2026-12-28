// enhanced/gfx_vk/r_model_skin.cpp: gfx_d3d/r_model_skin.cpp for the Vulkan and Direct3D 12 renderers: animated models
// bent by the graphics card (P0223; docs/gpu-skinning.md, vk_skin.h).
//
// The engine's workers still work out where the bones are (R_SkinXModelCmd). What was the rest of their work, moving
// every vertex, is a job for the GPU, recorded by the render thread ahead of the frame's draws. Still bent on the CPU:
// surfaces with tension (the wrinkles of a face, worked out from its triangles) while r_tension_enable is on, surfaces
// that found the frame's cache full (they are drawn from memory of their own), and everything with r_gpuSkinning 0.
#define T6_SOURCE "gfx_d3d/r_model_skin.cpp"
#if defined(T6_STORE) && defined(T6_EXPLICIT)
#include "gfx_d3d/r_store_local.h"
#include "gfx_d3d/r_buffer_store.h"
#include "gfx_d3d/r_model_skin_store.h"
#include "enhanced/gfx_vk/engine_objects.h"
#include "enhanced/gfx_vk/r_latency.h"

extern const dvar_t *r_gpuSkinning;
#ifndef T6_D3D12
extern const dvar_t *r_vkAllResources, *r_vkTest;
#endif
extern const dvar_t *store_imageCreateDvar;
#ifdef T6_D3D12
extern const dvar_t *r_dxAllResources;
#endif
extern void *store_142C3E760;  // the front end's copy of the frame's skinned vertex cache
extern "C" {
extern GfxVertexBufferState store_skinnedVertexPool[2];
extern const dvar_t *store_r_tension_enable;
void *Store_SkinVirtualAlloc(int bytes);
[[noreturn]] void Store_SkinAllocFatal();
}

struct GfxPackedVertexStore
{
	float xyz[3], binormalSign;
	unsigned int color, texCoord, normal, tangent;
};

struct XSurfaceVertexInfoStore
{
	short vertCount[4];                   // with one, two, three and four bones, in that order
	const unsigned short *vertsBlend;
	const float *tensionData;
};

struct SkinVertList  // XRigidVertList
{
	unsigned short boneOffset, vertCount;
	unsigned char unread[12];
};

struct SkinXSurface  // XSurface as skinning reads it
{
	unsigned char tileMode, vertListCount;
	unsigned short flags, vertCount, triCount, baseVertIndex;
	const unsigned short *triIndices;
	XSurfaceVertexInfoStore vertInfo;
	const GfxPackedVertexStore *verts;
	void *vb0;
	const SkinVertList *vertList;
};
static_assert(offsetof(SkinXSurface, vertInfo) == 0x18 && offsetof(SkinXSurface, verts) == 0x30 && offsetof(SkinXSurface, vertList) == 0x40, "Store XSurface");

struct SkinXModelCmd
{
	const char *modelSurfs;
	const StoreAnimTransform *mat;
	unsigned int surfacePartBits[5];
	float viewOffset[3];
	unsigned short surfCount;
};
static_assert(offsetof(SkinXModelCmd, viewOffset) == 0x24 && offsetof(SkinXModelCmd, surfCount) == 0x30, "Store SkinXModelCmd");

enum { SURFACE_WEIGHTED = 0x80, SKIN_MAX_BONES = 160, TENSION_MAX_VERTS = 1024 };

extern "C" {
// The engine's CPU kernels (R_SkinXSurfaceWeight and R_SkinXSurfaceRigid). The first argument of one and the second of the other are not read.
void Store_SkinXSurfaceWeight(const void *surfaceInfo, const SkinXSurface *surf, const GfxPackedVertexStore *verts, const XSurfaceVertexInfoStore *info,
                              const StoreSkinMatrix *bones, GfxPackedVertexStore *out);  // MP 140778030
void Store_SkinXSurfaceRigid(const SkinXSurface *surf, int vertCount, const StoreSkinMatrix *bones, GfxPackedVertexStore *out);  // MP 140778230
}

namespace {

static_assert(sizeof(GfxPackedVertexStore) == 32 && gfx::SKIN_VERTEX_WORDS == 11, "model_skin.comp's vertex");

gfx::SkinFrame *FrontEndFrame()
{
	gfx::Renderer *const renderer = gfx::g_renderer;
	if (renderer == nullptr || renderer->skinner.resources == nullptr || store_142C3E760 == nullptr)
		return nullptr;
	return &renderer->skinner.frames[store_142C3E760 == store_skinnedVertexPool[1].verts ? 1 : 0];
}

// A surface's vertices for the shader: each its GfxPackedVertex, its bones and the weights after the first
void WriteSkinVertices(const void *surface, uint32_t *out)
{
	const auto *surf = static_cast<const SkinXSurface *>(surface);
	const GfxPackedVertexStore *vertex = surf->verts;
	auto write = [&](unsigned bones, unsigned weights, unsigned last) {
		memcpy(out, vertex++, 32);
		out[8] = bones;
		out[9] = weights;
		out[10] = last;
		out += gfx::SKIN_VERTEX_WORDS;
	};
	if (!(surf->flags & SURFACE_WEIGHTED))
	{
		for (unsigned i = 0; i < surf->vertListCount; ++i)
			for (unsigned v = 0; v < surf->vertList[i].vertCount; ++v)
				write(surf->vertList[i].boneOffset >> 6, 0, 0);
		return;
	}
	// a record of the blend list: the first bone, then a bone and its weight for each other one
	const unsigned short *blend = surf->vertInfo.vertsBlend;
	for (unsigned others = 0; others < 4; ++others)
	{
		for (int v = 0; v < surf->vertInfo.vertCount[others]; ++v)
		{
			unsigned bones = blend[0] >> 6, weight[3] = {};
			for (unsigned i = 0; i < others; ++i)
			{
				bones |= static_cast<unsigned>(blend[1 + 2 * i] >> 6) << (8 * (i + 1));
				weight[i] = blend[2 + 2 * i];
			}
			write(bones, weight[0] | weight[1] << 16, weight[2]);
			blend += 1 + 2 * others;
		}
	}
}

unsigned SkinVertexCount(const SkinXSurface *surf)
{
	unsigned count = 0;
	if (surf->flags & SURFACE_WEIGHTED)
		for (int group : surf->vertInfo.vertCount)
			count += static_cast<unsigned>(group);
	else
		for (unsigned i = 0; i < surf->vertListCount; ++i)
			count += surf->vertList[i].vertCount;
	return count;
}

bool HasTension(const SkinXSurface *surf, unsigned vertCount)
{
	return (surf->flags & SURFACE_WEIGHTED) && surf->vertInfo.tensionData != nullptr && vertCount <= TENSION_MAX_VERTS &&
	       store_r_tension_enable != nullptr && Dvar_GetBool(store_r_tension_enable);
}

// The bones of one model of the command, as the GPU reads them; taken with its first surface that is a job.
struct GroupBones
{
	const StoreSkinMatrix *matrices;
	unsigned count;
	enum { UNTRIED, TAKEN, REFUSED } state;
	uint32_t first;
};

bool AddJob(gfx::ModelSkinner *skinner, gfx::SkinFrame *frame, GroupBones *bones, const SkinXSurface *surf, unsigned vertCount, int offset)
{
	gfx::SkinSurface place;
	if (bones->state == GroupBones::REFUSED || !gfx::FindSkinSurface(skinner, surf, vertCount, WriteSkinVertices, &place))
		return false;
	if (bones->state == GroupBones::UNTRIED)
	{
		float *out = gfx::TakeSkinBones(frame, bones->count, &bones->first);
		bones->state = out != nullptr ? GroupBones::TAKEN : GroupBones::REFUSED;
		if (out == nullptr)
			return false;
		for (unsigned i = 0; i < bones->count; ++i, out += gfx::SKIN_BONE_FLOATS)
		{
			const StoreSkinMatrix &matrix = bones->matrices[i];
			for (unsigned row = 0; row < 3; ++row)
				memcpy(out + 3 * row, matrix.axes[row].xyz, 12);
			memcpy(out + 9, matrix.origin.xyz, 12);
		}
	}
	return gfx::AddSkinJob(frame, place, bones->first, static_cast<uint32_t>(offset) / 32, vertCount);
}

}  // namespace

// MP 140778FB0, ZM 140776AF0, SP 14061EC10. The faithful one also writes a surface to a text file for its developers when a
// flag nothing sets is set (MP 140778600); that is left out.
void R_SkinXModelCmd(void *data)
{
	const auto *cmd = static_cast<const SkinXModelCmd *>(data);
	alignas(64) StoreSkinMatrix matrices[SKIN_MAX_BONES];
	gfx::SkinFrame *const frame = FrontEndFrame();
	gfx::ModelSkinner *const skinner = frame != nullptr && gfx::g_renderer->skinner.ready && r_gpuSkinning != nullptr && Dvar_GetBool(r_gpuSkinning)
		? &gfx::g_renderer->skinner : nullptr;
	GroupBones bones = {};
	const char *pos = cmd->modelSurfs;
	unsigned boneIndex = 0xffffffffu;
	for (unsigned i = 0; i < cmd->surfCount; ++i)
	{
		const auto *surface = reinterpret_cast<const GfxModelSkinnedSurface *>(pos);
		if (surface->skinnedCachedOffset == -2)
		{
			pos += 4;
			continue;
		}
		if (boneIndex != surface->info.boneIndex)
		{
			boneIndex = surface->info.boneIndex;
			const auto *base = static_cast<const StoreAnimTransform *>(surface->info.baseMat);
			const unsigned boneCount = surface->info.boneCount;
			for (unsigned b = 0; b < boneCount && boneIndex + b < SKIN_MAX_BONES; ++b)
			{
				const unsigned bone = boneIndex + b;
				StoreSkinMatrix &out = matrices[bone];
				if (!(cmd->surfacePartBits[bone >> 5] & 0x80000000u >> (bone & 31)))
				{
					memset(&out, 0, sizeof(out));
					continue;
				}
				StoreSkinMatrix inverse, pose;
				Store_QuatToInverseSkinMatrix(&base[b], &inverse);
				Store_QuatToSkinMatrix(&cmd->mat[bone], &pose);
				for (unsigned axis = 0; axis < 3; ++axis)
					pose.origin.xyz[axis] -= cmd->viewOffset[axis];
				Store_ComposeSkinMatrix(&inverse, &pose, &out);
				out.axes[0].padding = out.axes[1].padding = out.axes[2].padding = 0;
				out.origin.padding = 0x3f800000u;
			}
			bones = {matrices + boneIndex, boneIndex + boneCount <= SKIN_MAX_BONES ? boneCount : SKIN_MAX_BONES - boneIndex, GroupBones::UNTRIED, 0};
		}
		const int offset = surface->skinnedCachedOffset;
		if (offset <= -16)  // rigid pieces, placed by their draws
		{
			pos += static_cast<ptrdiff_t>(-16 - offset + 1) * static_cast<ptrdiff_t>(sizeof(GfxModelSkinnedSurface));
			continue;
		}
		pos += sizeof(GfxModelSkinnedSurface);
		const auto *surf = reinterpret_cast<const SkinXSurface *>(surface->xsurf);
		auto *out = static_cast<GfxPackedVertexStore *>(surface->skinnedVert);
		if (offset >= 0)
		{
			const unsigned vertCount = SkinVertexCount(surf);
			if (vertCount == 0 || (skinner != nullptr && !HasTension(surf, vertCount) && AddJob(skinner, frame, &bones, surf, vertCount, offset)))
				continue;
			out = reinterpret_cast<GfxPackedVertexStore *>(static_cast<char *>(store_142C3E760) + offset);
			if (frame != nullptr)
				gfx::AddSkinCopy(frame, static_cast<uint32_t>(offset), vertCount * 32);
		}
		if (surf->flags & SURFACE_WEIGHTED)
			Store_SkinXSurfaceWeight(nullptr, surf, surf->verts, &surf->vertInfo, bones.matrices, out);
		else
			Store_SkinXSurfaceRigid(surf, surf->vertCount, bones.matrices, out);
	}
}

// MP 140738CB0: the frame's skinned vertex caches, one for each of the two frames in the making. The GPU fills the
// buffer; the memory is for what the CPU still bends.
void R_InitSkinnedVertexBuffers(SkinnedVertsDef *def)
{
	unsigned count;
	memcpy(&count, reinterpret_cast<const unsigned char *>(def) + 8, 4);
	for (GfxVertexBufferState &state : store_skinnedVertexPool)
	{
		state.total = static_cast<int>(count << 5);
		state.used = 0;
		if (Dvar_GetBool(store_imageCreateDvar))
			state.buffer = reinterpret_cast<ID3D11Buffer *>(gfx::CreateGpuVertexBuffer(&gfx::g_renderer->buffers, count << 5));
		state.verts = static_cast<unsigned char *>(Store_SkinVirtualAlloc(state.total));
		if (!state.verts)
			Store_SkinAllocFatal();
	}
}

// The front end goes on to its other frame, which the render thread is done with.
void R_VkSkinFrameStart()
{
#ifdef T6_D3D12
	if (gfx::g_renderer != nullptr && r_dxAllResources)
	{
		const int way = Dvar_GetInt(r_dxAllResources);
		gfx::g_renderer->device.useRecords = gfx::g_renderer->device.allResources && way != 0;
		gfx::g_renderer->device.useIndirect = way != 2;
	}
#endif
	gfx::Renderer *const renderer = gfx::g_renderer;
#ifndef T6_D3D12
	// (read once by each draw, which then takes one way or the other: the renderer may be drawing)
	if (renderer != nullptr && r_vkTest)
		renderer->device.test = static_cast<uint32_t>(Dvar_GetInt(r_vkTest));
	if (renderer != nullptr && r_vkAllResources)
		renderer->device.useRecords = renderer->device.allResources && Dvar_GetBool(r_vkAllResources);
#endif
	if (renderer == nullptr || renderer->skinner.resources == nullptr || frontEndDataOut == nullptr)
		return;
	gfx::ResetSkinFrame(&renderer->skinner.frames[frontEndDataOut->skinnedCacheVb == &store_skinnedVertexPool[1] ? 1 : 0]);
}

// The render thread, before the frame's first draw.
void R_VkSkinModels(GfxBackEndData *data)
{
	gfx::Renderer *const renderer = gfx::g_renderer;
	GfxVertexBufferState *const cache = data->skinnedCacheVb;
	if (cache->buffer == nullptr || renderer->skinner.resources == nullptr)
		return;
	gfx::SkinFrame *const frame = &renderer->skinner.frames[cache == &store_skinnedVertexPool[1] ? 1 : 0];
	if (frame->jobCount == 0 && frame->copyCount == 0)
		return;
	gfx::PassState *const pass = gfx::RendererPass(renderer, DX(context));
	if (pass == nullptr)
		return;
	gfx::EndPass(pass);
	gfx::RendererPart(renderer, gfx::GPU_PART_MODELS);
	const int used = cache->used < cache->total ? cache->used : cache->total;
	gfx::RecordSkinning(&renderer->skinner, frame, pass->context, &reinterpret_cast<gfx::EngineBuffer *>(cache->buffer)->buffer,
	                    cache->verts, static_cast<uint32_t>(used));
	// a list has one pipeline, whatever kind it is: the next draw binds its own again
	pass->bound = {};
	pass->boundCommands = nullptr;
	gfx::RendererPart(renderer, gfx::GPU_PART_OTHER);
}
#endif
