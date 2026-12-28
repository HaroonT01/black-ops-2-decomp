// The game's sound mixer rewritten for any output rate and block length (sound/sound_mixer.h).
//
// The original mixes blocks of 256 frames at 48 kHz, and both are in its arithmetic: filters for 48 kHz, and smoothing
// in steps of one block. Here every filter is made for the rate, and a smoothing step is as large as the time it is for.
// At 48 kHz with 256 frames each formula is the original's.
#ifdef T6_STORE
#include "sound/sound_mixer.h"
#include <math.h>
#include <string.h>

namespace {

enum
{
	BASS = 3,
	TAPS = 32,
	PHASES = 128,
	CUTOFFS = 24,  // filters for sounds that are played faster than they were recorded, a semitone apart
	LINE = 0x20000,  // a reverb delay line: the longest delay, 0x79D frames at 48 kHz, times 16, times 4
	REVERB_LINES = 4,
	REVERB_TAPS = 16,
};
const float EPSILON = 1.52879e-05f;
const float TINY = 2.3283064e-10f;
const double PI = 3.14159265358979323846;

SoundMixSetup s_setup = {SOUND_RATE, MIX_ORIGINAL_BLOCK, true};
float s_blocks;  // one of ours in the original's blocks: 1 at 48 kHz and 256 frames
alignas(32) float s_mix[MIX_GROUPS][SOUND_CHANNELS][MIX_BLOCK_MOST];

// how far a step of the original's, which it took once a block, goes in one of ours
float Step(float step)
{
	return s_blocks == 1.0f ? step : static_cast<float>(1.0 - pow(1.0 - step, s_blocks));
}

float Clamp(float value, float low, float high)
{
	return value < low ? low : value > high ? high : value;
}

float FromDecibel(float value)
{
	return powf(10.0f, value * 0.05f);
}

void AddTo(float *__restrict to, const float *__restrict from, float gain, int frames)
{
	for (int i = 0; i < frames; ++i)
		to[i] += from[i] * gain;
}

void AddGroup(int to, int from)
{
	for (int channel = 0; channel < SOUND_CHANNELS; ++channel)
		for (int i = 0; i < s_setup.frames; ++i)
			s_mix[to][channel][i] += s_mix[from][channel][i];
}

void Scale(float *samples, float gain, int frames)
{
	for (int i = 0; i < frames; ++i)
		samples[i] *= gain;
}

// ------------------------------------------------------------------------------------------------ filters

struct Biquad
{
	float b0, b1, b2, a1, a2;
};

struct BiquadPast
{
	float x1, x2, y1, y2;
};

void Filter(const Biquad &f, BiquadPast &past, float *samples, int frames)
{
	float x1 = past.x1, x2 = past.x2, y1 = past.y1, y2 = past.y2;
	for (int i = 0; i < frames; ++i)
	{
		const float x = samples[i];
		const float y = f.b0 * x + f.b1 * x1 + f.b2 * x2 - f.a1 * y1 - f.a2 * y2;
		x2 = x1;
		x1 = x;
		y2 = y1;
		y1 = y;
		samples[i] = y;
	}
	past = {x1, x2, y1, y2};
}

struct Angle
{
	float sin, cos;
};

Angle AngleOf(float frequency)
{
	float turn = frequency / s_setup.rate * 2.0f;
	if (turn < 1e-06f)
		turn = 1e-06f;
	return {sinf(turn * 3.1415927f), cosf(turn * 3.1415927f)};
}

Biquad Peak(float gain, float frequency, float q)
{
	const Angle w = AngleOf(frequency);
	const float a = powf(10.0f, gain * 0.025f), alpha = w.sin * (0.5f / q);
	const float a0 = 1.0f + alpha / a, middle = -2.0f * w.cos / a0;
	return {(1.0f + alpha * a) / a0, middle, (1.0f - alpha * a) / a0, middle, (1.0f - alpha / a) / a0};
}

Biquad LowShelf(float gain, float frequency, float q)
{
	const Angle w = AngleOf(frequency);
	const float a = powf(10.0f, gain * 0.025f), beta = w.sin / q * sqrtf(a), more = a + 1.0f, less = a - 1.0f;
	const float a0 = more + less * w.cos + beta;
	return {(more - less * w.cos + beta) * a / a0, 2.0f * a * (less - more * w.cos) / a0,
	        (more - less * w.cos - beta) * a / a0, (-2.0f * less - 2.0f * more * w.cos) / a0,
	        (more + less * w.cos - beta) / a0};
}

Biquad HighShelf(float gain, float frequency, float q)
{
	const Angle w = AngleOf(frequency);
	const float a = powf(10.0f, gain * 0.025f), beta = w.sin / q * sqrtf(a), more = a + 1.0f, less = a - 1.0f;
	const float a0 = more - less * w.cos + beta;
	return {(more + less * w.cos + beta) * a / a0, -2.0f * a * (less + more * w.cos) / a0,
	        (more + less * w.cos - beta) * a / a0, 2.0f * (less - more * w.cos) / a0,
	        (more - less * w.cos - beta) / a0};
}

Biquad Band(float frequency, float q)
{
	const Angle w = AngleOf(frequency);
	const float alpha = w.sin * (0.5f / q), a0 = 1.0f + alpha;
	return {alpha / a0, 0.0f, -alpha / a0, -2.0f * w.cos / a0, (1.0f - alpha) / a0};
}

// ------------------------------------------------------------------------------------------------ voices

struct Kernel
{
	float taps[PHASES + 1][TAPS];
};
alignas(32) Kernel s_kernels[CUTOFFS];
float s_pastSamples[MIX_VOICES][2][TAPS];  // a sound's own buffer is overwritten behind what was played

void MakeKernels()
{
	static double windows[PHASES + 1][TAPS];
	for (int phase = 0; phase <= PHASES; ++phase)
		for (int tap = 0; tap < TAPS; ++tap)
		{
			const double at = (tap - (TAPS / 2 - 1) - static_cast<double>(phase) / PHASES) / (TAPS / 2);
			const double c = cos(PI * at);  // Blackman's: 0.42 + 0.5 cos(x) + 0.08 cos(2x)
			windows[phase][tap] = at <= -1.0 || at >= 1.0 ? 0.0 : 0.34 + 0.5 * c + 0.16 * c * c;
		}
	for (int which = 0; which < CUTOFFS; ++which)
	{
		const double cutoff = 0.90 * pow(2.0, -which / 12.0), turnSin = sin(PI * cutoff), turnCos = cos(PI * cutoff);
		for (int phase = 0; phase <= PHASES; ++phase)
		{
			double x = -(TAPS / 2 - 1) - static_cast<double>(phase) / PHASES;
			double s = sin(PI * cutoff * x), c = cos(PI * cutoff * x), sum = 0.0, made[TAPS];
			for (int tap = 0; tap < TAPS; ++tap, x += 1.0)
			{
				made[tap] = (x == 0.0 ? cutoff : s / (PI * x)) * windows[phase][tap];
				sum += made[tap];
				const double next = s * turnCos + c * turnSin;  // the sine of x + 1
				c = c * turnCos - s * turnSin;
				s = next;
			}
			for (int tap = 0; tap < TAPS; ++tap)
				s_kernels[which].taps[phase][tap] = static_cast<float>(made[tap] / sum);
		}
	}
}

inline float Apply(const Kernel &kernel, const float *samples, float fraction)
{
	const float place = fraction * PHASES;
	const int phase = static_cast<int>(place);
	const float between = place - phase;
	const float *const a = kernel.taps[phase], *const b = kernel.taps[phase + 1];
#ifdef __AVX2__
	const __m256 blend = _mm256_set1_ps(between);
	__m256 sums[4];
	for (int i = 0; i < 4; ++i)
	{
		const __m256 low = _mm256_loadu_ps(a + 8 * i);
		const __m256 gain = _mm256_add_ps(low, _mm256_mul_ps(blend, _mm256_sub_ps(_mm256_loadu_ps(b + 8 * i), low)));
		sums[i] = _mm256_mul_ps(_mm256_loadu_ps(samples + 8 * i), gain);
	}
	const __m256 all = _mm256_add_ps(_mm256_add_ps(sums[0], sums[1]), _mm256_add_ps(sums[2], sums[3]));
	const __m128 four = _mm_add_ps(_mm256_castps256_ps128(all), _mm256_extractf128_ps(all, 1));
	const __m128 two = _mm_add_ps(four, _mm_movehl_ps(four, four));
	return _mm_cvtss_f32(_mm_add_ss(two, _mm_shuffle_ps(two, two, 1)));
#else
	float sum = 0.0f;
	for (int tap = 0; tap < TAPS; ++tap)
		sum += samples[tap] * (a[tap] + between * (b[tap] - a[tap]));
	return sum;
#endif
}

// `count` frames of a voice at its pitch; what it can't fill stays silent
void Resample(int index, SoundMixVoice &voice, const short *ring, unsigned int step, int count,
              float (*out)[MIX_BLOCK_MOST])
{
	const int channels = voice.channels;
	const unsigned int frames = MIX_RING / channels, first = (voice.written - voice.waiting) & (frames - 1);
	unsigned int at = static_cast<unsigned int>(voice.phase * 32768.0f);
	const unsigned int whole = (at + step * count) >> 15;  // samples used up
	if (!s_setup.original)
	{
		alignas(32) static float sound[MIX_RING + TAPS];
		int which = 0;  // no more of the high notes than there is room for
		for (double pitch = step / 32768.0 * (s_setup.rate / SOUND_RATE); which < CUTOFFS - 1 && pitch > 1.03; pitch /= 1.0594631)
			++which;
		const int used = static_cast<int>(whole) + TAPS;
		for (int channel = 0; channel < channels; ++channel)
		{
			float *const past = s_pastSamples[index][channel];
			for (int i = 0; i < TAPS / 2 - 1; ++i)
				sound[i] = past[i];
			for (int i = TAPS / 2 - 1; i < used; ++i)
			{
				const unsigned int ahead = i - (TAPS / 2 - 1);
				sound[i] = ahead < voice.waiting ? ring[((first + ahead) & (frames - 1)) * channels + channel] * (1.0f / 32767.0f) : 0.0f;
			}
			unsigned int place = at;
			for (int i = 0; i < count; ++i, place += step)
				out[channel][i] = Apply(s_kernels[which], sound + (place >> 15), (place & 0x7FFF) * (1.0f / 32768.0f));
			for (int i = 0; i < TAPS / 2 - 1; ++i)
				past[i] = sound[whole + i];
		}
	}
	else
		for (int channel = 0; channel < channels; ++channel)
		{
			unsigned int place = at;
			for (int i = 0; i < count; ++i, place += step)
			{
				const unsigned int from = first + (place >> 15);
				const float a = ring[(from & (frames - 1)) * channels + channel] * (1.0f / 32767.0f);
				const float b = ring[((from + 1) & (frames - 1)) * channels + channel] * (1.0f / 32767.0f);
				const float between = (place & 0x7FFF) * (1.0f / 32767.0f);
				out[channel][i] = a * (1.0f - between) + b * between;
			}
		}
	voice.phase = ((at + step * count) & 0x7FFF) * (1.0f / 32768.0f);
	voice.waiting -= whole;
	if (voice.waiting - 3 > frames - 3)
		voice.waiting = 0;
}

// 1403E7590. False: nothing to play yet
bool ReadVoice(int index, SoundMixVoice &voice, const SoundMixParams &params, const short *ring,
               float (*out)[MIX_BLOCK_MOST])
{
	const int ratio = s_setup.rate / SOUND_RATE;
	unsigned int step = static_cast<unsigned int>(params.pitch * 32768.0f) / ratio;
	if (step == 0)
		step = 1;
	unsigned int count = s_setup.frames;
	const unsigned int ready = (voice.waiting << 15) / step;
	if (ready < count)
	{
		if (voice.position == 0 && ready < MIX_ORIGINAL_BLOCK)
			return false;
		if (voice.stream)
		{
			voice.late = 1;
			++voice.starved;
		}
		count = ready;
	}
	else
		voice.starved = 0;
	voice.unknown_7C = 0;
	if (params.pitched || ratio != 1)
	{
		if (ready <= 4)
			voice.waiting = 0;
		else
			Resample(index, voice, ring, step, count, out);
		return true;
	}
	voice.starved = 0;
	const int channels = voice.channels;
	const unsigned int frames = MIX_RING / channels, first = voice.written - voice.waiting;
	for (int channel = 0; channel < channels; ++channel)
		for (unsigned int i = 0; i < count; ++i)
			out[channel][i] = ring[((first + i) & (frames - 1)) * channels + channel] * (1.0f / 32767.0f);
	if (!s_setup.original)  // it may change its pitch later
		for (int channel = 0; channel < channels; ++channel)
			for (int i = 0; i < TAPS / 2 - 1; ++i)
			{
				const int from = static_cast<int>(count) - (TAPS / 2 - 1) + i;
				float *const past = s_pastSamples[index][channel];
				past[i] = from >= 0 ? out[channel][from] : past[i + count];
			}
	voice.waiting -= count;
	return true;
}

// 14056901C: `past` samples that `gain` dB and what is over 5 kHz cost
void LowPassFor(float gain, float high, float rate, float *now, float *past)
{
	*now = 1.0f;
	*past = 0.0f;
	if (gain > -80.0f)
	{
		gain = gain < 0.0f ? gain : 0.0f;
		if (gain >= -1.5e-05f)
			return;
	}
	else
		gain = -80.0f;
	high = high > 0.0f ? (high < 0.99f ? high : 0.99f) : 0.0f;
	const float g = powf(10.0f, (1.0f - high) * gain * 0.1f), c = cosf(31415.928f / rate);
	const float pole = (1.0f - c * g - sqrtf((g + g) * (1.0f - c) - g * g * (1.0f - c * c))) / (1.0f - g);
	*past = -pole;
	*now = powf(10.0f, high * gain * 0.05f) * (1.0f - pole);
}

// 1403E77F0
void MixVoice(int index, SoundMixVoice &voice, const SoundMixParams &params, const short *ring)
{
	if (voice.state != 2 || voice.done || params.paused || params.held)
		return;
	if (voice.position == 0)
	{
		if (voice.waiting < 0x200 && !voice.ended)
			return;
		memset(s_pastSamples[index], 0, sizeof(s_pastSamples[index]));
	}
	const int frames = s_setup.frames, ratio = s_setup.rate / SOUND_RATE;
	alignas(32) float sound[2][MIX_BLOCK_MOST] = {};
	if (!ReadVoice(index, voice, params, ring, sound))
	{
		if (voice.starved > 5)
			voice.gone = 1;
		return;
	}
	voice.position += frames / ratio;
	const int channels = voice.channels == 1 ? 1 : 2;
	if (params.lowPass < -1.52879e-05f)
	{
		float now, last;
		LowPassFor(params.lowPass, params.lowPassHigh, params.rate * ratio, &now, &last);
		for (int channel = 0; channel < channels; ++channel)
		{
			float y = voice.past[channel][0];
			for (int i = 0; i < frames; ++i)
				sound[channel][i] = y = now * sound[channel][i] - last * y;
			voice.past[channel][0] = y;
		}
	}
	if (params.reverbShare > EPSILON)
	{
		for (int from = 0; from < channels; ++from)
			for (int to = 0; to < SOUND_CHANNELS; ++to)
				if (params.gains[from][to] > EPSILON)
					AddTo(s_mix[3][to], sound[from], params.gains[from][to], frames);
		// the original turned down only the left of a stereo sound
		for (int from = 0; from < (s_setup.original ? 1 : channels); ++from)
			Scale(sound[from], 1.0f - params.reverbShare, frames);
	}
	for (int from = 0; from < channels; ++from)
		for (int to = 0; to < SOUND_CHANNELS; ++to)
		{
			if (params.gains[from][to] > EPSILON)
				AddTo(s_mix[params.group][to], sound[from], params.gains[from][to], frames);
			if (params.effects[from][to] > EPSILON)
				AddTo(s_mix[0][to], sound[from], params.effects[from][to], frames);
		}
}

// ------------------------------------------------------------------------------------------------ reverb

struct Reverb
{
	float early, late, earlyOut, dark, gain, earlyFeedback, bassFeedback, highFeedback, lateFeedback, highOut, mix[3], turn,
	    earlySize, lateSize;
	float lateLow[4], earlyLow[4], high[4], bass[4], dark1[4], dark2[4], darkIn1[4], darkIn2[4];
	unsigned int at;
	alignas(32) float line[REVERB_LINES][LINE];
};
Reverb s_reverb;

// In frames at 48 kHz: the early echoes, then the late ones, a row for each output. By the reverb's kind.
#include "sound_reverb_taps.inl"

// 1405705F0 and 140570070
void MixReverb(const SoundMixReverb &p)
{
	Reverb &r = s_reverb;
	const int ratio = s_setup.rate / SOUND_RATE;
	const float toward = Step((1.0f - Clamp(p.smooth, 0.0f, 1.0f)) * (2560.0f / p.rate)), stay = 1.0f - toward;
	const auto follow = [&](float &value, float to, float low, float high) {
		value = toward * Clamp(to, low, high) + stay * value;
	};
	follow(r.early, p.early, 0.0f, 1.0f);
	follow(r.late, p.late, 0.0f, 1.0f);
	follow(r.earlyOut, p.earlyOut, 0.0f, 4.0f);
	follow(r.dark, p.dark, 0.0099999998f, 1.0f);
	follow(r.gain, p.gain, 0.0f, 4.0f);
	follow(r.earlyFeedback, p.earlyFeedback, 0.0f, 1.0f);
	follow(r.bassFeedback, p.bassFeedback, 0.0f, 1.0f);
	follow(r.highFeedback, p.highFeedback, 0.0f, 1.0f);
	follow(r.lateFeedback, p.lateFeedback, 0.0f, 1.0f);
	for (int i = 0; i < 3; ++i)
		follow(r.mix[i], p.mix[i], 0.0f, 1.0f);
	follow(r.highOut, p.highOut, 0.0f, 1.0f);
	follow(r.turn, p.turn, 0.0f, 1.0f);
	const float s = sinf(r.turn * 1.5707964f), c = cosf(r.turn * 1.5707964f), k = 0.70710677f;
	const auto positive = [](float value) { return value > 0.0f ? value : 0.0f; };
	const float x = positive((r.mix[0] - 1.0f) * 0.35355338f + k), y = positive(r.mix[1] * k),
	            z = positive((r.mix[2] - 1.0f) * 1.0606601f + k);
	const float early[4][4] = REVERB_EARLY(k, x, y, z), late[4][4] = {{c, s, 0, 0}, {s, -c, 0, 0}, {0, 0, -c, s}, {0, 0, s, c}};
	const float *lines[2][4][4];
	unsigned int back[2][4][4];
	const float sizes[2] = {Clamp(p.earlySize, 0.1f, 16.0f), Clamp(p.lateSize, 0.1f, 16.0f)};
	for (int part = 0; part < 2; ++part)
		for (int i = 0; i < 4; ++i)
			for (int j = 0; j < 4; ++j)
			{
				const int taps = static_cast<int>(s_reverbTaps[p.kind != 0][part][4 * i + j] * sizes[part]) * ratio;
				back[part][i][j] = taps;
				lines[part][i][j] = r.line[j];
			}
	// what a filter keeps from one sample to the next, for the time a sample takes
	const auto keep = [&](float value) { return ratio == 1 ? value : static_cast<float>(pow(value, 1.0 / ratio)); };
	const float lateKeep = keep(r.lateFeedback), earlyKeep = keep(r.earlyFeedback), highKeep = keep(r.highFeedback),
	            bassKeep = keep(r.bassFeedback);
	const float lateIn = (1.0f - lateKeep) * r.late, earlyIn = (1.0f - earlyKeep) * r.early;
	// the last two filters, which take the low notes away: at another rate, by the bilinear transform
	const float q = r.dark * r.dark, whole = (1.0f + q) + (1.0f - q) * ratio;
	const float d0 = ratio == 1 ? q - 1.0f : -(1.0f - q) * (1.0f + ratio) / whole;
	const float d1 = ratio == 1 ? 0.0f : -(1.0f - q) * (1.0f - ratio) / whole;
	const float dp = ratio == 1 ? q : ((1.0f + q) - (1.0f - q) * ratio) / whole;
	float *const io[4] = {s_mix[0][0], s_mix[0][5], s_mix[0][1], s_mix[0][4]};
	static const int outputs[4] = {4, 1, 5, 0};
	unsigned int at = r.at;
	for (int frame = 0; frame < s_setup.frames; ++frame, at = (at + 1) & (LINE - 1))
	{
		float in[4], m[4];
		for (int i = 0; i < 4; ++i)
		{
			float e = 0.0f, l = 0.0f;
			for (int j = 0; j < 4; ++j)
			{
				e += early[i][j] * lines[0][i][j][(at - back[0][i][j]) & (LINE - 1)];
				l += late[i][j] * lines[1][i][j][(at - back[1][i][j]) & (LINE - 1)];
			}
			r.earlyLow[i] = e * earlyIn + r.earlyLow[i] * earlyKeep;
			r.lateLow[i] = l * lateIn + r.lateLow[i] * lateKeep;
			in[i] = io[i][frame];
		}
		m[0] = (r.lateLow[2] + r.lateLow[3]) * k;
		m[1] = (r.lateLow[3] - r.lateLow[2]) * k;
		m[2] = (r.lateLow[0] - r.lateLow[1]) * k;
		m[3] = (r.lateLow[0] + r.lateLow[1]) * k;
		for (int i = 0; i < 4; ++i)
		{
			r.high[i] = in[i] * (1.0f - highKeep) + r.high[i] * highKeep;
			r.line[i][at] = m[i] + r.high[i];
			r.bass[i] = m[i] * (1.0f - bassKeep) + r.bass[i] * bassKeep;
			const float sum = (r.high[i] * r.highOut + r.bass[i] + r.earlyLow[i] * r.earlyOut) * (r.gain * 3.0f);
			const float once = sum * d0 + r.darkIn1[i] * d1 - r.dark1[i] * dp;
			r.darkIn1[i] = sum;
			const float twice = once * d0 + r.dark1[i] * d1 - r.dark2[i] * dp;
			r.dark1[i] = once;
			r.dark2[i] = twice;
			s_mix[0][outputs[i]][frame] = twice;
		}
	}
	r.at = at;
}

// ------------------------------------------------------------------------------------------------ the master

struct Master
{
	BiquadPast radioBand[2][SOUND_CHANNELS], radioLow[2][SOUND_CHANNELS];
	float radioLevel[2][SOUND_CHANNELS];
	struct Duck
	{
		float q, thresholdDecibel, gain, level, frequency;
		BiquadPast past;
	} duck[2][SOUND_CHANNELS];
	struct Limit
	{
		float level, gain, x1, y1;
	} limit[2][SOUND_CHANNELS];
	BiquadPast bands[4][SOUND_CHANNELS];
	float squares[SOUND_CHANNELS][MIX_ORIGINAL_BLOCK / 16];  // of the last 5.3 ms of speech, a sum for each block
	int square;
};
Master s_master;

// 140569788
void Radio(int which, const SoundMixRadio &p, int group)
{
	if (p.share < EPSILON)
		return;
	const int frames = s_setup.frames;
	const float blend = Clamp(p.square, 0.0f, 1.0f) * 1.5707964f, line = cosf(blend), square = sinf(blend);
	const Biquad band = Band(p.frequency, p.q), low = LowShelf(p.lowGain, p.lowFrequency, p.lowQ);
	const float k = p.release > 2.0833333e-05f ? 5.180817f / s_setup.rate / p.release : 0.0f;
	for (int channel = 0; channel < SOUND_CHANNELS; ++channel)
	{
		if (channel == BASS)
			continue;
		alignas(32) float wet[MIX_BLOCK_MOST];
		float *const dry = s_mix[group][channel];
		for (int i = 0; i < frames; ++i)
		{
			const float x = dry[i] * p.before;
			wet[i] = Clamp(x * line + x * x * square, -p.clip, p.clip);
		}
		Filter(band, s_master.radioBand[which][channel], wet, frames);
		Filter(low, s_master.radioLow[which][channel], wet, frames);
		float level = s_master.radioLevel[which][channel];
		for (int i = 0; i < frames; ++i)
		{
			const float loud = fabsf(wet[i]), d = 1.0f - (loud > p.threshold ? loud : p.threshold);
			level = (d * d * d * d * d * d / p.threshold + 1.0f) * k + level * (1.0f - k);
			wet[i] *= level;
		}
		s_master.radioLevel[which][channel] = level;
		for (int i = 0; i < frames; ++i)
			dry[i] = Clamp(dry[i] * (1.0f - p.share) + wet[i] * (p.share * p.after), -p.clipLast, p.clipLast);
	}
}

// 1403E5390: how loud speech is. Over 5.3 ms, as the original's block
void SpeechLevel(int group, float *levels)
{
	const int frames = s_setup.frames, window = MIX_ORIGINAL_BLOCK * (s_setup.rate / SOUND_RATE), blocks = window / frames;
	for (int channel = 0; channel < SOUND_CHANNELS; ++channel)
	{
		float sum = 0.0f;
		for (int i = 0; i < frames; ++i)
			sum += s_mix[group][channel][i] * s_mix[group][channel][i];
		s_master.squares[channel][s_master.square % blocks] = sum;
		sum = 0.0f;
		for (int i = 0; i < blocks; ++i)
			sum += s_master.squares[channel][i];
		levels[channel] = sum / window;
	}
	++s_master.square;
}

// 1403E5540: a dip in what would drown the speech
void Duck(int which, const SoundMixSnapshot &p, const float *levels, int group)
{
	const float follow = Step(0.27631021f), stay = 1.0f - follow;
	const auto speed = [](float seconds) { return seconds > 0.0053333333f ? Step(0.027631022f / seconds) : 0.0f; };
	const float attack = speed(p.duckAttack), release = speed(p.duckRelease);
	for (int channel = 0; channel < SOUND_CHANNELS; ++channel)
	{
		if (channel == BASS)
			continue;
		Master::Duck &duck = s_master.duck[which][channel];
		const float level = levels[channel] + TINY;
		float gain = FromDecibel(duck.thresholdDecibel);
		gain = (gain >= EPSILON ? gain : 0.0f) * stay + p.duckGain * follow;
		duck.thresholdDecibel = 20.0f * log10f(gain > EPSILON ? gain : EPSILON);
		duck.frequency = p.duckFrequency * follow + duck.frequency * stay;
		duck.q = p.duckQ * follow + duck.q * stay;
		const float k = duck.level > level ? release : attack;
		duck.level = level * k + duck.level * (1.0f - k);
		duck.gain = duck.level > p.duckLevel ? duck.thresholdDecibel : 0.0f;
		if (fabsf(duck.gain) >= EPSILON)
			Filter(Peak(duck.gain, duck.frequency, duck.q), duck.past, s_mix[group][channel], s_setup.frames);
	}
}

// 140569B60
float LimiterSpeed(float seconds)
{
	const float samples = (seconds >= 1e-06f ? seconds : 1e-06f) * s_setup.rate, u = samples * samples;
	return (sqrtf(u * 4.0f + 1.0f) - 1.0f) / (u + u);
}

// 140569BB0
void Limit(int which, const SoundMixLimiter &p, int group)
{
	if (!p.on)
		return;
	const int frames = s_setup.frames, ratio = s_setup.rate / SOUND_RATE;
	const float attack = LimiterSpeed(p.attack), release = LimiterSpeed(p.release), slope = 1.0f / p.ratio;
	const float threshold = 20.0f * log10f(p.threshold > EPSILON ? p.threshold : EPSILON);
	float rest = FromDecibel(slope * threshold - threshold);
	if (rest < EPSILON)
		rest = 0.0f;
	const float whole = 1.0f / rest, keep = ratio == 1 ? 0.995f : static_cast<float>(pow(0.995, 1.0 / ratio));
	const int often = 32 * ratio;
	for (int channel = 0; channel < SOUND_CHANNELS; ++channel)
	{
		if (channel == BASS)
			continue;
		Master::Limit &limit = s_master.limit[which][channel];
		float *const samples = s_mix[group][channel];
		float level = limit.level, gain = limit.gain, x1 = limit.x1, y1 = limit.y1;
		for (int i = 0; i < frames; ++i)
		{
			const float x = samples[i] * p.before;
			y1 = x - x1 + y1 * keep;
			x1 = x;
			const float loud = s_setup.original && i < 4 ? y1 : fabsf(y1);  // it missed the first four
			const float over = loud - level, was = level;
			level = (over > 0.0f ? over : 0.0f) * attack + level - level * release + TINY;
			if (i % often == 0 || level > was + EPSILON)
				gain = level >= p.threshold ? powf(level * p.threshold, slope - 1.0f) * whole : rest;
			samples[i] = gain * y1 * (p.after * 0.5f);
		}
		limit = {level, gain, x1, y1};
	}
}

// 1403E5890
void Equalize(const SoundMixSnapshot &p, int group)
{
	for (int channel = 0; channel < SOUND_CHANNELS; ++channel)
		Scale(s_mix[group][channel], p.gain, s_setup.frames);
	for (int band = 0; band < 4; ++band)
	{
		const SoundMixBand &b = p.bands[band];
		if (!b.on)
		{
			memset(s_master.bands[band], 0, sizeof(s_master.bands[band]));
			continue;
		}
		const Biquad filter = band == 0   ? LowShelf(b.gain, b.frequency, b.q)
		                      : band == 3 ? HighShelf(b.gain, b.frequency, b.q)
		                                  : Peak(b.gain, b.frequency, b.q);
		for (int channel = 0; channel < SOUND_CHANNELS; ++channel)
			if (channel != BASS)
				Filter(filter, s_master.bands[band][channel], s_mix[group][channel], s_setup.frames);
	}
}

}  // namespace

