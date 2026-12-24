/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: the engine that turns the messages of channels into sound. An instrument that a program brought plays its waves; for
   any other patch the synthesizer of winmm.dll makes a sound of the General MIDI kind. */
#include "music.h"
#include "../raven-winmm/synth.h"

enum { VOICES = 96, GROUPS = 64, MESSAGES = 4096, PATCHES = 256, PIECE = 256 };

typedef struct {
	BYTE program, high, low, volume, expression, pan;
	BYTE parameter_high, parameter_low;
	BOOL sustained;
	/* The pitch wheel, and how many cents it reaches. */
	int bend, range, tuning;
	/* What the patch means here; NULL for the synthesizer. */
	instrument *instrument;
} channel;

typedef enum { attack, decay, sustain, release } stage;

typedef struct {
	/* NULL for a voice at rest. */
	sound *sound;
	DWORD channel, name, age;
	BYTE note, velocity;
	WORD group;
	BOOL held;
	double at;
	/* The frame a wave ends at, and the part that is repeated. */
	UINT end, loop_start, loop_length;
	float cents, gain, pan;
	shape shape;
	stage stage;
	float level;
} voice;

typedef struct {
	REFERENCE_TIME time;
	DWORD order;
	enum { short_message, long_message, wave_on, wave_off } type;
	DWORD group, message, channel;
	wave_start start;
	BYTE *data;
} event;

struct engine {
	CRITICAL_SECTION lock;
	UINT rate;
	DWORD order, age;
	channel channels[GROUPS][16];
	/* One synthesizer for each group that needs it. */
	synth *synths[GROUPS];
	voice voices[VOICES];
	/* Sorted by time, the first one last. */
	event events[MESSAGES];
	UINT waiting;
	struct { DWORD patch; instrument *instrument; } patches[PATCHES];
	UINT known;
	float gain, wanted, step;
	float mix[PIECE * 2];
	short made[PIECE * 2];
};

float power_of_two(float value)
{
	/* The whole part goes into the exponent; a polynomial has the rest. */
	const int whole = (int)value - (value < (float)(int)value);
	const float x = value - (float)whole;
	union { float value; DWORD bits; } scale;
	if (whole < -126)
		return 0;
	scale.bits = (DWORD)(min(whole, 127) + 127) << 23;
	return scale.value * (1 + x * (0.6931472f + x * (0.2402265f + x * (0.0555041f + x * (0.0096181f + x * 0.0013334f)))));
}

/* ---- life ---- */

static void reset_channel(channel *self)
{
	self->volume = 100;
	self->expression = 127;
	self->pan = 64;
	self->bend = 0;
	self->range = 200;
	self->tuning = 0;
	self->sustained = FALSE;
	self->parameter_high = self->parameter_low = 127;
}

engine *new_engine(UINT rate)
{
	engine *const self = LocalAlloc(LPTR, sizeof *self);
	UINT group, index;
	if (!self)
		return NULL;
	synth_init();
	InitializeCriticalSection(&self->lock);
	self->rate = rate;
	self->gain = self->wanted = 1;
	for (group = 0; group < GROUPS; ++group)
		for (index = 0; index < 16; ++index)
			reset_channel(&self->channels[group][index]);
	return self;
}

static void drop_events(engine *self)
{
	while (self->waiting) {
		event *const last = &self->events[--self->waiting];
		LocalFree(last->data);
		if (last->type == wave_on)
			drop_sound(last->start.sound);
	}
}

static void end_voice(voice *voice)
{
	drop_sound(voice->sound);
	voice->sound = NULL;
}

void drop_engine(engine *self)
{
	UINT index;
	if (!self)
		return;
	drop_events(self);
	for (index = 0; index < VOICES; ++index)
		end_voice(&self->voices[index]);
	for (index = 0; index < self->known; ++index)
		drop_instrument(self->patches[index].instrument);
	for (index = 0; index < GROUPS; ++index)
		LocalFree(self->synths[index]);
	DeleteCriticalSection(&self->lock);
	LocalFree(self);
}

/* ---- instruments ---- */

