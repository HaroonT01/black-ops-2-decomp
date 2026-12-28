// enhanced/cgame_mp/cg_exact_time.cpp: the frame's exact time beside the game's milliseconds (P0237; enhanced/exact_time.h).
// Names made up.
#ifdef T6_STORE
#include "enhanced/exact_time.h"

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
#endif
