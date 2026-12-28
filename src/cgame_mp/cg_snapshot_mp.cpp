// cgame_mp/cg_snapshot_mp.cpp (CoDMPServer_PC: cg_snapshot_mp.obj), Store builds: which two snapshots a frame lies between.
#if defined(T6_STORE) && !defined(T6_STORE_SP)  // the campaign's: enhanced/cgame_mp/cg_exact_time.cpp

#include "cgame_mp/cg_local_mp.h"
#include "client/client.h"
#include "demo/demo.h"
#include "qcommon/qcommon.h"
#include "universal/dvar.h"

extern int g_processEvents;
extern int cg_itemLocalClientNum;
#ifdef T6_STORE_ZM
extern const dvar_t *ui_busyBlockIngameMenu;
#endif

snapshot_s *CG_ReadNextSnapshot(LocalClientNum_t localClientNum);
void CG_SetInitialSnapshot(LocalClientNum_t localClientNum, snapshot_s *snap);
void CG_SetNextSnap(LocalClientNum_t localClientNum, snapshot_s *snap);
void CG_TransitionSnapshot(LocalClientNum_t localClientNum);
void AimAssist_Setup(LocalClientNum_t localClientNum, const playerState_s *ps);
void CG_MapReset(LocalClientNum_t localClientNum);
void CG_UpdateViewWeaponAnim(LocalClientNum_t localClientNum, int newSnap);
void CG_BuildItemList(LocalClientNum_t localClientNum, const snapshot_s *nextSnap);

// 004442D0  cgame_mp/cg_ents_mp.cpp:1017 (inlined)
static inline void CG_SetFrameInterpolation()
{
	cg_t *cg = cgArray;
	const int from = cg->snap->serverTime;
	const int between = cg->nextSnap->serverTime - from;
	if (between == 0)
	{
		cg->frameInterpolation = 0.0f;
		return;
	}
	cg->frameInterpolation = (float)(cg->time - from) / (float)between;
	if (cg->frameInterpolation < 0.0f)
		cg->frameInterpolation = 0.0f;
}

static inline void CG_DropDamageTime(LocalClientNum_t localClientNum, cg_t *cg)
{
	if (cg->v_dmg_time != 0)
	{
		cg->v_dmg_time = 0;
		CG_UpdateViewWeaponAnim(localClientNum, 1);
	}
}

// The whole of CG_ProcessSnapshots: the enhanced build's does the same and goes on (P0237).
void CG_ReadSnapshots(LocalClientNum_t localClientNum)
{
	cg_t *cg = cgArray;
	const clientActive_t *cl = CL_GetLocalClientGlobals(localClientNum);
	g_processEvents = 0;
	const int newest = cl->snap.messageNum;
	cg->latestSnapshotTime = cl->snap.serverTime;
	if (newest != cg->latestSnapshotNum)
	{
		if (!Demo_IsPlaying() && newest < cg->latestSnapshotNum)
			Com_Error(ERR_DROP, "\x15" "CG_ProcessSnapshots: n < cgameGlob->latestSnapshotNum");
		cg->latestSnapshotNum = newest;
	}
	while (!cg->snap)
	{
		snapshot_s *snap = CG_ReadNextSnapshot(localClientNum);
		if (!snap)
			return;
		if ((snap->snapFlags & 2) == 0)
		{
			CG_SetInitialSnapshot(localClientNum, snap);
			CG_SetNextSnap(localClientNum, snap);
			CG_TransitionSnapshot(localClientNum);
			AimAssist_Setup(localClientNum, &cg->predictedPlayerState);
		}
	}
	CG_SetFrameInterpolation();
	for (;;)
	{
		if (cg->nextSnap == cg->snap || cg->cubemapShot != 0)
		{
			snapshot_s *snap = CG_ReadNextSnapshot(localClientNum);
			if (!snap)
			{
				CG_DropDamageTime(localClientNum, cg);
				break;
			}
			if (!Demo_IsPlaying())
			{
				if (((cg->nextSnap->snapFlags ^ snap->snapFlags) & 4) != 0)
				{
					// the map was restarted
					CG_MapReset(localClientNum);
					CG_SetInitialSnapshot(localClientNum, snap);
					CG_SetNextSnap(localClientNum, snap);
					CG_TransitionSnapshot(localClientNum);
#ifdef T6_STORE_ZM
					Dvar_SetInt(ui_busyBlockIngameMenu, 0);
#endif
					continue;
				}
				if (snap->serverTime - cg->nextSnap->serverTime < 0)
					Com_Error(ERR_DROP, "\x15" "CG_ProcessSnapshots: Server time went backwards");
			}
			CG_SetNextSnap(localClientNum, snap);
			CG_DropDamageTime(localClientNum, cg);
			cg->bgs.latestSnapshotTime = snap->serverTime;
			g_processEvents = 1;
		}
		if (cg->time - cg->snap->serverTime >= -1000 && cg->time - cg->nextSnap->serverTime < 0
		    && !(demo.playbackInited && demo.playback->jumpTimeFlag))
			break;
		CG_TransitionSnapshot(localClientNum);
	}
	if (cg_itemLocalClientNum != localClientNum)
		CG_BuildItemList(localClientNum, cg->nextSnap);
	const snapshot_s *snap = cg->snap;
	if (cg->time - snap->serverTime < 0)
	{
		cg->time = snap->serverTime;
		cg->oldTime = snap->serverTime;
		cg->physicsTime = snap->physicsTime;
		cg->bgs.time = snap->serverTime;
	}
}

// 004B4E00  cgame_mp/cg_snapshot_mp.cpp:2220 (Store MP 14015DD00, ZM 140160E60)
void CG_ProcessSnapshots(LocalClientNum_t localClientNum)
{
	CG_ReadSnapshots(localClientNum);
}
#endif
