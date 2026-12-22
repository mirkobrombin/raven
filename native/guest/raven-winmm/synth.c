/* SPDX-License-Identifier: MIT */
#include "synth.h"

#include <string.h>

#define SINES 1024
#define VOICES 64

/* How an instrument sounds: how much faster the sine that bends runs, how far it bends and how long it goes on doing so (0 for as long
 * as the note), then the loudness over time in seconds, with the level a held note stays at. */
typedef struct patch {
	float ratio, depth, depth_time, attack, decay, sustain, release;
} patch;

/* One for each of General MIDI's families of eight. */
static const patch families[16] = {
	{1.0f, 1.8f, 0.4f, 0.002f, 1.5f, 0.0f, 0.15f}, /* piano */
	{3.5f, 1.2f, 0.5f, 0.001f, 1.2f, 0.0f, 0.4f}, /* chromatic percussion */
	{2.0f, 0.9f, 0.0f, 0.008f, 1.0f, 1.0f, 0.05f}, /* organ */
	{1.0f, 2.2f, 0.15f, 0.002f, 1.0f, 0.0f, 0.1f}, /* guitar */
	{1.0f, 2.0f, 0.2f, 0.003f, 1.2f, 0.2f, 0.08f}, /* bass */
	{1.0f, 1.2f, 0.0f, 0.08f, 0.5f, 0.8f, 0.2f}, /* strings */
	{1.0f, 1.0f, 0.0f, 0.1f, 0.5f, 0.85f, 0.3f}, /* ensemble */
	{1.0f, 2.2f, 0.0f, 0.03f, 0.3f, 0.8f, 0.1f}, /* brass */
	{2.0f, 1.5f, 0.0f, 0.02f, 0.2f, 0.85f, 0.08f}, /* reed */
	{2.0f, 0.3f, 0.0f, 0.04f, 0.2f, 0.9f, 0.1f}, /* pipe */
	{1.0f, 2.5f, 0.0f, 0.005f, 0.2f, 0.9f, 0.08f}, /* lead */
	{1.0f, 1.0f, 0.0f, 0.25f, 1.0f, 0.8f, 0.6f}, /* pad */
	{1.41f, 1.5f, 1.0f, 0.05f, 2.0f, 0.4f, 0.6f}, /* effects */
	{1.0f, 1.8f, 0.2f, 0.002f, 0.7f, 0.0f, 0.15f}, /* ethnic */
	{1.4f, 1.5f, 0.1f, 0.001f, 0.3f, 0.0f, 0.2f}, /* percussive */
	{7.3f, 3.0f, 0.0f, 0.05f, 1.0f, 0.3f, 0.3f}, /* sound effects */
};

/* A drum: its pitch in hertz and the pitch it starts from, how much of it is noise, and how long it rings. */
typedef struct drum {
	float pitch, from, noise, decay;
} drum;

typedef struct channel {
	BYTE program, volume, expression, pan, modulation;
	BOOL sustained;
	/* The pitch wheel in cents, and the semitones and cents it reaches. */
	int bend, range, tuning;
	BYTE parameter_high, parameter_low;
} channel;

typedef struct voice {
	BOOL active, released, held;
	BYTE channel, note;
	const patch *patch;
	float level, gain, depth, depth_fall, rise, fall, let_go;
	BOOL rising;
	DWORD carrier, modulator;
	float noise, slide;
	UINT age;
} voice;

struct synth {
	float rate;
	UINT age;
	DWORD random;
	float master;
	channel channels[16];
	voice voices[VOICES];
	/* What each drum note that is sounding needs beyond a patch. */
	patch drums[VOICES];
};

static float sines[SINES + 1];
/* 2 to the power of each cent of an octave. */
static float cents[1200];

void synth_init(void)
{
	/* Both are built by multiplying step by step: the turn by one entry, and one cent. */
	const double turn_cos = 0.99998117528260111, turn_sin = 0.0061358846491544753;
	double x = 1.0, y = 0.0, ratio = 1.0;
	for (int index = 0; index <= SINES; ++index) {
		sines[index] = (float)y;
		const double next = x * turn_cos - y * turn_sin;
		y = y * turn_cos + x * turn_sin;
		x = next;
	}
	for (int index = 0; index < 1200; ++index) {
		cents[index] = (float)ratio;
		ratio *= 1.0005777895065548;
	}
}

