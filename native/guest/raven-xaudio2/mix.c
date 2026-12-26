/* SPDX-License-Identifier: MIT
 *
 * One processing pass: the engine's callbacks around it; each started source voice reads its queue, its buffers' callbacks coming as it
 * starts and finishes each, resampled by linear interpolation to the rate of the voices it sends to; then the submix voices from the
 * lowest processing stage up, and last the mastering voice. Each voice filters its frames when made to, scales them by its volumes and
 * adds them to the inputs of its sends through their matrices.
 */
#include "xaudio2_private.h"

#define CALL(voice, method, ...) do { if ((voice)->callback) (voice)->callback->lpVtbl->method((voice)->callback, ##__VA_ARGS__); } while (0)

/* A frame of scratch space for the engine, of at least so many floats. */
static float *scratch(engine *owner, UINT32 floats)
{
	if (floats > owner->scratch_size) {
		float *grown = owner->scratch ? HeapReAlloc(GetProcessHeap(), 0, owner->scratch, floats * sizeof(float)) :
			HeapAlloc(GetProcessHeap(), 0, floats * sizeof(float));
		if (!grown)
			return NULL;
		owner->scratch = grown;
		owner->scratch_size = floats;
	}
	return owner->scratch;
}

static void finish_buffer(voice *self)
{
	const XAUDIO2_BUFFER finished = self->queue[self->head].buffer;
	HeapFree(GetProcessHeap(), 0, self->queue[self->head].decoded);
	self->head = (self->head + 1) % XAUDIO2_MAX_QUEUED_BUFFERS;
	--self->count;
	CALL(self, OnBufferEnd, finished.pContext);
	if (finished.Flags & XAUDIO2_END_OF_STREAM) {
		self->played = 0;
		CALL(self, OnStreamEnd);
	}
}

/* The next frame of the voice's queue into out; FALSE when the queue has none. */
static BOOL next_frame(voice *self, float *out)
{
	while (self->count) {
		queued *head = self->queue + self->head;
		const XAUDIO2_BUFFER *buffer = &head->buffer;
		const UINT32 end = buffer->PlayLength ? buffer->PlayBegin + buffer->PlayLength : source_frames(self, buffer);
		const UINT32 loop_end = buffer->LoopLength ? buffer->LoopBegin + buffer->LoopLength : end;
		if (!head->started) {
			head->started = TRUE;
			CALL(self, OnBufferStart, buffer->pContext);
			continue;
		}
		if (buffer->LoopCount && head->loops_left && head->cursor >= loop_end) {
			head->cursor = buffer->LoopBegin;
			if (head->loops_left != XAUDIO2_LOOP_INFINITE)
				--head->loops_left;
			CALL(self, OnLoopEnd, buffer->pContext);
		}
		if (head->cursor >= end) {
			finish_buffer(self);
			continue;
		}
		source_frame(self, buffer->pAudioData, head->cursor++, out);
		++self->played;
		/* The buffer's last frame ends it at once, so that its OnBufferEnd comes before the voice reads past it. */
		if (head->cursor >= end && !(buffer->LoopCount && head->loops_left && loop_end >= end))
			finish_buffer(self);
		return TRUE;
	}
	return FALSE;
}

/* The bytes the voice must have queued for this pass not to run dry. */
static UINT32 bytes_required(const voice *self, double step, UINT32 frames)
{
	const UINT64 needed = (UINT64)(self->position + step * frames);
	UINT64 available = 0;
	for (UINT32 index = 0; index < self->count && available < needed; ++index) {
		const queued *each = self->queue + (self->head + index) % XAUDIO2_MAX_QUEUED_BUFFERS;
		const XAUDIO2_BUFFER *buffer = &each->buffer;
		const UINT32 end = buffer->PlayLength ? buffer->PlayBegin + buffer->PlayLength : source_frames(self, buffer);
		available += end > each->cursor ? end - each->cursor : 0;
	}
	return available >= needed ? 0 : (UINT32)source_bytes(self, needed - available);
}

/* The voice's filter as XAudio2 describes it, a state-variable filter whose frequency and 1/Q its parameters give. */
static void apply_filter(voice *self, float *frames, UINT32 count)
{
	const float frequency = self->filter.Frequency, damping = self->filter.OneOverQ;
	for (UINT32 channel = 0; channel < self->channels; ++channel) {
		float low = self->filter_state[channel * 2], band = self->filter_state[channel * 2 + 1];
		for (UINT32 index = 0; index < count; ++index) {
			float *sample = frames + index * self->channels + channel;
			low += frequency * band;
			const float high = *sample - low - damping * band;
			band += frequency * high;
			*sample = self->filter.Type == LowPassFilter ? low : self->filter.Type == BandPassFilter ? band :
				self->filter.Type == HighPassFilter ? high : low + high;
		}
		self->filter_state[channel * 2] = low;
		self->filter_state[channel * 2 + 1] = band;
	}
}

