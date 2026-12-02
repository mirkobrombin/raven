#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <xaudio2.h>

// XAudio2 2.9 as its documentation describes it: XAudio2Create is ordinal 1, as the apps that import it by ordinal need; one mastering
// voice at a time, which a source voice needs to exist; a source voice plays its buffers in order, telling its callback where each starts
// and ends and where the stream marked with XAUDIO2_END_OF_STREAM ends, and counts the samples it played since that end; it queues 64
// buffers at most.
// The engine calls its own callback once a processing pass. The exit code names the first check that failed.

static int passes, order[8], events;
static UINT64 played_at_end;
static HANDLE ended;
static IXAudio2SourceVoice *source;

static void WINAPI pass_start(IXAudio2EngineCallback *self) { ++passes; }
static void WINAPI pass_end(IXAudio2EngineCallback *self) {}
static void WINAPI critical(IXAudio2EngineCallback *self, HRESULT error) {}
static IXAudio2EngineCallbackVtbl engine_table = {pass_start, pass_end, critical};
static IXAudio2EngineCallback engine_callback = {&engine_table};

static void note(int what) { if (events < 8) order[events++] = what; }
static void WINAPI voice_pass_start(IXAudio2VoiceCallback *self, UINT32 bytes) {}
static void WINAPI voice_pass_end(IXAudio2VoiceCallback *self) {}
static void WINAPI stream_end(IXAudio2VoiceCallback *self) { note(9); SetEvent(ended); }
static void WINAPI buffer_start(IXAudio2VoiceCallback *self, void *context) { note((int)(INT_PTR)context); }
static void WINAPI buffer_end(IXAudio2VoiceCallback *self, void *context)
{
	XAUDIO2_VOICE_STATE state;
	note(10 + (int)(INT_PTR)context);
	IXAudio2SourceVoice_GetState(source, &state, 0);
	if (context == (void *)1)
		played_at_end = state.SamplesPlayed;
}
static void WINAPI loop_end(IXAudio2VoiceCallback *self, void *context) { note(20); }
static void WINAPI voice_error(IXAudio2VoiceCallback *self, void *context, HRESULT error) { note(30); }
static IXAudio2VoiceCallbackVtbl voice_table = {voice_pass_start, voice_pass_end, stream_end, buffer_start, buffer_end, loop_end, voice_error};
static IXAudio2VoiceCallback voice_callback = {&voice_table};

static float samples[4410 * 2];

int raven_entry(void)
{
	HMODULE library = LoadLibraryW(L"xaudio2_9.dll");
	HRESULT (WINAPI *create)(IXAudio2 **, UINT32, XAUDIO2_PROCESSOR) = library ? (void *)GetProcAddress(library, "XAudio2Create") : NULL;
	if (!create || (void *)create != (void *)GetProcAddress(library, MAKEINTRESOURCEA(1)))
		return 1;
	IXAudio2 *engine = NULL;
	IXAudio2MasteringVoice *master = NULL, *second = NULL;
	const WAVEFORMATEX format = {WAVE_FORMAT_IEEE_FLOAT, 2, 44100, 44100 * 8, 8, 32, 0};
	if (create(&engine, 0, XAUDIO2_DEFAULT_PROCESSOR) != S_OK || !engine || IXAudio2_RegisterForCallbacks(engine, &engine_callback) != S_OK)
		return 2;
	if (IXAudio2_CreateSourceVoice(engine, &source, &format, 0, 2.0f, &voice_callback, NULL, NULL) != XAUDIO2_E_INVALID_CALL || source)
		return 3;
	if (IXAudio2_CreateMasteringVoice(engine, &master, 2, 48000, 0, NULL, NULL, AudioCategory_GameEffects) != S_OK || !master ||
		IXAudio2_CreateMasteringVoice(engine, &second, 2, 48000, 0, NULL, NULL, AudioCategory_GameEffects) != XAUDIO2_E_INVALID_CALL)
		return 4;
	XAUDIO2_VOICE_DETAILS details = {0};
	IXAudio2MasteringVoice_GetVoiceDetails(master, &details);
	if (details.InputChannels != 2 || details.InputSampleRate != 48000)
		return 5;
	if (IXAudio2_CreateSourceVoice(engine, &source, &format, 0, 2.0f, &voice_callback, NULL, NULL) != S_OK || !source)
		return 6;
	for (int index = 0; index < 4410 * 2; ++index)
		samples[index] = (index & 32) ? 0.25f : -0.25f;
	XAUDIO2_BUFFER first = {0, sizeof samples, (const BYTE *)samples, 0, 0, 0, 0, 0, (void *)1};
	XAUDIO2_BUFFER last = {XAUDIO2_END_OF_STREAM, sizeof samples, (const BYTE *)samples, 0, 0, 0, 0, 0, (void *)2};
	ended = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (IXAudio2SourceVoice_SubmitSourceBuffer(source, &first, NULL) != S_OK || IXAudio2SourceVoice_SubmitSourceBuffer(source, &last, NULL) != S_OK)
		return 7;
	XAUDIO2_VOICE_STATE state = {0};
	IXAudio2SourceVoice_GetState(source, &state, 0);
	if (state.BuffersQueued != 2 || state.SamplesPlayed || state.pCurrentBufferContext != (void *)1)
		return 8;
	if (IXAudio2SourceVoice_Start(source, 0, XAUDIO2_COMMIT_NOW) != S_OK || WaitForSingleObject(ended, 5000) != WAIT_OBJECT_0)
		return 9;
	IXAudio2SourceVoice_GetState(source, &state, 0);
	if (events != 5 || order[0] != 1 || order[1] != 11 || order[2] != 2 || order[3] != 12 || order[4] != 9 || state.BuffersQueued ||
		played_at_end != 4410 || state.SamplesPlayed || !passes)
		return 10;
	/* Sixty-four buffers wait at most. */
	IXAudio2SourceVoice_Stop(source, 0, XAUDIO2_COMMIT_NOW);
	for (int index = 0; index < 64; ++index)
		if (IXAudio2SourceVoice_SubmitSourceBuffer(source, &first, NULL) != S_OK)
			return 11;
	if (IXAudio2SourceVoice_SubmitSourceBuffer(source, &first, NULL) != XAUDIO2_E_INVALID_CALL ||
		IXAudio2SourceVoice_FlushSourceBuffers(source) != S_OK)
		return 12;
	IXAudio2SourceVoice_DestroyVoice(source);
	IXAudio2MasteringVoice_DestroyVoice(master);
	return IXAudio2_Release(engine) ? 13 : 0;
}
