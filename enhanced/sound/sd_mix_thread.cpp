// The mixer's thread (Store MP 140565AC0), enhanced (P0221): short blocks.
//
// The original mixes 256 frames at once, 5.3 ms, so a sound that starts waits for the block being mixed, and two blocks
// waiting to be played are 10.7 ms. Here a block is 64 frames, 1.3 ms, and the mixing itself is sound_mixer.cpp's. What
// feeds the voices (decoders, streams, the voices' own buffers) is still the exe's, called for each block as before.
#ifdef T6_STORE
#include "enhanced/wasapi.h"
#include "sound/sound_mixer.h"

struct SoundSubmitMutex  // tlAtomicMutex
{
	unsigned __int64 threadId;
	int lockCount;
	SoundSubmitMutex *self;
};

extern volatile int g_sd_threadRun;                     // 140A7B604
extern volatile int g_sd_threadExit;                    // 140A7B608
extern volatile unsigned int g_sd_buffersSubmitted;     // 140A7B60C
extern SoundMixVoice g_sd_voices[MIX_VOICES];           // 140AF2380
extern volatile int g_sd_voiceStop[MIX_VOICES];         // 140AFC980
extern SoundMixParams *volatile g_sd_voiceParam[MIX_VOICES];  // 140AFCF00
extern short g_sd_voiceSamples[MIX_VOICES][MIX_RING];   // 140AFD280
extern SoundMixSnapshot *volatile g_sd_mixNewParam;     // 140D14580
extern SoundMixSnapshot *g_sd_mixParam;                 // 140D14588
extern volatile long g_sd_mixParamsUsed;                // 140D240B4
extern bool (*g_sd_auxCallback)(float *samples, unsigned int frames, unsigned int channels);  // 140D240F0
extern bool (*g_sd_vcsCallback)(float *samples, unsigned int frames, unsigned int channels, bool *reverb);  // 140D240F8
extern void *g_sd_bufferReadyEvent;                     // 140D24120
extern volatile long g_sd_buffersFlying;                // 140D24128
extern SoundSubmitMutex g_sd_bufferSubmitMutex;         // 140A6F548
extern void *g_sd_streamEvent;                          // 144070040

void SD_DecodersUpdate();                    // 1403E4A00
void SD_VoicesUpdate();                      // 140567E10
void SD_VoiceFinish(SoundMixVoice *voice);   // 140567C40
void SND_PossiblyUpdate(int msec);           // 14056DF00
#ifndef T6_STORE_SP
void SD_RecordMix(const float *channels);  // 1405661B0: into a film being recorded, 256 frames
#endif

