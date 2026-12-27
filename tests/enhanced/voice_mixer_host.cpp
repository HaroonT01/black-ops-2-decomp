// Compare the packaged voice mixer with its baseline implementation, for players' voices and the microphone.
// The driver stays baseline so a machine without AVX2 can skip the test.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>
#include "enhanced/simd_cpu.h"
#include "groupvoice/voice_stream.h"

namespace reference {
#include "enhanced/groupvoice/voice_mixer.cpp"
}

static void Check(bool good, const char *what, int rate)
{
	if (good)
		return;
	printf("%s differs at %d Hz\n", what, rate);
	exit(1);
}

static void ComparePlayback(int rate, std::mt19937 &rng)
{
	const AudioDevice device = {AUDIO_FORMAT_FLOAT, 2, rate};
	VoiceMixer_Open(rate);
	reference::VoiceMixer_Open(rate);
	std::vector<short> voice(48000);
	const int frames = rate / 500;  // 2 ms
	std::vector<float> out(frames * 2), wanted(out);
	bool heard = false;
	for (int ms = 0, sent[2] = {}; ms < 900; ms += 2)
	{
		for (int talker = 0; talker < 2; ++talker)  // one comes too fast and one too slowly: played at another pace
			for (; sent[talker] < 48000 / 960 - 1 && sent[talker] * (talker ? 26 : 15) <= ms; ++sent[talker])
			{
				for (int i = 0; i < 960; ++i)
					voice[i] = static_cast<short>(rng() % 60000 - 30000);
				Check(VoiceMixer_Write(talker, voice.data(), 960) ==
				          reference::VoiceMixer_Write(talker, voice.data(), 960), "What a player sends", rate);
			}
		if (ms == 700)
		{
			VoiceMixer_StopTalker(0);
			reference::VoiceMixer_StopTalker(0);
		}
		VoiceMixer_Render(out.data(), frames, &device);
		reference::VoiceMixer_Render(wanted.data(), frames, &device);
		for (size_t i = 0; i < out.size(); ++i)
		{
			Check(fabsf(out[i] - wanted[i]) < 2e-6f, "A voice", rate);
			heard |= out[i] != 0.0f;
		}
		for (int talker = 0; talker < 2; ++talker)
			Check(VoiceMixer_IsPlaying(talker) == reference::VoiceMixer_IsPlaying(talker), "When a voice ends", rate);
	}
	Check(heard, "Silence", rate);
}

static void CompareMicrophone(int rate, std::mt19937 &rng)
{
	const AudioDevice device = {AUDIO_FORMAT_FLOAT, 1, rate};
	VoiceMic_Open(rate);
	reference::VoiceMic_Open(rate);
	std::vector<float> in(rate / 100);
	short out[960], wanted[960];
	int heard = 0;
	for (int turn = 0; turn < 20; ++turn)
	{
		for (float &value : in)
			value = static_cast<int>(rng()) / 2147483648.0f;
		VoiceMic_Capture(in.data(), static_cast<int>(in.size()), &device);
		reference::VoiceMic_Capture(in.data(), static_cast<int>(in.size()), &device);
		const int count = VoiceMic_Read(out, 960);
		Check(count == reference::VoiceMic_Read(wanted, 960), "How much the microphone hears", rate);
		for (int i = 0; i < count; ++i)
			Check(abs(out[i] - wanted[i]) <= 1, "The microphone", rate);  // rounded the other way
		heard += count;
	}
	Check(heard > 9000, "The microphone's length", rate);
}

int main()
{
	if (!HasAVX2())
		return 77;
	std::mt19937 rng(200);
	for (int talker = 0; talker < 2; ++talker)
	{
		VoiceMixer_SetVolume(talker, -300);
		reference::VoiceMixer_SetVolume(talker, -300);
	}
	const int rates[] = {8000, 44100, 48000, 96000, 192000, 768000};
	for (int rate : rates)
	{
		ComparePlayback(rate, rng);
		CompareMicrophone(rate, rng);
	}
	puts("voices matched the baseline mixer at 6 rates");
}
