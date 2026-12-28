// enhanced/gfx_d3d/r_picmip.cpp: how many of the largest mips of every texture are left out (P0225, B1361; every renderer).
//
// With the menu's texture setting on automatic the original asks DirectDraw 7 for the graphics card's memory: 32 bits
// of bytes, which can't hold the size of a card of today. When the number comes out under 700 MB the game loads normal and
// specular maps, or everything, at half size for the whole session. A card that runs this build has the memory for the
// textures of a 2012 game, so automatic is full size; only a PC with too little memory still gets less.
#define T6_SOURCE "gfx_d3d/r_image.cpp"
#ifdef T6_STORE
#include "universal/dvar.h"

extern "C" {
extern const dvar_t *store_r_picmip, *store_r_picmip_bump, *store_r_picmip_spec, *store_r_picmip_manual;
extern const dvar_t *store_sys_sysMB;
extern int store_imagePicmip, store_imagePicmipBump, store_imagePicmipSpec;
}

namespace {

const int MIN_SYSTEM_MB = 0xA00;  // the original's: with less, an eighth of the size

}

// MP 14073C0F0, ZM 140739C20, SP 1405DF1E0
extern "C" void Store_SetPicmip()
{
	if (store_r_picmip_manual && Dvar_GetBool(store_r_picmip_manual))
	{
		store_imagePicmip = Dvar_GetInt(store_r_picmip);
		store_imagePicmipBump = Dvar_GetInt(store_r_picmip_bump);
		store_imagePicmipSpec = Dvar_GetInt(store_r_picmip_spec);
		return;
	}
	const int picmip = !store_sys_sysMB || Dvar_GetInt(store_sys_sysMB) < MIN_SYSTEM_MB ? 3 : 0;
	store_imagePicmip = store_imagePicmipBump = store_imagePicmipSpec = picmip;
	Dvar_SetIntFromSource(store_r_picmip, picmip, DVAR_SOURCE_INTERNAL);
	Dvar_SetIntFromSource(store_r_picmip_bump, picmip, DVAR_SOURCE_INTERNAL);
	Dvar_SetIntFromSource(store_r_picmip_spec, picmip, DVAR_SOURCE_INTERNAL);
}
#endif
