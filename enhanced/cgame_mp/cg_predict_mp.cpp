// enhanced/cgame_mp/cg_predict_mp.cpp: the prediction of movement in fixed steps (P0095; enhanced/fixed_movement.h).
// CG_PredictPlayerState_Internal as in src/cgame_mp/cg_predict_mp.cpp, with these changes while cl_fixedMovement is 1:
// - The state after the last step is kept. In the air, where the original carries on from the last frame's prediction
//   until the next snapshot, it carries on from there, not from the end of the last partial step.
// - A prediction error is looked for there too: the time the last frame ended at is no command's any more.
// - Climbing a step (stairs) during a partial step has the time of the whole one, or the view would climb it again
//   every frame until then.
// - The state after a partial step has the time of its whole step. What is drawn from it seeds a shot's spread with that
//   time, as the server will: the impacts and tracers of a shot shown before its step is over are the server's.
// - The view looks where the newest frame looks, also in the frame a step ends with the angles of an earlier shot, and in
//   a frame too soon after the last for a command of its own.
// And what is drawn has the frame's exact time (P0237; enhanced/exact_time.h), which starts here: this runs once a frame,
// after the snapshots have been read and before anything is placed.
#define T6_ASSERT_DIR "c:\\t6\\code\\src\\cgame_mp\\"
#define T6_ASSERT_FILE T6_ASSERT_DIR "cg_predict_mp.cpp"
#define T6_SOURCE "cgame_mp/cg_predict_mp.cpp"
#ifdef T6_STORE

#include "bgame/bg_pmove_store.h"
#include "cgame_mp/cg_local_mp.h"
#include "client/client.h"
#include "demo/demo.h"
#include "enhanced/exact_time.h"
#include "enhanced/fixed_movement.h"
#include "qcommon/threads.h"
#include "universal/dvar.h"

#include <math.h>
#include <string.h>

struct centity_t;
extern pmove_t cg_pmove[1];
extern int cg_itemEntityCount;
extern centity_t *cg_itemEntities[512];
extern const dvar_t *cg_nopredict;
extern const dvar_t *cg_viewZSmoothingMin;
extern const dvar_t *cg_viewZSmoothingMax;
extern const dvar_t *cg_viewZSmoothingTime;

void CG_InterpolatePlayerState(LocalClientNum_t localClientNum, int grabAngles);
void CG_InterpolatePlayerStateViewAngles(LocalClientNum_t localClientNum, playerState_s *out);
void CG_TouchItem(LocalClientNum_t localClientNum, centity_t *cent);
bool CG_Vehicle_UsingVehicle(LocalClientNum_t localClientNum, int clientNum);
bool CG_Vehicle_UsingRemoteControlVehicle(LocalClientNum_t localClientNum, int clientNum);
void CG_Vehicle_SeatTransformForPlayer(LocalClientNum_t localClientNum, int clientNum, vec3_t *origin, vec3_t *angles);
void Demo_FreeCameraMove(LocalClientNum_t localClientNum, usercmd_s *cmd);
void BG_AdjustPositionForMover(unsigned char handler, LocalClientNum_t localClientNum, int moverNum, int fromTime,
                               int toTime, vec3_t *origin, vec3_t *angles);
void CL_SetStance(LocalClientNum_t localClientNum, StanceState stance);

// 00910F60  demo/demo_playback.cpp:2627 (inlined)
static inline bool Demo_IsCreatingHighlightReelKillcam()
{
	return Demo_IsPlaying() && demo.playbackInited && (demo.playbackMode >> 1 & 1) != 0
	       && demo.playback->creatingHighlightReelKillcam;
}

// client_mp/cl_cgame_mp.cpp (inlined): a turning vehicle seat turns a command still to be predicted
static inline void CL_AdjustUserCmdAngles(LocalClientNum_t localClientNum, int cmdNumber, const float *delta)
{
	clientActive_t *cl = CL_GetLocalClientGlobals(localClientNum);
	if (cmdNumber > cl->cmdNumber)
		Com_Error(ERR_DROP, "\x15" "CL_AdjustUserCmdAngles: %i >= %i", cmdNumber, cl->cmdNumber);
	if (cmdNumber <= cl->cmdNumber - 128)
		return;
	usercmd_s *cmd = &cl->cmds[cmdNumber & 0x7F];
	for (int i = 0; i < 3; ++i)
		cmd->angles[i] = (int)(delta[i] * (65536.0f / 360.0f) + (float)cmd->angles[i]) & 0xFFFF;
}

// 00483550  cgame_mp/cg_predict_mp.cpp:145 (inlined)
static inline void CG_TouchItemPrediction(LocalClientNum_t localClientNum)
{
	if ((unsigned int)cgArray->predictedPlayerState.pm_type >= 2)
		return;
	for (int i = 0; i < cg_itemEntityCount; ++i)
		CG_TouchItem(localClientNum, cg_itemEntities[i]);
}

