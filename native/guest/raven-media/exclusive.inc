/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Exclusive streams driven by an event (IAudioClient::Initialize, "Exclusive-Mode Streams"): the program and the device pass whole
 * buffers of one period to each other, and the event tells the program once a period that the next one is its own. The sound server
 * lends no program its device, so a clock here stands for it: it beats evenly, the same beat for the output and the microphone, and what
 * the program writes reaches the wave output with a little silence ahead of it, which hides that the server takes sound in steps of its
 * own. */

/* The rates a sound card runs at. */
static BOOL device_rate(DWORD rate)
{
	static const DWORD rates[] = {8000, 11025, 16000, 22050, 32000, 44100, 48000, 88200, 96000, 176400, 192000};
	for (UINT32 index = 0; index < ARRAYSIZE(rates); ++index)
		if (rates[index] == rate)
			return TRUE;
	return FALSE;
}

/* The endpoints an exclusive stream of this program holds: the speaker, then the microphone. */
static LONG exclusive_held[2];

/* Hundreds of nanoseconds of the performance counter. */
static double beat_now(void)
{
	LARGE_INTEGER now, frequency;
	QueryPerformanceCounter(&now);
	QueryPerformanceFrequency(&frequency);
	return (double)now.QuadPart * 10000000.0 / (double)frequency.QuadPart;
}

/* How far the beat is moved from the multiples of its period: the output follows the speed of the server's clock with it. */
static double beat_shift;
static CRITICAL_SECTION beat_lock = {(PCRITICAL_SECTION_DEBUG)-1, -1, 0, 0, 0, 0};

static double beat_length(const struct stream *self)
{
	return (double)self->period_frames * 10000000.0 / (double)self->format->nSamplesPerSec;
}

/* The next beat after a time. The microphone's comes an eighth of a period before the output's, so a program that wakes for the output
 * finds what was recorded meanwhile. */
static double next_beat(const struct stream *self, double after)
{
	const double length = beat_length(self);
	EnterCriticalSection(&beat_lock);
	const double shift = beat_shift - (self->input ? length / 8.0 : 0.0);
	LeaveCriticalSection(&beat_lock);
	const double beats = (after - shift) / length;
	return ((double)(LONGLONG)beats + 1.0) * length + shift;
}

/* The silence kept ahead of the program's sound: what the server takes at once, and two periods. */
static UINT32 lead_frames(const struct stream *self)
{
	const UINT32 taken = (UINT32)(3 * (UINT64)PERIOD * self->format->nSamplesPerSec / 10000000);
	return taken > 2 * self->period_frames ? taken : 2 * self->period_frames;
}

static HRESULT queue_block(struct stream *self, const BYTE *from, UINT32 frames);

/* Before the program's next buffer: when the wave output is about to run dry, as at the start or after the program came late, the
 * silence ahead of it is laid anew. A beat then finds lead_frames there, the buffer the program wrote for it included. */
static void lay_silence(struct stream *self)
{
	const UINT32 wanted = lead_frames(self) - self->period_frames;
	stream_taken(self);
	const UINT64 queued = self->silence + self->written, held = queued > self->sounded ? queued - self->sounded : 0;
	if (held >= wanted / 2)
		return;
	const UINT32 missing = wanted - (UINT32)held;
	if (SUCCEEDED(queue_block(self, NULL, missing)))
		self->silence += missing;
	self->drift = 0.0;
}

/* One beat of the output: the buffer written is the device's now, and the program may write the next. */
static void render_beat(struct stream *self)
{
	if (self->written - self->consumed >= self->period_frames)
		self->consumed += self->period_frames;
	self->beat = beat_now();
	stream_taken(self);
	/* What the wave output holds, silence and sound, and how it differs from what it should: smoothed, as the server counts in steps. */
	const double held = (double)(self->silence + self->written) - (double)self->sounded;
	const double wanted = (double)lead_frames(self);
	if (held < wanted / 2.0)
		return;
	self->drift += (held - wanted - self->drift) / 64.0;
	/* A fifth of a thousandth of the period at most, more than two sound cards ever differ by. */
	const double length = beat_length(self), most = length / 5000.0;
	double step = self->drift * 10000000.0 / (double)self->format->nSamplesPerSec / 1000.0;
	step = step > most ? most : step < -most ? -most : step;
	EnterCriticalSection(&beat_lock);
	beat_shift += step;
	LeaveCriticalSection(&beat_lock);
}

