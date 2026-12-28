// What is drawn, at the frame's exact time (P0237, records/bugs.tsv B1362).
//
// The game counts whole milliseconds, and the client's clock takes the average of three frames of them: at 240 frames a
// second, 4.17 ms apart, everything is moved by 4 or 5 ms. The game's times stay as they are (the server, fire rates,
// scripts and films depend on them). Kept beside them is how far the frame really is from the time it was given, on the
// performance counter, and what is drawn is placed there: other players and objects between two snapshots, one's own
// player along its velocity, and what flies on a known path.
#pragma once

// The frame's start on the performance counter, and its frequency (enhanced/qcommon/common.cpp)
extern long long com_frameStart, com_frameStartFrequency;

// A clock beside one of the game's millisecond clocks that goes evenly.
struct ExactClock
{
	int time;          // the game's, the last frame
	long long start;   // that frame's
	float offset;      // how far after `time` it really was, in ms
	float before;      // and the frame before that
	bool running;

	// The offset of the frame that has `now`; the same again however often one frame asks.
	float Frame(int now);
};

// cg_exactTime: 1 (the default) as above, 0 the original's whole milliseconds
bool CG_ExactTime();

// The milliseconds after cg->time that are being drawn; 0 outside the client's drawing, on other threads and when off.
float CG_DrawnOffset(int atTime);

// The time since the last frame, for `seconds` when that is cg->frametime; under the same conditions.
float CG_DrawnFrametime(float seconds);

// The drawing of a frame is over (enhanced/client_mp/cl_scrn_mp.cpp, enhanced/campaign/cl_scrn_sp.cpp).
void CG_DrawnOffsetDone();