static instrument *instrument_for(const engine *self, DWORD number, const channel *channel)
{
	const DWORD patch = (DWORD)channel->high << 16 | (DWORD)channel->low << 8 | channel->program;
	const DWORD wanted = number == 9 ? patch | 0x80000000 : patch;
	instrument *near_enough = NULL;
	UINT index;
	for (index = 0; index < self->known; ++index) {
		if (self->patches[index].patch == wanted)
			return self->patches[index].instrument;
		/* A drum kit of the program's may be on any channel, by its patch alone. */
		if (self->patches[index].patch == (patch | 0x80000000))
			near_enough = self->patches[index].instrument;
	}
	return near_enough;
}

static void find_instruments(engine *self)
{
	UINT group, index;
	for (group = 0; group < GROUPS; ++group)
		for (index = 0; index < 16; ++index)
			self->channels[group][index].instrument = instrument_for(self, index, &self->channels[group][index]);
}

BOOL engine_download(engine *self, instrument *instrument, DWORD patch)
{
	UINT index;
	BOOL done = TRUE;
	/* The General MIDI sounds are there without a download. */
	if (!instrument->count)
		return TRUE;
	EnterCriticalSection(&self->lock);
	for (index = 0; index < self->known && self->patches[index].patch != patch; ++index)
		;
	if (index < PATCHES) {
		if (index == self->known)
			++self->known;
		if (self->patches[index].instrument != instrument) {
			InterlockedIncrement(&instrument->references);
			drop_instrument(self->patches[index].instrument);
			self->patches[index].instrument = instrument;
			self->patches[index].patch = patch;
			find_instruments(self);
		}
	} else {
		done = FALSE;
	}
	LeaveCriticalSection(&self->lock);
	return done;
}

void engine_unload(engine *self, DWORD patch, const instrument *instrument)
{
	UINT index;
	EnterCriticalSection(&self->lock);
	for (index = 0; index < self->known; ++index)
		if (self->patches[index].patch == patch && self->patches[index].instrument == instrument) {
			drop_instrument(self->patches[index].instrument);
			self->patches[index] = self->patches[--self->known];
			self->patches[self->known].instrument = NULL;
			find_instruments(self);
			break;
		}
	LeaveCriticalSection(&self->lock);
}

/* ---- voices ---- */

/* A voice at rest, or else the quietest of those that are let go, or the oldest. */
static voice *take_voice(engine *self)
{
	voice *best = &self->voices[0];
	UINT index;
	for (index = 0; index < VOICES; ++index) {
		voice *const one = &self->voices[index];
		if (!one->sound) {
			best = one;
			break;
		}
		if (one->stage == release ? best->stage != release || one->level < best->level : best->stage != release && one->age < best->age)
			best = one;
	}
	end_voice(best);
	memset(best, 0, sizeof *best);
	best->age = ++self->age;
	return best;
}

static void note_off(engine *self, DWORD number, BYTE note)
{
	UINT index;
	for (index = 0; index < VOICES; ++index) {
		voice *const one = &self->voices[index];
		if (one->sound && !one->name && one->channel == number && one->note == note && one->stage != release) {
			if (self->channels[number / 16][number % 16].sustained)
				one->held = TRUE;
			else
				one->stage = release;
		}
	}
}

static void note_on(engine *self, DWORD number, const channel *channel, BYTE note, BYTE velocity)
{
	const instrument *const from = channel->instrument;
	DWORD index;
	UINT other;
	for (index = 0; index < from->count; ++index) {
		const region *const region = &from->regions[index];
		voice *one;
		if (note < region->low || note > region->high || velocity < region->softest || velocity > region->loudest)
			continue;
		/* A closed hi-hat ends an open one. */
		for (other = 0; region->group && other < VOICES; ++other)
			if (self->voices[other].sound && self->voices[other].channel == number && self->voices[other].group == region->group)
				end_voice(&self->voices[other]);
		one = take_voice(self);
		one->sound = region->sound;
		InterlockedIncrement(&region->sound->references);
		one->channel = number;
		one->note = note;
		one->velocity = velocity;
		one->group = region->group;
		one->end = region->sound->frames;
		one->loop_start = region->loop_start;
		one->loop_length = region->loop_length;
		one->cents = (float)(((int)note - region->unity) * 100 + region->tune);
		one->gain = region->gain * (float)(velocity * velocity) / (127.0f * 127.0f);
		one->pan = region->shape.pan;
		one->shape = region->shape;
		return;
	}
}