namespace {

enum
{
	PART = 256,  // frames: what sound from outside comes in, and the film recorder takes
	PARTS = PART / SOUND_BLOCK,
	OUTSIDE = 2,
	STOPPED = 3,
	WAIT_MS = 100,
	UPDATE_MS = 50,
	UPDATE_BLOCKS = 4 * PARTS,
	FILM_GROUP = 7,
};

struct Outside  // a film's or a chat's sound, front left and right
{
	alignas(16) float samples[2][PART];
	bool playing, reverb;
};
Outside s_outside[OUTSIDE];
int s_part;
alignas(16) float s_out[SOUND_BLOCK * SOUND_CHANNELS];
alignas(16) float s_record[SOUND_CHANNELS][PART];

void FinishStopped()
{
	for (int i = 0; i < MIX_VOICES; ++i)
	{
		if (g_sd_voiceStop[i])
			g_sd_voices[i].state = STOPPED;
		if (g_sd_voices[i].state == STOPPED)
			SD_VoiceFinish(&g_sd_voices[i]);
	}
}

void TakeNewParams()
{
	SoundMixSnapshot *const made = __atomic_exchange_n(&g_sd_mixNewParam, static_cast<SoundMixSnapshot *>(nullptr), __ATOMIC_ACQ_REL);
	if (!made)
		return;
	if (g_sd_mixParam)
	{
		reinterpret_cast<volatile int *>(g_sd_mixParam)[0x70 / 4] = 0;  // free
		_InterlockedDecrement(&g_sd_mixParamsUsed);
	}
	g_sd_mixParam = made;
}

void AddOutside()
{
	if (s_part == 0)
	{
		s_outside[0].playing = g_sd_auxCallback && g_sd_auxCallback(s_outside[0].samples[0], PART, 2);
		s_outside[1].reverb = false;
		s_outside[1].playing =
		    g_sd_vcsCallback && g_sd_vcsCallback(s_outside[1].samples[0], PART, 2, &s_outside[1].reverb);
	}
	for (int which = 0; which < OUTSIDE; ++which)
		for (int channel = 0; s_outside[which].playing && channel < 2; ++channel)
		{
			const float *const samples = s_outside[which].samples[channel] + s_part * SOUND_BLOCK;
			SoundMixer_Add(FILM_GROUP, channel, samples, g_sd_mixParam->filmGains[which]);
			if (s_outside[which].reverb)
				SoundMixer_Add(0, channel, samples, g_sd_mixParam->filmGains[which] * 0.25f);
		}
}

void Record()
{
#ifndef T6_STORE_SP
	for (int i = 0; i < SOUND_BLOCK; ++i)
		for (int channel = 0; channel < SOUND_CHANNELS; ++channel)
			s_record[channel][s_part * SOUND_BLOCK + i] = s_out[i * SOUND_CHANNELS + channel];
	if (s_part == PARTS - 1)
		SD_RecordMix(s_record[0]);
#endif
}

void Lock()  // against SD_OutputInit on another thread, as the sound restarts
{
	const unsigned __int64 self = GetCurrentThreadId();
	if (g_sd_bufferSubmitMutex.threadId == self)
	{
		++g_sd_bufferSubmitMutex.lockCount;
		return;
	}
	unsigned __int64 none = 0;
	while (!__atomic_compare_exchange_n(&g_sd_bufferSubmitMutex.self->threadId, &none, self, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
	{
		Sleep(0);
		none = 0;
	}
	g_sd_bufferSubmitMutex.lockCount = 1;
}

void Unlock()
{
	if (--g_sd_bufferSubmitMutex.lockCount == 0)
		__atomic_store_n(&g_sd_bufferSubmitMutex.threadId, 0ull, __ATOMIC_RELEASE);
}

void Mix()
{
	SD_DecodersUpdate();
	SetEvent(g_sd_streamEvent);
	SD_VoicesUpdate();
	TakeNewParams();
	const SoundMixParams *params[MIX_VOICES];
	const short *samples[MIX_VOICES];
	for (int i = 0; i < MIX_VOICES; ++i)
	{
		params[i] = g_sd_voiceParam[i];
		samples[i] = g_sd_voiceSamples[i];
	}
	SoundMixer_Voices(g_sd_voices, params, samples);
	if (g_sd_mixParam)
	{
		AddOutside();
		SoundMixer_Finish(g_sd_mixParam, s_out);
		Record();
	}
	else
		memset(s_out, 0, sizeof(s_out));
	s_part = (s_part + 1) % PARTS;
	Lock();
	_InterlockedExchangeAdd(&g_sd_buffersFlying, 1);
	SoundQueue_Submit(s_out);
	Unlock();
	const unsigned int submitted = g_sd_buffersSubmitted + 1;
	g_sd_buffersSubmitted = submitted;
	if (submitted % UPDATE_BLOCKS == 0)
		SND_PossiblyUpdate(UPDATE_MS);
}

}  // namespace

void SD_MixThread()
{
	g_sd_threadExit = 0;
	const SoundMixSetup setup = {SOUND_RATE, SOUND_BLOCK, false};
	SoundMixer_Init(&setup);
	while (g_sd_threadRun)
	{
		FinishStopped();
		if (g_sd_buffersFlying < SOUND_BLOCKS_MOST)
			Mix();
		else
			WaitForSingleObject(g_sd_bufferReadyEvent, WAIT_MS);
	}
	g_sd_threadExit = 1;
}
#endif
