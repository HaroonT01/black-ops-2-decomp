// The rewritten mixer (enhanced/sound/sound_mixer.cpp) beside the original's code, both run natively: the exe's image is
// mapped where it was linked, its few calls outside go to stand-ins, and both mix the same voices and parameters.
// argv[1]: the image as loaded; argv[2]: whose. x86-64 Linux; built without PIE, so that the exe's addresses are free.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>
#include <immintrin.h>
#include <asm/prctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#include "sound/sound_mixer.h"

#define WIN64 __attribute__((ms_abi))
typedef unsigned char byte;

static byte *const EXE = reinterpret_cast<byte *>(0x140000000);
static const double PI = 3.14159265358979323846;

static void *WIN64 Set(void *p, int c, size_t n) { return memset(p, c, n); }
static void *WIN64 Copy(void *p, const void *from, size_t n) { return memcpy(p, from, n); }
static float WIN64 Power(float a, float b) { return powf(a, b); }
static float WIN64 Log10(float a) { return log10f(a); }
static float WIN64 Cosine(float a) { return cosf(a); }
static __m128 WIN64 SineAndCosine(float a) { return _mm_setr_ps(sinf(a), cosf(a), 0, 0); }
static int WIN64 Counter(long long *p) { *p = 0; return 1; }

struct Build
{
	const char *name;
	unsigned voice, reverb, master;                   // what is compared
	unsigned set, copy, counter;                      // imports' slots
	unsigned sineAndCosine, cosine, power, logarithm;  // the CRT's
};
static const Build BUILDS[] = {
	{"t6mp_msstore", 0x3E77F0, 0x5705F0, 0x3E5BD0, 0x8A79E0, 0x8A7A60, 0x8A7208, 0x890D60, 0x870BC2, 0x892CF0, 0x892CE4},
	{"t6zm_msstore", 0x3E79C0, 0x571950, 0x3E5DA0, 0x8A59E0, 0x8A5A60, 0x8A5208, 0x88E850, 0x86E6B2, 0x8907E0, 0x8907D4},
	{"t6sp_msstore", 0x325870, 0x4FA500, 0x323C70, 0x7389D0, 0x738988, 0x7381D0, 0x723B10, 0x703A76, 0x724DC0, 0x724DB4},
};
static Build s_build;

template <class F>
static void Slot(unsigned at, F *function)  // an import's
{
	memcpy(EXE + at, &function, 8);
}

template <class F>
static void Instead(unsigned at, F *function)  // mov rax, function; jmp rax
{
	EXE[at] = 0x48;
	EXE[at + 1] = 0xB8;
	memcpy(EXE + at + 2, &function, 8);
	EXE[at + 10] = 0xFF;
	EXE[at + 11] = 0xE0;
}

static void Load(const char *path, const char *name)
{
	for (const Build &build : BUILDS)
		if (!strcmp(build.name, name))
			s_build = build;
	if (mmap(EXE, 0x5000000, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) != EXE)
		exit(3);
	FILE *file = fopen(path, "rb");
	if (!file || fread(EXE, 1, 0x5000000, file) < 0x800000 || !s_build.name)
		exit(3);
	fclose(file);
	Slot(s_build.set, Set);
	Slot(s_build.copy, Copy);
	Slot(s_build.counter, Counter);
	Instead(s_build.sineAndCosine, SineAndCosine);
	Instead(s_build.cosine, Cosine);
	Instead(s_build.power, Power);
	Instead(s_build.logarithm, Log10);
	alignas(64) static byte teb[4096];
	syscall(SYS_arch_prctl, ARCH_SET_GS, teb);
}

typedef int(WIN64 *VoiceMix)(void *, const void *, float *, short *);                              // Store MP 1403E77F0
typedef void(WIN64 *Reverb)(void *, void *, void *, int, float *, float *, float *, float *);      // 1405705F0
typedef void(WIN64 *Master)(float *, float *, float *, float *, void *, void *, void *);           // 1403E5BD0

enum { VOICES = 24, BLOCK = MIX_ORIGINAL_BLOCK };
static SoundMixParams s_params[MIX_VOICES];
static SoundMixVoice s_voices[2][MIX_VOICES];
static short s_rings[2][MIX_VOICES][MIX_RING];
static long s_sent[2][MIX_VOICES];
static double s_only;  // Hz: a single tone instead of the voices' own sounds
alignas(16) static float s_snapshotRoom[0x80];
static SoundMixSnapshot &s_snapshot = *reinterpret_cast<SoundMixSnapshot *>(s_snapshotRoom);

static void Feed(int which)
{
	for (int i = 0; i < VOICES; ++i)
	{
		SoundMixVoice &voice = s_voices[which][i];
		const unsigned room = MIX_RING / voice.channels;
		if (voice.waiting >= 0x200)
			continue;
		for (; voice.waiting < room; ++voice.waiting, voice.written = (voice.written + 1) % room, ++s_sent[which][i])
			for (int c = 0; c < voice.channels; ++c)
			{
				const double t = s_sent[which][i] / 48000.0;
				const double x = s_only ? sin(2 * PI * s_only * t)
				                        : 0.75 * sin(2 * PI * (110 + 37 * i + c * 13) * t) + 0.25 * sin(2 * PI * (3000 + 211 * i) * t);
				s_rings[which][i][voice.written * voice.channels + c] = static_cast<short>(lrint(12000 * x));
			}
	}
}