SIZE_T synth_size(void) { return sizeof(synth); }

static void reset_channels(synth *synth)
{
	for (int index = 0; index < 16; ++index) {
		channel *channel = &synth->channels[index];
		memset(channel, 0, sizeof *channel);
		channel->volume = 100;
		channel->expression = 127;
		channel->pan = 64;
		channel->range = 200;
		channel->parameter_high = channel->parameter_low = 127;
	}
}

void synth_start(synth *synth, UINT rate)
{
	synth->rate = (float)rate;
	synth->random = 0x12345678;
	synth->master = 1.0f;
	reset_channels(synth);
}

/* The hertz of a pitch in cents above the lowest note. */
static float hertz(int pitch)
{
	pitch = pitch < 0 ? 0 : pitch > 14399 ? 14399 : pitch;
	return 8.1757989f * (float)(1 << (pitch / 1200)) * cents[pitch % 1200];
}

/* What a level is multiplied by at each frame to fall to about a third in the time given. */
static float fall_over(const synth *synth, float seconds)
{
	const float frames = seconds * synth->rate;
	return frames > 1.0f ? 1.0f - 1.0f / frames : 0.0f;
}

static drum drum_of(BYTE note)
{
	switch (note) {
	case 35: case 36:
		return (drum){48.0f, 150.0f, 0.05f, 0.14f};
	case 37: case 39: case 38: case 40:
		return (drum){185.0f, 240.0f, 0.75f, 0.09f};
	case 42: case 44: case 54: case 69: case 70: case 82:
		return (drum){7000.0f, 7000.0f, 0.95f, 0.025f};
	case 46: case 73:
		return (drum){7000.0f, 7000.0f, 0.95f, 0.16f};
	case 49: case 51: case 52: case 53: case 55: case 57: case 59:
		return (drum){5200.0f, 5200.0f, 0.9f, 0.5f};
	case 41: case 43: case 45: case 47: case 48: case 50: {
		const float pitch = 75.0f + 13.0f * (float)(note - 41);
		return (drum){pitch, pitch * 1.6f, 0.1f, 0.2f};
	}
	default: {
		const float pitch = hertz(note * 100 + 1200);
		return (drum){pitch, pitch, 0.1f, 0.08f};
	}
	}
}

/* A voice that is free, or the one least heard: a released note first, then the oldest. */
static voice *take_voice(synth *synth)
{
	voice *chosen = &synth->voices[0];
	for (int index = 0; index < VOICES; ++index) {
		voice *each = &synth->voices[index];
		if (!each->active)
			return each;
		if (each->released != chosen->released ? each->released : each->age - synth->age < chosen->age - synth->age)
			chosen = each;
	}
	return chosen;
}

static void let_go(voice *voice)
{
	voice->held = FALSE;
	voice->released = TRUE;
	voice->rising = FALSE;
}

static void note_on(synth *synth, BYTE number, BYTE note, BYTE velocity)
{
	const BOOL drums = number == 9;
	/* The same note struck again takes the place of the one that sounds, and a closed hi-hat silences the open one. */
	for (int index = 0; index < VOICES; ++index) {
		voice *each = &synth->voices[index];
		if (each->active && each->channel == number && (each->note == note || (drums && (note == 42 || note == 44) && each->note == 46)))
			let_go(each);
	}
	voice *voice = take_voice(synth);
	memset(voice, 0, sizeof *voice);
	voice->active = voice->rising = TRUE;
	voice->channel = number;
	voice->note = note;
	voice->age = ++synth->age;
	voice->patch = &families[synth->channels[number].program >> 3];
	voice->gain = (float)velocity * (float)velocity / 16129.0f;
	if (drums) {
		const drum drum = drum_of(note);
		patch *own = &synth->drums[voice - synth->voices];
		*own = (patch){1.0f, 0.0f, 0.0f, 0.001f, drum.decay, 0.0f, drum.decay};
		voice->patch = own;
		voice->noise = drum.noise;
		voice->slide = drum.from / drum.pitch - 1.0f;
	}
	voice->depth = voice->patch->depth;
	voice->depth_fall = voice->patch->depth_time > 0.0f ? fall_over(synth, voice->patch->depth_time) : 1.0f;
	voice->rise = 1.0f / (voice->patch->attack * synth->rate);
	voice->fall = fall_over(synth, voice->patch->decay);
	voice->let_go = fall_over(synth, voice->patch->release);
}

