// enhanced/bgame/bg_misc_trajectory.cpp: where something on a known path is, at the frame's exact time (P0237;
// enhanced/exact_time.h). BG_EvaluateTrajectory as in src/bgame/bg_misc_store.cpp apart from the offset.
#if defined(T6_STORE) && !defined(T6_STORE_SP)

#include "bgame/bg_misc_store.h"
#include "enhanced/exact_time.h"
#include "game_mp/g_local_mp.h"
#include "qcommon/qcommon.h"
#include "universal/com_math.h"
#include "universal/dvar.h"
#include <math.h>

extern const dvar_t *bg_gravity;
extern const dvar_t *bg_lowGravity;
extern const dvar_t *bg_moonGravity;

namespace
{
enum trType_t
{
	TR_STATIONARY = 0,
	TR_INTERPOLATE = 1,
	TR_LINEAR = 3,
	TR_LINEAR_STOP = 4,
	TR_SINE = 5,
	TR_GRAVITY = 6,
	TR_LOW_GRAVITY = 7,
	TR_ACCELERATE = 8,
	TR_DECELERATE = 9,
	TR_PHYSICS = 10,
	TR_XDOLL = 11,
	TR_RAGDOLL = 12,
	TR_RAGDOLL_GRAVITY = 13,
	TR_RAGDOLL_INTERPOLATE = 14,
	TR_MOON_GRAVITY = 15,
};

const dvar_t *TrajectoryGravity(unsigned char type)
{
	if (type == TR_LOW_GRAVITY)
		return bg_lowGravity;
	if (type == TR_MOON_GRAVITY)
		return bg_moonGravity;
	return bg_gravity;
}

float TrajectoryPhase(const trajectory_t *tr, float since)
{
	const float halfPhase = (since / (float)tr->trDuration) * 3.1415927f;
	return halfPhase + halfPhase;
}

void TrajectoryOffset(const trajectory_t *tr, float scale, vec3_t &result)
{
	for (int i = 0; i < 3; ++i)
		result[i] = scale * tr->trDelta[i] + tr->trBase[i];
}

// The time since the start, up to the end of one that stops
float Until(const trajectory_t *tr, int atTime, float offset)
{
	if (atTime > tr->trTime + tr->trDuration)
		return (float)tr->trDuration;
	const float since = (float)(atTime - tr->trTime) + offset;
	return offset > 0.0f && since > (float)tr->trDuration ? (float)tr->trDuration : since;
}

// and not before the start either
float Since(const trajectory_t *tr, int atTime, float offset)
{
	const float since = Until(tr, atTime, offset);
	return since > 0.0f ? since : 0.0f;
}
}

// 0093C710  bg_misc.cpp:1718 (14061F900), the internal switch. Callers handle stationary and interpolated
// positions before reaching this function. Enhanced (P0237): the client's drawing asks for the frame's exact time.
void BG_EvaluateTrajectory(const trajectory_t *tr, int atTime, vec3_t &result)
{
	// (added to nothing at any other time and place, which leaves every bit as it was)
	const float offset = CG_DrawnOffset(atTime);
	switch (tr->trType)
	{
	case TR_LINEAR:
	case TR_XDOLL:
	case TR_RAGDOLL:
		TrajectoryOffset(tr, ((float)(atTime - tr->trTime) + offset) * 0.001f, result);
		return;
	case TR_LINEAR_STOP:
		TrajectoryOffset(tr, Since(tr, atTime, offset) * 0.001f, result);
		return;
	case TR_SINE:
		if (!tr->trDuration)
			result = tr->trBase;
		else
			TrajectoryOffset(tr, sinf(TrajectoryPhase(tr, (float)(atTime - tr->trTime) + offset)), result);
		return;
	case TR_GRAVITY:
	case TR_RAGDOLL_GRAVITY:
	case TR_LOW_GRAVITY:
	case TR_MOON_GRAVITY:
	{
		const float t = ((float)(atTime - tr->trTime) + offset) * 0.001f;
		TrajectoryOffset(tr, t, result);
		result.z -= (t * t) * (Dvar_GetFloat(TrajectoryGravity(tr->trType)) * 0.5f);
		return;
	}
	case TR_ACCELERATE:
	case TR_DECELERATE:
	{
		if (!tr->trDuration)
		{
			result = tr->trBase;
			return;
		}
		const float t = Until(tr, atTime, offset) * 0.001f;
		const vec3_t &v = tr->trDelta;
		const float length = __builtin_sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
		const float inverse = 1.0f / (length > 0.0f ? length : 1.0f);
		for (int i = 0; i < 3; ++i)
			result[i] = v[i] * inverse;
		const bool decel = tr->trType == TR_DECELERATE;
		const float halfAccel = ((decel ? -0.5f : 0.5f) / 0.001f) / (float)tr->trDuration * length;
		for (int i = 0; i < 3; ++i)
		{
			const float base = decel ? t * v[i] + tr->trBase[i] : tr->trBase[i];
			result[i] = base + halfAccel * (t * t) * result[i];
		}
		return;
	}
	default:
		Com_Error(ERR_DROP, "\x15" "BG_EvaluateTrajectory: unknown trType: %i", tr->trType);
	}
}
#endif
