// xanim/xanim.cpp (CoDMPServer_PC: xanim.obj), Store builds: a client model's animations moved on by a frame.
#ifdef T6_STORE

#include "xanim/xanim_store.h"
#include "win32/win_shared.h"
#include <intrin.h>
#include <windows.h>

void XAnimUpdateOldTime(DObj *obj, unsigned int infoIndex, XAnimState *syncState, float dtime, bool parentHasTime, bool *childHasTime);
void XAnimUpdateTimeAndNotetrack(const DObj *obj, unsigned int infoIndex, float dtime, int notifyFlags);

// The whole of DObjUpdateClientInfo: the enhanced build's gives it a time of its own (P0237).
void DObjUpdateAnimTime(DObj *obj, float dtime, int notifyFlags)
{
	// 007A8220  DObjLock (inlined)
	while (obj->locked != 0 || _InterlockedCompareExchange((volatile LONG *)&obj->locked, 1, 0) != 0)
		Sleep(0);
	const volatile XAnimTree_s *tree = obj->tree;
	if (tree && tree->children)
	{
		XAnimState syncState;
		bool childHasTime;
		syncState.currentAnimTime = 0.0f;
		syncState.cycleCount = 0;
		XAnimUpdateOldTime(obj, tree->children, &syncState, dtime, true, &childHasTime);
		if (tree->children)
			XAnimUpdateTimeAndNotetrack(obj, tree->children, dtime, notifyFlags);
	}
	obj->locked = 0;
}

// 007AE7F0  xanim/xanim.cpp:3332 (Store MP 1404A76F0, ZM 1404A8380, SP 140425840)
void DObjUpdateClientInfo(DObj *obj, float dtime, int notifyFlags)
{
	DObjUpdateAnimTime(obj, dtime, notifyFlags);
}
#endif