static void note_off(synth *synth, BYTE number, BYTE note)
{
	for (int index = 0; index < VOICES; ++index) {
		voice *voice = &synth->voices[index];
		if (!voice->active || voice->released || voice->channel != number || voice->note != note)
			continue;
		/* A drum rings out by itself. */
		if (number == 9)
			continue;
		if (synth->channels[number].sustained)
			voice->held = TRUE;
		else
			let_go(voice);
	}
}

void synth_silence(synth *synth, BOOL at_once)
{
	for (int index = 0; index < VOICES; ++index) {
		if (at_once)
			synth->voices[index].active = FALSE;
		else if (synth->voices[index].active)
			let_go(&synth->voices[index]);
	}
}

BOOL synth_sounding(const synth *synth)
{
	for (int index = 0; index < VOICES; ++index)
		if (synth->voices[index].active)
			return TRUE;
	return FALSE;
}

static void end_channel(synth *synth, BYTE number, BOOL at_once)
{
	for (int index = 0; index < VOICES; ++index) {
		voice *voice = &synth->voices[index];
		if (!voice->active || voice->channel != number)
			continue;
		if (at_once)
			voice->active = FALSE;
		else
			let_go(voice);
	}
}

static void control(synth *synth, BYTE number, BYTE controller, BYTE value)
{
	channel *channel = &synth->channels[number];
	switch (controller) {
	case 1:
		channel->modulation = value;
		break;
	case 6:
	case 38:
		/* Data entry, for the registered parameters: the reach of the pitch wheel (0), the fine tuning (1) and the coarse one (2). */
		if (channel->parameter_high)
			break;
		if (channel->parameter_low == 0)
			channel->range = controller == 6 ? value * 100 + channel->range % 100 : channel->range / 100 * 100 + value;
		else if (controller == 6 && channel->parameter_low == 1)
			channel->tuning = (value - 64) * 100 / 64;
		else if (controller == 6 && channel->parameter_low == 2)
			channel->tuning = (value - 64) * 100;
		break;
	case 7:
		channel->volume = value;
		break;
	case 10:
		channel->pan = value;
		break;
	case 11:
		channel->expression = value;
		break;
	case 64:
		channel->sustained = value >= 64;
		if (!channel->sustained)
			for (int index = 0; index < VOICES; ++index)
				if (synth->voices[index].active && synth->voices[index].held && synth->voices[index].channel == number)
					let_go(&synth->voices[index]);
		break;
	case 98:
	case 99:
		channel->parameter_high = channel->parameter_low = 127;
		break;
	case 100:
		channel->parameter_low = value;
		break;
	case 101:
		channel->parameter_high = value;
		break;
	case 120:
		end_channel(synth, number, TRUE);
		break;
	case 121:
		channel->expression = 127;
		channel->modulation = 0;
		channel->sustained = FALSE;
		channel->bend = 0;
		break;
	case 123: case 124: case 125: case 126: case 127:
		end_channel(synth, number, FALSE);
		break;
	}
}

void synth_message(synth *synth, DWORD message)
{
	const BYTE number = message & 0x0f, first = message >> 8 & 0x7f, second = message >> 16 & 0x7f;
	switch (message & 0xf0) {
	case 0x80:
		note_off(synth, number, first);
		break;
	case 0x90:
		if (second)
			note_on(synth, number, first, second);
		else
			note_off(synth, number, first);
		break;
	case 0xb0:
		control(synth, number, first, second);
		break;
	case 0xc0:
		synth->channels[number].program = first;
		break;
	case 0xe0:
		synth->channels[number].bend = ((second << 7 | first) - 8192) * synth->channels[number].range / 8192;
		break;
	case 0xf0:
		if ((message & 0xff) == 0xff) {
			synth_silence(synth, TRUE);
			reset_channels(synth);
		}
		break;
	}
}