void SoundMixer_Init(const SoundMixSetup *setup)
{
	s_setup = *setup;
	s_blocks = static_cast<float>(setup->frames) / MIX_ORIGINAL_BLOCK * SOUND_RATE / setup->rate;
	memset(s_pastSamples, 0, sizeof(s_pastSamples));
	memset(&s_reverb, 0, sizeof(s_reverb));
	memset(&s_master, 0, sizeof(s_master));
	memset(s_mix, 0, sizeof(s_mix));
	MakeKernels();
}

void SoundMixer_Voices(SoundMixVoice *voices, const SoundMixParams *const *params, const short *const *rings)
{
	memset(s_mix, 0, sizeof(s_mix));
	for (int i = 0; i < MIX_VOICES; ++i)
		if (params[i])
			MixVoice(i, voices[i], *params[i], rings[i]);
}

void SoundMixer_Add(int group, int channel, const float *samples, float gain)
{
	AddTo(s_mix[group][channel], samples, gain, s_setup.frames);
}

// 1405705F0, then 1403E5BD0
void SoundMixer_Finish(const SoundMixSnapshot *snapshot, float *out)
{
	const SoundMixSnapshot &p = *snapshot;
	MixReverb(p.reverb);
	AddGroup(1, 0);
	Radio(1, p.radio[1], 3);
	AddGroup(2, 3);
	if (fabsf(p.duckGain) >= EPSILON)
	{
		float levels[SOUND_CHANNELS];
		SpeechLevel(2, levels);
		Duck(0, p, levels, 1);
		Duck(1, p, levels, 4);
	}
	if (p.speechLimited)
		AddGroup(1, 2);
	if (p.uiLimited)
		AddGroup(1, 4);
	Limit(0, p.limiters[0], 1);
	if (!p.speechLimited && p.speechLate)
		AddGroup(1, 2);
	if (!p.uiLimited)
		AddGroup(1, 4);
	Equalize(p, 1);
	if (!p.speechLimited && !p.speechLate)
		AddGroup(1, 2);
	Radio(0, p.radio[0], 1);
	AddGroup(1, 5);
	Limit(1, p.limiters[1], 1);
	AddGroup(1, 6);
	AddGroup(1, 7);
	AddGroup(1, 8);
	for (int i = 0; i < s_setup.frames; ++i)
		for (int channel = 0; channel < SOUND_CHANNELS; ++channel)
			out[i * SOUND_CHANNELS + channel] = s_mix[1][channel][i];
}
#endif
