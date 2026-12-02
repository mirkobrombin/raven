/* SPDX-License-Identifier: MIT
 *
 * One processing pass: the engine's callbacks around it; each started source voice reads its queue, its buffers' callbacks coming as it
 * starts and finishes each, resampled by linear interpolation to the rate of the voices it sends to; then the submix voices from the
 * lowest processing stage up, and last the mastering voice. Each voice filters its frames when made to, scales them by its volumes and
 * adds them to the inputs of its sends through their matrices.
 */
#include "xaudio2_private.h"
#include "../raven-audio/samples.h"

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
		const UINT32 end = buffer->PlayLength ? buffer->PlayBegin + buffer->PlayLength : buffer->AudioBytes / self->format.Format.nBlockAlign;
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
		const BYTE *at = buffer->pAudioData + (SIZE_T)head->cursor++ * self->format.Format.nBlockAlign;
		for (UINT32 channel = 0; channel < self->channels; ++channel)
			out[channel] = sample_of(at + channel * self->sample_bytes, self->sample_bytes, self->is_float);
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
		const UINT32 end = buffer->PlayLength ? buffer->PlayBegin + buffer->PlayLength : buffer->AudioBytes / self->format.Format.nBlockAlign;
		available += end > each->cursor ? end - each->cursor : 0;
	}
	return available >= needed ? 0 : (UINT32)(needed - available) * self->format.Format.nBlockAlign;
}
