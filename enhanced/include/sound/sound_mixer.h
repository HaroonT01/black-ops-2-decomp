// The game's sound mixer, for any output rate and block length (the original: Store MP 140565AC0 and what it calls, at
// 48 kHz in blocks of 256). No Windows calls and nothing of the exe's but the data it is given.
#pragma once
#include "sound/sound_output.h"

enum
{
	MIX_VOICES = 100,
	MIX_GROUPS = 9,
	MIX_ORIGINAL_BLOCK = 256,  // frames
	MIX_BLOCK_MOST = 256,
	MIX_RING = 0x2000,     // samples a sound's own buffer holds, for all its channels
};

struct SoundMixVoice  // the exe's, 140AF2380
{
	int state;  // 2: playing
	int done;
	int unknown_8[2];
	unsigned long long position;  // in 48 kHz frames
	float phase;                // between two samples
	int unknown_1C[15];
	int ended;  // 0x58: no more is coming
	int unknown_5C;
	const void *stream;
	const short *ring;  // 0x68
	unsigned int written;
	unsigned int waiting;
	int starved;
	int unknown_7C;
	float past[2][21];  // [channel][0]: the last sample out of the low-pass
	int channels;       // 0x128
	int gone;
	int late;
	int unknown_134[29];
};
static_assert(sizeof(SoundMixVoice) == 0x1A8, "voice");

struct SoundMixParams  // the exe's, one for each voice that plays
{
	int unknown_0[4];
	int group;
	float rate;         // 0x14: 48000
	float lowPass;      // dB
	float lowPassHigh;  // 0x1C
	float reverbShare;  // 0x20
	int unknown_24[15];
	float gains[2][SOUND_CHANNELS];     // 0x60: [of the sound's channels]
	float effects[2][SOUND_CHANNELS];   // 0x90: to the reverb
	float pitch;                        // 0xC0: its samples for each 48 kHz frame
	int paused, held;
	int pitched;  // 0xCC
};
static_assert(sizeof(SoundMixParams) == 0xD0, "voice parameters");

struct SoundMixBand
{
	int on;
	float gain, frequency, q;
};

struct SoundMixLimiter
{
	int on;
	float before, after, threshold, ratio, attack, release;
};

struct SoundMixRadio  // the sound of a radio or a blow to the head: distortion, a narrow band, a compressor
{
	float share, frequency, q, lowGain, lowFrequency, lowQ, square, before, after, clip, clipLast, release, threshold;
	int unknown_34[3];
};
static_assert(sizeof(SoundMixRadio) == 0x40, "radio");

struct SoundMixReverb
{
	float rate, smooth, early, late, earlyOut, unknown_14, unknown_18[4], gain, earlyFeedback, bassFeedback, highFeedback,
	    lateFeedback, unknown_3C, mix[3], highOut, earlySize, lateSize, turn, unknown_5C;
	int kind;
	float dark;  // 0x64
};

struct SoundMixSnapshot  // the exe's, 140D14588
{
	SoundMixReverb reverb;
	int unknown_68[10];
	float filmGains[2];  // 0x90
	int unknown_98[9];
	int uiLimited, speechLate, speechLimited;  // 0xBC
	SoundMixLimiter limiters[2];               // 0xC8
	SoundMixBand bands[4];                     // 0x100: low shelf, two peaks, high shelf
	float gain;
	float duckFrequency, duckGain, duckQ, duckLevel, duckAttack, duckRelease;  // 0x144
	SoundMixRadio radio[2];  // 0x15C: everything, the effects
};

struct SoundMixSetup
{
	int rate;    // 48000 or a multiple of it up to 192000
	int frames;  // in a block, up to MIX_BLOCK_MOST
	bool original;  // its faults too, to compare with it: a line between two samples where a sound is pitched, ...
};

void SoundMixer_Init(const SoundMixSetup *setup);
// The voices that play, onto silence. `ring[i]`: voice i's samples
void SoundMixer_Voices(SoundMixVoice *voices, const SoundMixParams *const *params, const short *const *rings);
// Sound from outside the mixer, onto a group's front speakers
void SoundMixer_Add(int group, int channel, const float *samples, float gain);
// All groups to 5.1, `frames` interleaved
void SoundMixer_Finish(const SoundMixSnapshot *snapshot, float *out);