static void stop_channel(engine *self, DWORD number, BOOL at_once)
{
	UINT index;
	for (index = 0; index < VOICES; ++index) {
		voice *const one = &self->voices[index];
		if (!one->sound || one->name || one->channel != number)
			continue;
		if (at_once)
			end_voice(one);
		else
			one->stage = release;
	}
}

static void control(engine *self, DWORD number, channel *channel, BYTE controller, BYTE value)
{
	UINT index;
	switch (controller) {
	case 0: channel->high = value; break;
	case 32: channel->low = value; break;
	case 7: channel->volume = value; break;
	case 10: channel->pan = value; break;
	case 11: channel->expression = value; break;
	case 6:
		if (!channel->parameter_high && !channel->parameter_low)
			channel->range = value * 100;
		else if (!channel->parameter_high && channel->parameter_low == 2)
			channel->tuning = (value - 64) * 100;
		break;
	case 64:
		channel->sustained = value >= 64;
		for (index = 0; !channel->sustained && index < VOICES; ++index)
			if (self->voices[index].sound && self->voices[index].channel == number && self->voices[index].held) {
				self->voices[index].held = FALSE;
				self->voices[index].stage = release;
			}
		break;
	case 98: case 99: channel->parameter_high = channel->parameter_low = 127; break;
	case 100: channel->parameter_low = value; break;
	case 101: channel->parameter_high = value; break;
	case 120: stop_channel(self, number, TRUE); break;
	case 121:
		channel->bend = 0;
		channel->expression = 127;
		channel->sustained = FALSE;
		break;
	case 123: stop_channel(self, number, FALSE); break;
	}
}

static synth *synth_for(engine *self, DWORD group)
{
	if (!self->synths[group] && (self->synths[group] = LocalAlloc(LPTR, synth_size())))
		synth_start(self->synths[group], self->rate);
	return self->synths[group];
}

static void short_event(engine *self, DWORD group, DWORD message)
{
	const BYTE status = message & 0xf0, first = message >> 8 & 0x7f, second = message >> 16 & 0x7f;
	const DWORD number = group * 16 + (message & 15);
	channel *const channel = &self->channels[group][message & 15];
	/* A note goes to one of the two; whatever shapes a channel goes to both, as its patch may change. */
	if (status == 0x90 && second) {
		if (channel->instrument) {
			note_on(self, number, channel, first, second);
			return;
		}
	} else if (status == 0x80 || status == 0x90) {
		note_off(self, number, first);
	} else if (status == 0xb0) {
		control(self, number, channel, first, second);
	} else if (status == 0xe0) {
		channel->bend = (first | second << 7) - 8192;
	} else if (status == 0xc0) {
		channel->program = first;
		channel->instrument = instrument_for(self, message & 15, channel);
	}
	if (status != 0x90 || self->synths[group] || !channel->instrument) {
		synth *const synth = synth_for(self, group);
		if (synth)
			synth_message(synth, message);
	}
}

static void start_wave(engine *self, const event *event)
{
	const wave_start *const start = &event->start;
	voice *const one = take_voice(self);
	one->sound = start->sound;
	InterlockedIncrement(&start->sound->references);
	one->channel = event->group * 16 + event->channel;
	one->name = start->name;
	one->at = min(start->from, start->sound->frames);
	one->end = min(start->frames, start->sound->frames - (UINT)one->at) + (UINT)one->at;
	if (start->loops) {
		one->loop_start = start->sound->loop_start;
		one->loop_length = start->sound->loop_length;
	}
	one->cents = start->pitch;
	one->gain = start->gain;
	one->shape.sustain = 1;
}

/* ---- the queue ---- */

/* Makes room for an event in its place; the lock is held. */
static event *place_event(engine *self, REFERENCE_TIME time, DWORD group)
{
	UINT place = self->waiting;
	event *made;
	if (self->waiting == MESSAGES || !group || group > GROUPS)
		return NULL;
	while (place && self->events[place - 1].time <= time)
		--place;
	memmove(&self->events[place + 1], &self->events[place], (self->waiting - place) * sizeof(event));
	++self->waiting;
	made = &self->events[place];
	memset(made, 0, sizeof *made);
	made->time = time;
	made->group = group - 1;
	return made;
}

void engine_message(engine *self, REFERENCE_TIME time, DWORD group, DWORD message)
{
	event *made;
	EnterCriticalSection(&self->lock);
	if ((made = place_event(self, time, group)))
		made->message = message;
	LeaveCriticalSection(&self->lock);
}

