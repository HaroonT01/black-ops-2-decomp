// enhanced/cgame_mp/cg_exact_time.cpp: the frame's exact time beside the game's milliseconds (P0237; enhanced/exact_time.h).
// Names made up, except the originals'.
#ifdef T6_STORE
#include "enhanced/exact_time.h"
#include "cgame_mp/cg_local_mp.h"
#include "client/client.h"
#include "qcommon/qcommon.h"
#include "qcommon/threads.h"
#include "universal/dvar.h"
#include "xanim/xanim_store.h"

float ExactClock::Frame(int now)
{
	// The offset may go this far: the average of three frames is up to about a millisecond off, and a clock that has
	// stopped (a pause) leaves it standing here.
	const float LIMIT = 1.5f;
	// Beyond this the game's clock jumped (a hitch it cut short, a kill cam, a map start): from there on again.
	const float JUMP = 5.0f;
	const float PULL = 0.02f;  // back to the game's clock, a little a frame

	const long long at = com_frameStart, frequency = com_frameStartFrequency;
	if (running && at == start && now == time)
		return offset;
	const int step = static_cast<int>(static_cast<unsigned>(now) - static_cast<unsigned>(time));
	const float passed = frequency > 0 ? static_cast<float>(at - start) * 1000.0f / static_cast<float>(frequency) : -1.0f;
	const float ahead = passed - static_cast<float>(step);
	before = offset;
	if (!running || passed < 0.0f || passed > 100.0f || step < 0 || ahead > JUMP || ahead < -JUMP)
		offset = 0.0f;
	else
	{
		offset = (offset + ahead) * (1.0f - PULL);
		offset = offset > LIMIT ? LIMIT : offset < -LIMIT ? -LIMIT : offset;
	}
	running = frequency > 0;
	time = now;
	start = at;
	return offset;
}

static ExactClock s_drawnClock;
static bool s_drawing;
static const dvar_t *cg_exactTime;

bool CG_ExactTime()
{
	if (!cg_exactTime)
		cg_exactTime = _Dvar_RegisterBool("cg_exactTime", true, DVAR_ARCHIVE,
		                                  "Draw motion at the frame's exact time instead of the last whole millisecond");
	return Dvar_GetBool(cg_exactTime);
}

#ifdef T6_STORE_SP
// The campaign's cg_t, as far as this reads it
struct CampaignCg
{
	unsigned char unknown0[0xC];
	int cubemapShot;
	unsigned char unknown10[0x24 - 0x10];
	int latestSnapshotNum;
	int latestSnapshotTime;
	snapshot_s *snap;
	snapshot_s *nextSnap;
	unsigned char unknown40[0x9C260 - 0x40];
	float frameInterpolation;
	int frametime;
	int time;
	int oldTime;
	unsigned char unknown9C270[0x9C278 - 0x9C270];
	int physicsTime;
	unsigned char unknown9C27C[0x9C290 - 0x9C27C];
	playerState_s predictedPlayerState;
};
static_assert(__builtin_offsetof(CampaignCg, snap) == 0x30 && __builtin_offsetof(CampaignCg, frameInterpolation) == 0x9C260 &&
              __builtin_offsetof(CampaignCg, predictedPlayerState) == 0x9C290, "CampaignCg");
static CampaignCg *Cg() { return reinterpret_cast<CampaignCg *>(cgArray); }
#else
static cg_t *Cg() { return cgArray; }
#endif

float CG_DrawnOffset(int atTime)
{
	return s_drawing && cgArray && atTime == Cg()->time && Sys_IsMainThread() ? s_drawnClock.offset : 0.0f;
}

float CG_DrawnFrametime(float seconds)
{
	if (!s_drawing || !cgArray || seconds != (float)Cg()->frametime * 0.001f || !Sys_IsMainThread())
		return seconds;
	const float exact = seconds + (s_drawnClock.offset - s_drawnClock.before) * 0.001f;
	return exact > 0.0f ? exact : 0.0f;
}

void CG_DrawnOffsetDone()
{
	s_drawing = false;
}

void DObjUpdateAnimTime(DObj *obj, float dtime, int notifyFlags);  // src/xanim/xanim_update_store.cpp

// 1404A76F0: a client model's animations go on by the time from frame to frame as it was.
void DObjUpdateClientInfo(DObj *obj, float dtime, int notifyFlags)
{
	DObjUpdateAnimTime(obj, CG_DrawnFrametime(dtime), notifyFlags);
}

