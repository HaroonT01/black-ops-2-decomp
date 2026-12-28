// enhanced/gfx_d3d/r_model_lod.cpp: how far models keep their detail (P0224, B1359; every renderer).
//
// A model has up to four versions, each for a range of distances, and past the last one it isn't drawn at all. The
// original scales the distance by the field of view alone, as if every screen had the pixels of a 2012 console's: on a
// larger one the swaps and the vanishing props are the same distance away but far more pixels tall, and so plain to
// see. Here a model has to be as small in pixels as it was on 720 lines before it changes.
#define T6_SOURCE "gfx_d3d/r_scene.cpp"
#ifdef T6_STORE
#include "gfx_d3d/r_store_local.h"
#include "gfx_d3d/r_vidconfig.h"
#include "universal/dvar.h"

extern "C" {
extern const dvar_t *store_r_lockPvsInCode;
extern const float store_lockPvsOrigin[3];
extern const dvar_t *store_r_lodScaleRigid, *store_r_lodBiasRigid, *store_r_lodScaleSkinned, *store_r_lodBiasSkinned;
}

struct refdef_t;

namespace {

const float LOD_LINES = 720.0f;  // what the models' distances are for
const dvar_t *r_lodDistance;

template <class T>
inline const T &At(const void *base, unsigned offset)
{
	return *reinterpret_cast<const T *>(static_cast<const char *>(base) + offset);
}

// The scale follows the field of view when the view widens, or narrows by more than `threshold` (r_fovScaleThreshold*,
// constants in the Store build), so that a small change of it swaps nothing.
void SetRamp(GfxLodRamp *ramp, float viewScale, float threshold, float scale, float bias, float detail)
{
	if (ramp->appliedInvScale <= viewScale || ramp->appliedInvScale / viewScale > threshold)
		ramp->appliedInvScale = viewScale;
	ramp->scale = ramp->appliedInvScale * scale * detail;
	ramp->bias = ramp->appliedInvScale * bias * detail;
}

float DetailScale()
{
	if (!r_lodDistance)
		r_lodDistance = _Dvar_RegisterFloat("r_lodDistance", 2.0f, 0.5f, 8.0f, 1,
		                                    "How far away models keep their detail: 1 is until they are as small on the screen as on "
		                                    "720 lines in 2012, 2 (the default) twice as far");
	const float lines = static_cast<float>(vidConfig.displayHeight);
	return (lines > LOD_LINES ? LOD_LINES / lines : 1.0f) / Dvar_GetFloat(r_lodDistance);
}

}  // namespace

// MP 14070D670, ZM 14070B220, SP 1405AB8B0 (CoDMPServer_PC R_UpdateLodParms 00A1DE30)
extern "C" void Store_UpdateLodParms(const refdef_t *refdef, GfxLodParms *lodParms)
{
	const float *const origin = Dvar_GetBool(store_r_lockPvsInCode) ? store_lockPvsOrigin : &At<float>(refdef, 0x34);
	for (int i = 0; i < 3; ++i)
		lodParms->origin[i] = origin[i];
	lodParms->extracamLod = At<ExtraCamLodInfo>(refdef, 0x16FF4);
	const float view = At<float>(refdef, 0x28) * 2.1186731f, extracam = At<float>(refdef, 0x2C) * 2.1186731f;
	const float detail = DetailScale();
	const float rigid = Dvar_GetFloat(store_r_lodScaleRigid) * At<float>(refdef, 0x16F9C), rigidBias = Dvar_GetFloat(store_r_lodBiasRigid);
	const float skinned = Dvar_GetFloat(store_r_lodScaleSkinned) * At<float>(refdef, 0x16FA0), skinnedBias = Dvar_GetFloat(store_r_lodBiasSkinned);
	SetRamp(&lodParms->rampExtracam[0], extracam, 1.25f, rigid, rigidBias, detail);
	SetRamp(&lodParms->rampExtracam[1], extracam, 0.4f, skinned, skinnedBias, detail);
	SetRamp(&lodParms->ramp[0], view, 1.25f, rigid, rigidBias, detail);
	SetRamp(&lodParms->ramp[1], view, 0.4f, skinned, skinnedBias, detail);
}
#endif