void engine_exclusive(engine *self, REFERENCE_TIME time, DWORD group, const BYTE *data, DWORD size)
{
	BYTE *const copy = LocalAlloc(LMEM_FIXED, size);
	event *made;
	if (!copy)
		return;
	memcpy(copy, data, size);
	EnterCriticalSection(&self->lock);
	if ((made = place_event(self, time, group))) {
		made->type = long_message;
		made->message = size;
		made->data = copy;
	} else {
		LocalFree(copy);
	}
	LeaveCriticalSection(&self->lock);
}

void engine_wave(engine *self, DWORD group, DWORD channel, const wave_start *start)
{
	event *made;
	EnterCriticalSection(&self->lock);
	if ((made = place_event(self, start->time, group))) {
		made->type = wave_on;
		made->channel = channel & 15;
		made->start = *start;
		InterlockedIncrement(&start->sound->references);
	}
	LeaveCriticalSection(&self->lock);
}

void engine_stop_wave(engine *self, REFERENCE_TIME time, DWORD name)
{
	event *made;
	EnterCriticalSection(&self->lock);
	if ((made = place_event(self, time, 1))) {
		made->type = wave_off;
		made->message = name;
	}
	LeaveCriticalSection(&self->lock);
}

static void play_event(engine *self, event *event)
{
	UINT index;
	switch (event->type) {
	case short_message: short_event(self, event->group, event->message); break;
	case long_message:
		if (synth_for(self, event->group))
			synth_exclusive(self->synths[event->group], event->data, event->message);
		LocalFree(event->data);
		break;
	case wave_on:
		start_wave(self, event);
		drop_sound(event->start.sound);
		break;
	case wave_off:
		for (index = 0; index < VOICES; ++index)
			if (self->voices[index].sound && self->voices[index].name == event->message)
				self->voices[index].stage = release;
		break;
	}
}

void engine_silence(engine *self)
{
	UINT index;
	EnterCriticalSection(&self->lock);
	drop_events(self);
	for (index = 0; index < VOICES; ++index)
		end_voice(&self->voices[index]);
	for (index = 0; index < GROUPS; ++index)
		if (self->synths[index])
			synth_silence(self->synths[index], TRUE);
	LeaveCriticalSection(&self->lock);
}

void engine_volume(engine *self, float gain, float seconds)
{
	EnterCriticalSection(&self->lock);
	self->wanted = gain;
	self->step = (gain - self->gain) / max(seconds * (float)self->rate, 1.0f);
	LeaveCriticalSection(&self->lock);
}

UINT engine_voices(engine *self)
{
	UINT index, count = 0;
	EnterCriticalSection(&self->lock);
	for (index = 0; index < VOICES; ++index)
		count += self->voices[index].sound != NULL;
	for (index = 0; index < GROUPS; ++index)
		count += self->synths[index] && synth_sounding(self->synths[index]);
	LeaveCriticalSection(&self->lock);
	return count;
}

/* ---- sound ---- */

/* What a loudness falls by from one frame to the next to be 96 decibels down after some seconds. */
static float fall_over(const engine *self, float seconds) { return power_of_two(-16.0f / max(seconds * (float)self->rate, 1.0f)); }

/* Moves the envelope on by a frame; FALSE at its end. */
static BOOL shape_voice(voice *one, float rise, float fall, float let_go)
{
	switch (one->stage) {
	case attack:
		if ((one->level += rise) >= 1) {
			one->level = 1;
			one->stage = decay;
		}
		break;
	case decay:
		if ((one->level *= fall) <= one->shape.sustain) {
			one->level = one->shape.sustain;
			one->stage = sustain;
		}
		break;
	case sustain: break;
	case release: one->level *= let_go; break;
	}
	return one->level > 0.00002f || one->stage == attack;
}