static void Scene(int kind)
{
	std::mt19937 rng(3);
	const auto some = [&](float a, float b) { return a + (b - a) * (rng() / 4294967296.0f); };
	memset(s_snapshotRoom, 0, sizeof(s_snapshotRoom));
	SoundMixSnapshot &s = s_snapshot;
	SoundMixReverb &r = s.reverb;
	r.rate = 48000, r.smooth = 0.5f, r.early = r.late = 0.8f, r.earlyOut = 1, r.gain = 0.33f, r.earlyFeedback = 0.3f;
	r.bassFeedback = 0.6f, r.highFeedback = 0.4f, r.lateFeedback = 0.35f, r.mix[0] = 0.6f, r.mix[1] = 0.7f, r.mix[2] = 0.8f;
	r.highOut = 0.5f, r.earlySize = 1.7f, r.lateSize = 2.3f, r.turn = 0.45f, r.kind = kind & 1, r.dark = 0.6f;
	s.gain = 1;
	s.bands[0] = {1, 4, 200, 0.8f}, s.bands[1] = {1, -3, 900, 1.1f}, s.bands[2] = {1, 3, 3000, 0.9f}, s.bands[3] = {1, -5, 6000, 0.7f};
	s.limiters[0] = {1, 1.2f, 2, 0.25f, 4, 0.005f, 0.1f}, s.limiters[1] = {1, 1, 2, 0.5f, 8, 0.001f, 0.2f};
	s.duckFrequency = 1500, s.duckGain = 0.4f, s.duckQ = 0.7f, s.duckLevel = 0.0002f, s.duckAttack = 0.05f, s.duckRelease = 0.4f;
	if (kind & 2)
		for (SoundMixRadio &radio : s.radio)
			radio = {0.7f, 1800, 1.2f, -6, 400, 0.8f, 0.3f, 2, 1.5f, 0.8f, 0.9f, 0.05f, 0.2f};
	(kind & 2 ? s.speechLimited : s.speechLate) = 1;
	memset(s_params, 0, sizeof(s_params));
	memset(s_voices, 0, sizeof(s_voices));
	memset(s_rings, 0, sizeof(s_rings));
	memset(s_sent, 0, sizeof(s_sent));
	for (int i = 0; i < VOICES; ++i)
	{
		SoundMixParams &p = s_params[i];
		p.group = i % MIX_GROUPS, p.rate = 48000, p.lowPass = i % 3 == 0 ? -some(1, 30) : 0, p.lowPassHigh = some(0, 1);
		// (of a stereo sound the original turns only the left down, which the enhanced one doesn't)
		p.reverbShare = i % 5 == 0 ? 0.3f : 0, p.pitched = i % 2, p.pitch = p.pitched ? some(0.4f, 1.9f) : 1;
		for (int c = 0; c < 2; ++c)
			for (int to = 0; to < SOUND_CHANNELS; ++to)
				p.gains[c][to] = some(0, 0.12f), p.effects[c][to] = some(0, 0.08f);
		for (int which = 0; which < 2; ++which)
			s_voices[which][i].state = 2, s_voices[which][i].channels = 1 + (i % 4 == 3);
	}
}

static std::vector<float> Ours(const SoundMixSetup &setup, int seconds256)  // the front left
{
	SoundMixer_Init(&setup);
	const SoundMixParams *params[MIX_VOICES] = {};
	const short *rings[MIX_VOICES];
	for (int i = 0; i < MIX_VOICES; ++i)
		params[i] = i < VOICES ? &s_params[i] : nullptr, rings[i] = s_rings[1][i];
	std::vector<float> all;
	static float out[MIX_BLOCK_MOST * SOUND_CHANNELS];
	for (int frame = 0; frame < seconds256 * BLOCK; frame += setup.frames)
	{
		Feed(1);
		SoundMixer_Voices(s_voices[1], params, rings);
		SoundMixer_Finish(&s_snapshot, out);
		all.insert(all.end(), out, out + setup.frames * SOUND_CHANNELS);
	}
	return all;
}