void synth_exclusive(synth *synth, const BYTE *data, DWORD size)
{
	static const BYTE general[] = {0xf0, 0x7e}, gs[] = {0xf0, 0x41}, xg[] = {0xf0, 0x43}, volume[] = {0xf0, 0x7f};
	const BOOL reset = (size >= 6 && !memcmp(data, general, 2) && data[3] == 0x09 && (data[4] == 1 || data[4] == 3)) ||
		(size >= 11 && !memcmp(data, gs, 2) && data[3] == 0x42 && data[4] == 0x12 && data[5] == 0x40 && !data[6] && data[7] == 0x7f) ||
		(size >= 9 && !memcmp(data, xg, 2) && data[3] == 0x4c && !data[4] && !data[5] && data[6] == 0x7e);
	if (reset) {
		synth_silence(synth, TRUE);
		reset_channels(synth);
		synth->master = 1.0f;
	} else if (size >= 8 && !memcmp(data, volume, 2) && data[3] == 0x04 && data[4] == 0x01) {
		synth->master = (float)((data[6] & 0x7f) << 7 | (data[5] & 0x7f)) / 16383.0f;
	}
}

static float sine(DWORD phase)
{
	const DWORD index = phase >> 22;
	const float part = (float)(phase & 0x3fffff) / 4194304.0f;
	return sines[index] + (sines[index + 1] - sines[index]) * part;
}

/* The share of a turn a pitch makes in a frame, in 32 bits; what the ear cannot hear is held below half a turn. */
static DWORD step_of(const synth *synth, float pitch)
{
	const float share = pitch / synth->rate;
	return (DWORD)((share < 0.49f ? share : 0.49f) * 4294967296.0f);
}

/* Adds a voice to the frames; pairs of floats. */
static void render_voice(synth *synth, voice *voice, float *mix, UINT frames)
{
	const channel *channel = &synth->channels[voice->channel];
	const BOOL drums = voice->channel == 9;
	const float loudness = (float)(channel->volume * channel->expression) / 16129.0f;
	const float gain = voice->gain * loudness * loudness * 0.25f, pan = (float)channel->pan / 127.0f;
	const float left = gain * (1.0f - pan), right = gain * pan;
	const float pitch = drums ? drum_of(voice->note).pitch : hertz(voice->note * 100 + channel->bend + channel->tuning);
	const float sustain = voice->patch->sustain;
	const DWORD modulator = step_of(synth, pitch * voice->patch->ratio);
	for (UINT frame = 0; frame < frames; ++frame) {
		if (voice->rising) {
			voice->level += voice->rise;
			if (voice->level >= 1.0f) {
				voice->level = 1.0f;
				voice->rising = FALSE;
			}
		} else if (voice->released) {
			voice->level *= voice->let_go;
		} else {
			voice->level = sustain + (voice->level - sustain) * voice->fall;
		}
		if (!voice->rising && voice->level < 0.0005f) {
			voice->active = FALSE;
			return;
		}
		/* A turn is 2 pi: a depth in radians becomes a share of the 32 bits of the phase. */
		const float bent = voice->depth * sine(voice->modulator) * 683565275.6f;
		float sample = sine(voice->carrier + (DWORD)(LONG)bent);
		if (voice->noise > 0.0f) {
			synth->random = synth->random * 1664525u + 1013904223u;
			sample = sample * (1.0f - voice->noise) + (float)(LONG)synth->random / 2147483648.0f * voice->noise;
		}
		sample *= voice->level;
		mix[frame * 2] += sample * left;
		mix[frame * 2 + 1] += sample * right;
		voice->carrier += step_of(synth, pitch * (1.0f + voice->slide));
		voice->modulator += modulator;
		voice->depth *= voice->depth_fall;
		voice->slide *= 0.9985f;
	}
}

static short to_sample(float value)
{
	value *= 32767.0f;
	return (short)(value > 32767.0f ? 32767.0f : value < -32768.0f ? -32768.0f : value);
}

void synth_render(synth *synth, short *out, UINT frames, float left, float right)
{
	float mix[128];
	while (frames) {
		const UINT some = frames < 64 ? frames : 64;
		memset(mix, 0, sizeof mix);
		for (int index = 0; index < VOICES; ++index)
			if (synth->voices[index].active)
				render_voice(synth, &synth->voices[index], mix, some);
		for (UINT frame = 0; frame < some; ++frame) {
			out[frame * 2] = to_sample(mix[frame * 2] * left * synth->master);
			out[frame * 2 + 1] = to_sample(mix[frame * 2 + 1] * right * synth->master);
		}
		out += some * 2;
		frames -= some;
	}
}