static void render_voice(engine *self, voice *one, float *mix, UINT frames)
{
	const channel *const channel = &self->channels[one->channel / 16][one->channel % 16];
	const sound *const sound = one->sound;
	const float cents = one->cents + (float)channel->tuning + (float)channel->bend * (float)channel->range / 8192.0f;
	const double step = (double)power_of_two(cents / 1200.0f) * sound->rate / self->rate;
	const float loud = one->gain * (float)(channel->volume * channel->volume) * (float)(channel->expression * channel->expression) /
		(127.0f * 127.0f * 127.0f * 127.0f) / 32768.0f;
	const float pan = max(-1.0f, min(1.0f, one->pan + (float)(channel->pan - 64) / 64.0f));
	/* The middle has both sides 3 decibels down; the polynomial is close to a quarter of a sine. */
	const float side = (pan + 1) / 2, other = 1 - side;
	const float right = loud * side * (1.5708f - 0.5708f * side), left = loud * other * (1.5708f - 0.5708f * other);
	const float rise = 1.0f / max(one->shape.attack * (float)self->rate, 1.0f), fall = fall_over(self, one->shape.decay);
	const float let_go = fall_over(self, max(one->shape.release, 0.02f));
	UINT frame;
	for (frame = 0; frame < frames; ++frame) {
		const BOOL loops = one->loop_length && one->stage != release;
		UINT here, next;
		float part;
		while (one->loop_length && loops && one->at >= one->loop_start + one->loop_length)
			one->at -= one->loop_length;
		if (one->at >= one->end || !shape_voice(one, rise, fall, let_go)) {
			end_voice(one);
			return;
		}
		here = (UINT)one->at;
		part = (float)(one->at - here);
		next = here + 1;
		if (loops && next >= one->loop_start + one->loop_length)
			next = one->loop_start;
		next = min(next, one->end - 1);
		if (sound->channels == 2) {
			mix[frame * 2] += left * one->level * ((float)sound->samples[here * 2] * (1 - part) + (float)sound->samples[next * 2] * part);
			mix[frame * 2 + 1] += right * one->level * ((float)sound->samples[here * 2 + 1] * (1 - part) + (float)sound->samples[next * 2 + 1] * part);
		} else {
			const float value = one->level * ((float)sound->samples[here] * (1 - part) + (float)sound->samples[next] * part);
			mix[frame * 2] += left * value;
			mix[frame * 2 + 1] += right * value;
		}
		one->at += step;
	}
}

static short to_sample(float value)
{
	const float scaled = value * 32767.0f;
	return (short)(scaled > 32767 ? 32767 : scaled < -32768 ? -32768 : (int)scaled);
}

static void render_piece(engine *self, short *out, UINT frames, UINT channels)
{
	UINT index, frame;
	memset(self->mix, 0, frames * 2 * sizeof(float));
	for (index = 0; index < GROUPS; ++index)
		if (self->synths[index] && synth_sounding(self->synths[index])) {
			synth_render(self->synths[index], self->made, frames, 1, 1);
			for (frame = 0; frame < frames * 2; ++frame)
				self->mix[frame] += (float)self->made[frame] / 32768.0f;
		}
	for (index = 0; index < VOICES; ++index)
		if (self->voices[index].sound)
			render_voice(self, &self->voices[index], self->mix, frames);
	for (frame = 0; frame < frames; ++frame) {
		if (self->gain != self->wanted) {
			self->gain += self->step;
			if (self->step > 0 ? self->gain > self->wanted : self->gain < self->wanted)
				self->gain = self->wanted;
		}
		if (channels == 2) {
			out[frame * 2] = to_sample(self->mix[frame * 2] * self->gain);
			out[frame * 2 + 1] = to_sample(self->mix[frame * 2 + 1] * self->gain);
		} else {
			out[frame] = to_sample((self->mix[frame * 2] + self->mix[frame * 2 + 1]) / 2 * self->gain);
		}
	}
}

void engine_render(engine *self, short *out, UINT frames, UINT channels, REFERENCE_TIME time)
{
	UINT done = 0;
	EnterCriticalSection(&self->lock);
	while (done < frames) {
		const REFERENCE_TIME here = time + (REFERENCE_TIME)done * SECOND / self->rate;
		UINT piece = min(frames - done, (UINT)PIECE);
		while (self->waiting && self->events[self->waiting - 1].time <= here)
			play_event(self, &self->events[--self->waiting]);
		if (self->waiting) {
			/* Up to the frame that the next event belongs to. */
			const REFERENCE_TIME until = (self->events[self->waiting - 1].time - here) * self->rate / SECOND + 1;
			piece = (UINT)min((REFERENCE_TIME)piece, until);
		}
		render_piece(self, out + done * channels, piece, channels);
		done += piece;
	}
	LeaveCriticalSection(&self->lock);
}