static std::vector<float> Theirs(int blocks)
{
	alignas(64) static float mix[MIX_GROUPS * SOUND_CHANNELS * BLOCK], scratch[4096], planar[4096], more[4096], lines[4 * 0x8000];
	alignas(64) static byte reverb[0x260], master[0x7080];
	memset(reverb, 0, sizeof(reverb));
	memset(master, 0, sizeof(master));
	memset(lines, 0, sizeof(lines));
	std::vector<float> all;
	for (int block = 0; block < blocks; ++block)
	{
		Feed(0);
		memset(mix, 0, sizeof(mix));
		for (int i = 0; i < VOICES; ++i)
			reinterpret_cast<VoiceMix>(EXE + s_build.voice)(&s_voices[0][i], &s_params[i], mix, s_rings[0][i]);
		reinterpret_cast<Reverb>(EXE + s_build.reverb)(&s_snapshot, reverb, lines, BLOCK, mix, mix + BLOCK, mix + 4 * BLOCK, mix + 5 * BLOCK);
		float out[BLOCK * SOUND_CHANNELS];
		reinterpret_cast<Master>(EXE + s_build.master)(mix, out, planar, scratch, &s_snapshot, master, more);
		all.insert(all.end(), out, out + BLOCK * SOUND_CHANNELS);
	}
	return all;
}

static int s_failed;
static void Want(bool good, const char *what, double value)
{
	printf("%s %s: %.4g\n", good ? "ok  " : "FAIL", what, value);
	s_failed += !good;
}

// b against a, dB of a
static double Difference(const std::vector<float> &a, const std::vector<float> &b)
{
	double wrong = 0, whole = 0;
	for (size_t i = 0; i < a.size(); ++i)
		wrong += (a[i] - b[i]) * static_cast<double>(a[i] - b[i]), whole += a[i] * static_cast<double>(a[i]);
	return 10 * log10(wrong / whole + 1e-30);
}

// What is in a pitched tone besides the tone, dB
static double Dirt(const std::vector<float> &sound, double hz)
{
	double cc = 0, ss = 0, cs = 0, xc = 0, xs = 0, x2 = 0;
	const size_t frames = sound.size() / SOUND_CHANNELS;
	for (size_t i = frames / 4; i < frames; ++i)
	{
		const double x = sound[i * SOUND_CHANNELS], c = cos(2 * PI * hz * i / 48000), s = sin(2 * PI * hz * i / 48000);
		cc += c * c, ss += s * s, cs += c * s, xc += x * c, xs += x * s, x2 += x * x;
	}
	const double d = cc * ss - cs * cs, a = (xc * ss - xs * cs) / d, b = (xs * cc - xc * cs) / d, tone = a * xc + b * xs;
	return 10 * log10((x2 - tone) / tone);
}

int main(int, char **argv)
{
	Load(argv[1], argv[2]);
	char what[80];
	for (int kind = 0; kind < 4; ++kind)
	{
		Scene(kind);
		const std::vector<float> theirs = Theirs(300), ours = Ours({SOUND_RATE, BLOCK, true}, 300);
		snprintf(what, sizeof(what), "scene %d, against the original, dB", kind);
		const double off = Difference(theirs, ours);
		Want(off < -85, what, off);
		int apart = 0;
		for (int i = 0; i < VOICES; ++i)
			apart += s_voices[0][i].waiting != s_voices[1][i].waiting || s_voices[0][i].position != s_voices[1][i].position ||
			         fabsf(s_voices[0][i].phase - s_voices[1][i].phase) > 1e-4f;
		Want(apart == 0, "voices that are somewhere else afterwards", apart);
	}
	// short blocks sound the same: exactly, where nothing is smoothed over time
	Scene(0);
	s_snapshot.duckGain = 0;
	s_snapshot.reverb.smooth = 1;
	const std::vector<float> whole = Ours({SOUND_RATE, BLOCK, false}, 300);
	for (int frames : {128, 64, 32})
	{
		Scene(0);
		s_snapshot.duckGain = 0;
		s_snapshot.reverb.smooth = 1;
		const double off = Difference(whole, Ours({SOUND_RATE, frames, false}, 300));
		snprintf(what, sizeof(what), "blocks of %d against 256, dB", frames);
		Want(off < -60, what, off);  // the limiter looks at its gain at least every 32 frames, from another first one
	}
	// a pitched tone alone
	for (double hz : {1000.0, 6000.0, 10000.0})
	{
		double dirt[2];
		for (int original = 0; original < 2; ++original)
		{
			Scene(0);
			memset(s_snapshotRoom, 0, sizeof(s_snapshotRoom));
			s_snapshot.reverb.rate = 48000, s_snapshot.gain = 1;
			memset(s_params + 1, 0, sizeof(s_params) - sizeof(s_params[0]));
			for (int i = 1; i < VOICES; ++i)
				s_params[i].paused = 1;
			s_params[0].lowPass = 0, s_params[0].reverbShare = 0, s_params[0].pitched = 1, s_params[0].pitch = 1.0594631f, s_params[0].group = 1;
			s_params[0].gains[0][0] = 0.5f;
			s_only = hz;
			dirt[original] = Dirt(Ours({SOUND_RATE, 64, original != 0}, 200), hz * (static_cast<int>(1.0594631f * 32768) / 32768.0));
			s_only = 0;
		}
		snprintf(what, sizeof(what), "a semitone up from %.0f Hz, what isn't the tone, dB (the original's way %.0f)", hz, dirt[1]);
		Want(dirt[0] < -75, what, dirt[0]);
	}
	return s_failed != 0;
}