// Everything between two snapshots follows frameInterpolation.
template <typename CG> static void DrawAtExactTime(CG *cg)
{
	s_drawing = cg->snap && CG_ExactTime();
	if (!s_drawing)
	{
		s_drawnClock.running = false;
		return;
	}
	const float offset = s_drawnClock.Frame(cg->time);
	if (offset == 0.0f || !cg->nextSnap)
		return;
	const int between = cg->nextSnap->serverTime - cg->snap->serverTime;
	const int since = cg->time - cg->snap->serverTime;
	if (between <= 0 || since < 0 || since > between)
		return;
	const float exact = ((float)since + offset) / (float)between;
	cg->frameInterpolation = exact < 0.0f ? 0.0f : exact > 1.0f ? 1.0f : exact;
}

#ifdef T6_STORE_SP
extern int g_processEvents;
extern int cg_itemLocalClientNum;
extern const dvar_t *campaign_snapshotRestartDvar;
extern bool campaign_snapshotRestartFlag;

snapshot_s *CG_ReadNextSnapshot(LocalClientNum_t localClientNum);
void CG_SetInitialSnapshot(LocalClientNum_t localClientNum, snapshot_s *snap);
void CG_SetNextSnap(LocalClientNum_t localClientNum, snapshot_s *snap);
void CG_TransitionSnapshot(LocalClientNum_t localClientNum);
void AimAssist_Setup(LocalClientNum_t localClientNum, const playerState_s *ps);
void CG_BuildItemList(LocalClientNum_t localClientNum, const snapshot_s *nextSnap);

// The campaign's client: its newest snapshot's number and time
struct CampaignClientSnap
{
	unsigned char unknown0[0xA0];
	int serverTime;
	int unknownA4;
	int messageNum;
};

// The campaign's 140495F30: as src/cgame_mp/cg_snapshot_mp.cpp, without the theater and the damage time.
static void CG_ReadSnapshots(LocalClientNum_t localClientNum)
{
	CampaignCg *cg = Cg();
	const CampaignClientSnap *cl = localClientNum < cl_maxLocalClients ? reinterpret_cast<const CampaignClientSnap *>(clients) : nullptr;
	g_processEvents = 0;
	const int newest = cl->messageNum;
	cg->latestSnapshotTime = cl->serverTime;
	if (newest < cg->latestSnapshotNum)
		Com_Error(ERR_DROP, "\x15" "CG_ProcessSnapshots: n < cgameGlob->latestSnapshotNum");
	cg->latestSnapshotNum = newest;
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
	const int from = cg->snap->serverTime, between = cg->nextSnap->serverTime - from;
	const float interpolation = between != 0 ? (float)(cg->time - from) / (float)between : 0.0f;
	cg->frameInterpolation = interpolation < 0.0f ? 0.0f : interpolation;
	for (;;)
	{
		if (cg->nextSnap == cg->snap || cg->cubemapShot != 0)
		{
			snapshot_s *snap = CG_ReadNextSnapshot(localClientNum);
			if (!snap)
				break;
			if (((cg->nextSnap->snapFlags ^ snap->snapFlags) & 4) != 0)
			{
				CG_SetInitialSnapshot(localClientNum, snap);
				CG_SetNextSnap(localClientNum, snap);
				CG_TransitionSnapshot(localClientNum);
				campaign_snapshotRestartFlag = false;
				Dvar_SetInt(campaign_snapshotRestartDvar, 0);
				continue;
			}
			if (snap->serverTime - cg->nextSnap->serverTime < 0)
				Com_Error(ERR_DROP, "\x15" "CG_ProcessSnapshots: Server time went backwards");
			CG_SetNextSnap(localClientNum, snap);
			*reinterpret_cast<int *>(reinterpret_cast<unsigned char *>(cg) + 0xD0A24) = snap->serverTime;  // bgs.latestSnapshotTime
			g_processEvents = 1;
		}
		if (cg->time - cg->snap->serverTime >= -1000 && cg->time - cg->nextSnap->serverTime < 0)
			break;
		CG_TransitionSnapshot(localClientNum);
	}
	if (cg_itemLocalClientNum != localClientNum)
		CG_BuildItemList(localClientNum, cg->nextSnap);
	const int first = cg->snap->serverTime;
	if (cg->time - first < 0)
	{
		cg->time = first;
		cg->oldTime = first;
		cg->physicsTime = first;
		*reinterpret_cast<int *>(reinterpret_cast<unsigned char *>(cg) + 0xD0A20) = first;  // bgs.time
	}
}
#else
void CG_ReadSnapshots(LocalClientNum_t localClientNum);  // src/cgame_mp/cg_snapshot_mp.cpp
#endif

// 14015DD00: the first thing a frame does with its time.
void CG_ProcessSnapshots(LocalClientNum_t localClientNum)
{
	CG_ReadSnapshots(localClientNum);
	DrawAtExactTime(Cg());
}
#endif