/* Frames of the voice, filtered and scaled, into the inputs of its sends, all of which have count frames. */
static void send_frames(voice *self, float *frames, UINT32 count)
{
	const UINT32 channels = self->out_channels;
	if (self->flags & XAUDIO2_VOICE_USEFILTER)
		apply_filter(self, frames, count);
	frames = effects_run(self, frames, count);
	for (UINT32 index = 0; index < count; ++index)
		for (UINT32 channel = 0; channel < channels; ++channel)
			frames[index * channels + channel] *= self->volume * self->channel_volumes[channel];
	for (UINT32 each = 0; each < self->sends; ++each) {
		voice *target = self->outputs[each].target;
		const float *matrix = self->outputs[each].matrix;
		for (UINT32 index = 0; index < count && index < target->input_frames; ++index) {
			float *into = target->input + index * target->channels;
			const float *from = frames + index * channels;
			for (UINT32 out = 0; out < target->channels; ++out)
				for (UINT32 in = 0; in < channels; ++in)
					into[out] += matrix[out * channels + in] * from[in];
		}
	}
}

static void play_source(engine *owner, voice *self)
{
	const UINT32 channels = self->channels;
	const UINT32 frames = self->sends ? self->outputs[0].target->input_frames : owner->mastering->input_frames;
	const UINT32 target_rate = self->sends ? self->outputs[0].target->rate : owner->mastering->rate;
	const double step = (double)self->rate * self->ratio / target_rate;
	for (UINT32 index = 0; index < self->flushed_count; ++index)
		CALL(self, OnBufferEnd, self->flushed[index]);
	self->flushed_count = 0;
	if (!self->started)
		return;
	/* The callback of 2.0 is not told how many bytes the pass needs. */
	if (owner->version)
		CALL(self, OnVoiceProcessingPassStart, bytes_required(self, step, frames));
	else if (self->callback)
		((void (WINAPI *)(IXAudio2VoiceCallback *))(void *)self->callback->lpVtbl->OnVoiceProcessingPassStart)(self->callback);
	float *out = scratch(owner, channels * frames);
	if (!out)
		return;
	float *before = self->last, *after = self->last + channels;
	for (UINT32 index = 0; index < frames; ++index) {
		while (self->position >= 1) {
			memcpy(before, after, channels * sizeof(float));
			if (!next_frame(self, after))
				memset(after, 0, channels * sizeof(float));
			self->position -= 1;
		}
		for (UINT32 channel = 0; channel < channels; ++channel)
			out[index * channels + channel] = before[channel] + (after[channel] - before[channel]) * (float)self->position;
		self->position += step;
	}
	send_frames(self, out, frames);
	CALL(self, OnVoiceProcessingPassEnd);
}

/* A submix voice's input, at the rate of its sends when that differs from its own, on to them. */
static void play_submix(engine *owner, voice *self)
{
	const UINT32 channels = self->channels;
	const voice *first = self->sends ? self->outputs[0].target : NULL;
	if (!first || first->rate == self->rate) {
		send_frames(self, self->input, self->input_frames);
		return;
	}
	float *out = scratch(owner, channels * first->input_frames);
	if (!out)
		return;
	const double step = (double)(self->input_frames - 1) / (first->input_frames > 1 ? first->input_frames - 1 : 1);
	for (UINT32 index = 0; index < first->input_frames; ++index) {
		const double at = index * step;
		const UINT32 whole = (UINT32)at;
		const float part = (float)(at - whole);
		const UINT32 next = whole + 1 < self->input_frames ? whole + 1 : whole;
		for (UINT32 channel = 0; channel < channels; ++channel) {
			const float a = self->input[whole * channels + channel], b = self->input[next * channels + channel];
			out[index * channels + channel] = a + (b - a) * part;
		}
	}
	send_frames(self, out, first->input_frames);
}

void mix_pass(engine *owner, float *out)
{
	voice *master = owner->mastering;
	for (UINT32 index = 0; index < owner->callback_count; ++index)
		owner->callbacks[index]->lpVtbl->OnProcessingPassStart(owner->callbacks[index]);
	for (voice *each = owner->voices; each; each = each->next)
		if (each->kind != SOURCE_VOICE)
			memset(each->input, 0, each->channels * each->input_frames * sizeof(float));
	for (voice *each = owner->voices; each; each = each->next)
		if (each->kind == SOURCE_VOICE)
			play_source(owner, each);
	/* The submix voices in the order of their stages, each after every one that may send to it. */
	for (UINT32 stage = 0, next = 0; next != ~0u; stage = next) {
		next = ~0u;
		for (voice *each = owner->voices; each; each = each->next)
			if (each->kind == SUBMIX_VOICE) {
				if (each->stage == stage)
					play_submix(owner, each);
				else if (each->stage > stage && each->stage < next)
					next = each->stage;
			}
	}
	const UINT32 channels = master->channels;
	if (master->flags & XAUDIO2_VOICE_USEFILTER)
		apply_filter(master, master->input, master->input_frames);
	const float *mixed = effects_run(master, master->input, master->input_frames);
	for (UINT32 index = 0; index < master->input_frames; ++index)
		for (UINT32 channel = 0; channel < channels; ++channel) {
			const float sample = mixed[index * channels + channel] * master->volume * master->channel_volumes[channel];
			out[index * channels + channel] = sample > 1 ? 1 : sample < -1 ? -1 : sample;
		}
	for (UINT32 index = 0; index < owner->callback_count; ++index)
		owner->callbacks[index]->lpVtbl->OnProcessingPassEnd(owner->callbacks[index]);
}