static inline void CopyVec3(vec3_t *to, const vec3_t *from)
{
	to->v[0] = from->v[0];
	to->v[1] = from->v[1];
	to->v[2] = from->v[2];
}

// The state after the last step, and the last frame's end of it
static playerState_s s_stepState;
static bool s_stepValid;

bool CG_PredictedStep(int *commandTime, vec3_t *origin, vec3_t *velocity)
{
	if (!s_stepValid)
		return false;
	*commandTime = s_stepState.commandTime;
	*origin = s_stepState.origin;
	*velocity = s_stepState.velocity;
	return true;
}

static float ShortAngleDelta(int to, int from)
{
	return (float)(short)(to - from) * (360.0f / 65536.0f);
}

// ---- the frame's exact time (P0237) ----------------------------------------------------------------------------------
static ExactClock s_drawnClock, s_commandClock;
static float s_drawnOffset;
static const dvar_t *cg_exactTime;

bool CG_ExactTime()
{
	if (!cg_exactTime)
		cg_exactTime = _Dvar_RegisterBool("cg_exactTime", true, DVAR_ARCHIVE,
		                                  "Draw motion at the frame's exact time instead of the last whole millisecond");
	return Dvar_GetBool(cg_exactTime);
}

float CG_DrawnOffset(int atTime)
{
	return s_drawnOffset != 0.0f && cgArray && atTime == cgArray->time && Sys_IsMainThread() ? s_drawnOffset : 0.0f;
}

void CG_DrawnOffsetDone()
{
	s_drawnOffset = 0.0f;
}

// Everything between two snapshots follows frameInterpolation: CG_ProcessSnapshots 14015DD00's, with the offset.
static void DrawAtExactTime(cg_t *cg)
{
	s_drawnOffset = CG_ExactTime() ? s_drawnClock.Frame(cg->time) : 0.0f;
	if (s_drawnOffset == 0.0f || !cg->snap || !cg->nextSnap)
		return;
	const int between = cg->nextSnap->serverTime - cg->snap->serverTime;
	if (between <= 0)
		return;
	const float whole = (float)(cg->time - cg->snap->serverTime) / (float)between;
	if (whole < 0.0f || whole > 1.0f)
		return;
	const float exact = ((float)(cg->time - cg->snap->serverTime) + s_drawnOffset) / (float)between;
	cg->frameInterpolation = exact < 0.0f ? 0.0f : exact > 1.0f ? 1.0f : exact;
}

// One's own player: from the newest command's time, a whole millisecond, along its velocity. Pmove has already taken what
// a wall or the floor stops out of that. The steps go on from their own state, which this leaves alone.
static void MoveToExactTime(playerState_s *ps, const usercmd_s *newest)
{
	const float offset = CG_ExactTime() ? s_commandClock.Frame(newest->serverTime) : 0.0f;
	if (offset == 0.0f || ps->pm_type != 0 || (ps->pm_flags & PMF_FROZEN) != 0 || (ps->eFlags & EF_VEHICLE_DRIVER) != 0 ||
	    (ps->linkFlags & 4) != 0)
		return;
	for (int i = 0; i < 3; ++i)
		ps->origin.v[i] += ps->velocity.v[i] * offset * 0.001f;
}

// Turns the predicted view from the last command run to the newest frame's angles, when the view is the command's (dead,
// mounted, driving or otherwise held views aren't) and within the pitch Pmove allows.
static void LookAtNewestAngles(playerState_s *ps, const usercmd_s *run)
{
	const int *angles = CL_NewestAngles();
	float turned[2];
	for (int i = 0; i < 2; ++i)
	{
		const float off = ps->viewangles.v[i] - (float)(short)run->angles[i] * (360.0f / 65536.0f) - ps->delta_angles.v[i];
		if (fabsf(off - 360.0f * (float)(int)(off / 360.0f + (off < 0.0f ? -0.5f : 0.5f))) > 0.02f)  // whole turns aside
			return;
		turned[i] = ps->viewangles.v[i] + ShortAngleDelta(angles[i], run->angles[i]);
	}
	if (fabsf(turned[0]) > 85.0f)
		return;
	ps->viewangles.v[0] = turned[0];
	ps->viewangles.v[1] = turned[1];
}