/* One beat of the microphone: a packet more is the program's. The first ones, and one the server holds back, are silence. */
static void capture_beat(struct stream *self)
{
	UINT32 filled = 0;
	while (filled < self->packet_count && ((volatile WAVEHDR *)self->packets + (self->head + filled) % self->packet_count)->dwFlags & WHDR_DONE)
		++filled;
	/* A server that records faster than the beat has its oldest packet dropped before the ring is full. */
	if (filled + 2 > self->packet_count && !self->pending) {
		waveInAddBuffer(self->wave_in, self->packets + self->head, sizeof(WAVEHDR));
		self->head = (self->head + 1) % self->packet_count;
	}
	if (self->exposed < 2)
		++self->exposed;
}

static DWORD WINAPI exclusive_worker(void *parameter)
{
	struct stream *self = parameter;
	const HANDLE timer = CreateWaitableTimerW(NULL, FALSE, NULL);
	const HANDLE waited[2] = {self->wave_event, timer};
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
	double due = next_beat(self, beat_now());
	for (;;) {
		/* A stream that stands still has no beat: its start, or its end, wakes this thread. */
		EnterCriticalSection(&self->lock);
		const BOOL still = !self->started && !self->closing;
		LeaveCriticalSection(&self->lock);
		if (still) {
			WaitForSingleObject(self->wave_event, INFINITE);
			due = next_beat(self, beat_now());
			continue;
		}
		LARGE_INTEGER left;
		left.QuadPart = (LONGLONG)(beat_now() - due);
		if (left.QuadPart < 0 && timer && SetWaitableTimer(timer, &left, 0, NULL, NULL, FALSE))
			WaitForMultipleObjects(2, waited, FALSE, INFINITE);
		else if (left.QuadPart < 0)
			WaitForSingleObject(self->wave_event, (DWORD)(-left.QuadPart / 10000));
		const double now = beat_now();
		EnterCriticalSection(&self->lock);
		const BOOL closing = self->closing;
		if (!closing && now >= due) {
			if (self->started && now >= self->first_beat) {
				self->input ? capture_beat(self) : render_beat(self);
				if (self->event)
					SetEvent(self->event);
			}
			due = next_beat(self, now + beat_length(self) / 4.0);
		}
		LeaveCriticalSection(&self->lock);
		if (closing)
			break;
	}
	if (timer)
		CloseHandle(timer);
	return 0;
}

/* The device plays the buffer it took at the last beat, at an even pace until the next. */
static UINT64 beat_position(struct stream *self)
{
	if (!self->consumed)
		return 0;
	UINT64 played = self->started ? (UINT64)((beat_now() - self->beat) * (double)self->format->nSamplesPerSec / 10000000.0) : self->period_frames;
	if (played > self->period_frames)
		played = self->period_frames;
	const UINT64 position = self->consumed - self->period_frames + played;
	/* A clock never goes back, as it would after a stop. */
	if (position > self->told)
		self->told = position;
	return self->told;
}

/* The periods an exclusive stream may ask for, and with an event a buffer of exactly one. */
static HRESULT exclusive_sizes(struct stream *self, DWORD flags, REFERENCE_TIME duration, REFERENCE_TIME periodicity, const WAVEFORMATEX *format)
{
	if (sample_kind(format) < 0 || !device_rate(format->nSamplesPerSec))
		return E_UNSUPPORTED_FORMAT;
	if (flags & STREAM_LOOPBACK)
		return E_INVALIDARG;
	if (periodicity && (periodicity < MIN_PERIOD || periodicity > 5000000))
		return E_INVALID_DEVICE_PERIOD;
	if (!(flags & STREAM_EVENTS))
		return duration > 20000000 ? E_BUFFER_SIZE_ERROR : S_OK;
	if (duration != periodicity)
		return E_BUFDURATION_PERIOD_NOT_EQUAL;
	if (!periodicity)
		return E_INVALID_DEVICE_PERIOD;
	self->period_frames = (UINT32)((periodicity * format->nSamplesPerSec + 5000000) / 10000000);
	return S_OK;
}