// 004846E0  cgame_mp/cg_predict_mp.cpp:569
// Store MP 140123A90, ZM 1401260D0. The Store fixes cg_errorDecay at 100 ms and drops cg_synchronousClients, cg_showmiss
// and the prints; watching a film or another player also moves the view with the platform it stands on.
void CG_PredictPlayerState_Internal(LocalClientNum_t localClientNum)
{
	cg_t *cg = cgArray;
	DrawAtExactTime(cg);
	const bool fixed = CL_FixedMovement();
	const bool hadStep = fixed && s_stepValid;
	const int oldStepTime = s_stepState.commandTime;
	const vec3_t oldStepOrigin = s_stepState.origin;
	s_stepValid = false;
	const playerState_s *snapPs = &cg->nextSnap->ps;
	usercmd_s latestCmd;
	latestCmd.button_bits.array[0] = 0;
	latestCmd.button_bits.array[1] = 0;
	const int current = CL_GetLocalClientGlobals(localClientNum)->cmdNumber;

	if (Demo_IsAnyFreeMoveCamera())
	{
		CG_InterpolatePlayerState(localClientNum, 0);
		if (!Demo_IsCreatingHighlightReelKillcam())
		{
			CL_GetUserCmd(localClientNum, current, &latestCmd);
			Demo_FreeCameraMove(localClientNum, &latestCmd);
		}
		return;
	}
	if (cg->demoType != 0 || (snapPs->otherFlags & 2) != 0)
	{
		CG_InterpolatePlayerState(localClientNum, 0);
		const int from = cg->snap->ps.commandTime;
		vec3_t angles;
		CopyVec3(&angles, &cg->predictedPlayerState.viewangles);
		BG_AdjustPositionForMover(0, localClientNum, cg->predictedPlayerState.moverEntityNum,
		                          (int)((float)(cg->nextSnap->ps.commandTime - from) * cg->frameInterpolation + (float)from),
		                          cg->time, &cg->predictedPlayerState.origin, &angles);
		return;
	}
	if (Dvar_GetBool(cg_nopredict))
	{
		CG_InterpolatePlayerState(localClientNum, 1);
		return;
	}

	pmove_t *pm = &cg_pmove[localClientNum];
	playerState_s *predicted = &cg->predictedPlayerState;
	pm->localClientNum = localClientNum;
	pm->handler = 0;
	pm->ps = predicted;
	pm->tracemask = snapPs->pm_type == 5 ? 0x800811 : predicted->pm_type < 10 ? 0x2818011 : 0x810011;
	pm->viewChange = 0.0f;
	pm->viewChangeTime = cg->stepViewStart;

	const int oldest = current - 127;
	usercmd_s oldestCmd;
	if (!CL_GetUserCmd(localClientNum, oldest, &oldestCmd))
		return;
	CL_GetUserCmd(localClientNum, current, &latestCmd);

	// in the air the prediction carries on from the last frame's until the next snapshot
	if (cg->nextSnap->serverTime != cg->lastPlayerStateOverride
	    || (unsigned int)(predicted->groundEntityNum - 0x3FE) > 1)
	{
		memcpy(predicted, snapPs, sizeof(playerState_s));
		cg->lastPlayerStateOverride = cg->nextSnap->serverTime;
	}
	else if (hadStep)
		memcpy(predicted, &s_stepState, sizeof(playerState_s));
	else if (fixed)
		memcpy(predicted, snapPs, sizeof(playerState_s));
	if ((snapPs->eFlags & EF_VEHICLE_DRIVER) != 0 && (unsigned int)(snapPs->vehiclePos - 1) < 4 && snapPs->leanf > 0.0f)
		CopyVec3(&predicted->viewangles, &cg->oldViewangles);
	if (CG_Vehicle_UsingVehicle(localClientNum, snapPs->clientNum)
	    && !CG_Vehicle_UsingRemoteControlVehicle(localClientNum, snapPs->clientNum))
	{
		vec3_t seatAngles;
		CG_Vehicle_SeatTransformForPlayer(localClientNum, snapPs->clientNum, &predicted->origin, &seatAngles);
	}
	if ((predicted->pm_type == 1 || predicted->pm_type == 0xB || (predicted->linkFlags & 4) != 0)
	    && (predicted->eFlags & EF_VEHICLE_DRIVER) == 0)
		CG_InterpolatePlayerState(localClientNum, 0);
	CG_InterpolatePlayerStateViewAngles(localClientNum, predicted);

	const int lastStep = fixed && CL_HasPartialStep() ? current - 1 : current;
	const int errorTime = hadStep ? oldStepTime : cg->oldCommandTime;
	const vec3_t errorOrigin = hadStep ? oldStepOrigin : cg->oldOrigin;
	const usercmd_s *run = nullptr;
	usercmd_s runCmd;
	if (snapPs->commandTime < latestCmd.serverTime)
	{
		for (int cmdNum = oldest; cmdNum <= current; ++cmdNum)
		{
			if (cmdNum > lastStep)
			{
				memcpy(&s_stepState, predicted, sizeof(playerState_s));
				s_stepValid = true;
			}
			CL_GetUserCmd(localClientNum, cmdNum, &pm->cmd);
			if (pm->cmd.serverTime <= predicted->commandTime || pm->cmd.serverTime > latestCmd.serverTime)
				continue;
			if (!CL_GetUserCmd(localClientNum, cmdNum - 1, &pm->oldcmd))
				continue;
			if (predicted->commandTime == errorTime)
			{
				// where the last frame ended: a different place now is an error to fade out over 100 ms
				const float x = errorOrigin.v[0] - predicted->origin.v[0];
				const float y = errorOrigin.v[1] - predicted->origin.v[1];
				const float z = errorOrigin.v[2] - predicted->origin.v[2];
				if (sqrtf(y * y + x * x + z * z) > 0.1f)
				{
					float left = (100.0f - (float)(cg->time - cg->predictedErrorTime)) * 0.01f;
					left = left > 0.0f ? left : 0.0f;
					cg->predictedError.v[0] = left * cg->predictedError.v[0] + x;
					cg->predictedError.v[1] = y + left * cg->predictedError.v[1];
					cg->predictedError.v[2] = z + left * cg->predictedError.v[2];
					cg->predictedErrorTime = cg->oldTime;
				}
			}
			vec3_t before;
			CopyVec3(&before, &pm->ps->delta_angles);
			const int viewChangeTime = pm->viewChangeTime;
			Pmove(pm);
			if (fixed && pm->viewChangeTime != viewChangeTime)
				pm->viewChangeTime = CL_StepTime(pm->viewChangeTime);
			runCmd = pm->cmd;
			run = &runCmd;
			playerState_s *ps = pm->ps;
			if ((ps->eFlags & EF_VEHICLE_DRIVER) != 0 && (unsigned int)(ps->vehiclePos - 1) < 4)
			{
				const float turned[3] = {ps->delta_angles.v[0] - before.v[0], ps->delta_angles.v[1] - before.v[1],
				                         ps->delta_angles.v[2] - before.v[2]};
				clientActive_t *cl = CL_GetLocalClientGlobals(localClientNum);
				for (int i = 0; i < 3; ++i)
					cl->viewangles.v[i] = turned[i] + cl->viewangles.v[i];
				for (int i = cmdNum; i <= current; ++i)
					CL_AdjustUserCmdAngles(localClientNum, i, turned);
				CopyVec3(&pm->ps->delta_angles, &before);
			}
			CG_TouchItemPrediction(localClientNum);
		}
	}
	else if (!cg->playerTeleported)
		CopyVec3(&predicted->viewangles, &cg->oldViewangles);
	if (fixed && !s_stepValid)
	{
		memcpy(&s_stepState, predicted, sizeof(playerState_s));
		s_stepValid = true;
	}
	if (fixed && run && predicted->pm_type == 0 && (predicted->pm_flags & PMF_FROZEN) == 0
	    && (predicted->eFlags & EF_VEHICLE_DRIVER) == 0)
		LookAtNewestAngles(predicted, run);
	if (fixed && run && !CG_Vehicle_UsingVehicle(localClientNum, snapPs->clientNum))
		MoveToExactTime(predicted, &latestCmd);
	if (fixed && run && CL_HasPartialStep())
		predicted->commandTime = CL_StepTime(predicted->commandTime);

	if ((predicted->pm_flags & 0x400) != 0)
		CL_SetStance(localClientNum, CL_STANCE_STAND);
	if (predicted->cursorHint == 0)
	{
		predicted->cursorHintString = -1;
		predicted->cursorHintEntIndex = 0x3FF;
	}

	// climbing a step: the view follows over cg_viewZSmoothingTime
	const float smoothing = Dvar_GetFloat(cg_viewZSmoothingTime);
	if (pm->viewChange != 0.0f && pm->viewChangeTime != cg->stepViewStart && !cg->playerTeleported && snapPs->pm_type == 0)
	{
		if (Dvar_GetFloat(cg_viewZSmoothingMin) <= fabsf(pm->viewChange))
		{
			float change = 0.0f;
			if ((float)(cg->time - cg->stepViewStart) < smoothing * 1000.0f)
			{
				const int elapsed = pm->viewChangeTime - cg->stepViewStart;
				const int duration = (int)(smoothing * 1000.0f);
				if (elapsed >= 0 && elapsed < duration)
					change = (1.0f - (float)elapsed / (float)duration) * cg->stepViewChange;
			}
			float limit = Dvar_GetFloat(cg_viewZSmoothingMax);
			change += pm->viewChange;
			if (change > 0.0f)
				cg->stepViewChange = change - limit < 0.0f ? change : limit;
			else
				cg->stepViewChange = -limit - change < 0.0f ? change : -limit;
			cg->stepViewStart = pm->viewChangeTime;
			return;
		}
	}
	if ((float)(cg->time - cg->stepViewStart) > smoothing * 1000.0f)
		cg->stepViewChange = 0.0f;
}
#endif
