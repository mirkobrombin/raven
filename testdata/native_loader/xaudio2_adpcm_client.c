// XAudio2 2.9 source voices of Microsoft ADPCM: the standard seven coefficient pairs, a block of 32 to 512 samples a channel, mono or
// stereo, and no other layout. A buffer plays every sample of its whole blocks, which its end and SamplesPlayed count in samples, not
// bytes. The exit code names the first check that failed.
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmreg.h>
#include <xaudio2.h>

typedef struct adpcm_format {
	WAVEFORMATEX format;
	WORD samples_per_block, coefficient_count;
	short coefficients[7][2];
} adpcm_format;

static UINT64 played_at_end;
static HANDLE ended;
static IXAudio2SourceVoice *source;

static void WINAPI pass_start(IXAudio2VoiceCallback *self, UINT32 bytes) {}
static void WINAPI pass_end(IXAudio2VoiceCallback *self) {}
static void WINAPI stream_end(IXAudio2VoiceCallback *self) { SetEvent(ended); }
static void WINAPI buffer_start(IXAudio2VoiceCallback *self, void *context) {}
static void WINAPI buffer_end(IXAudio2VoiceCallback *self, void *context)
{
	XAUDIO2_VOICE_STATE state = {0};
	IXAudio2SourceVoice_GetState(source, &state, 0);
	played_at_end = state.SamplesPlayed;
}
static void WINAPI loop_end(IXAudio2VoiceCallback *self, void *context) {}
static void WINAPI voice_error(IXAudio2VoiceCallback *self, void *context, HRESULT error) {}
static IXAudio2VoiceCallbackVtbl voice_table = {pass_start, pass_end, stream_end, buffer_start, buffer_end, loop_end, voice_error};
static IXAudio2VoiceCallback voice_callback = {&voice_table};
static adpcm_format format_of(WORD channels, WORD samples_per_block)
{
	adpcm_format made = {{WAVE_FORMAT_ADPCM, channels, 22050, 0, (WORD)(channels * (7 + (samples_per_block - 2) / 2)), 4, 32},
		samples_per_block, 7, {{256, 0}, {512, -256}, {0, 0}, {192, 64}, {240, 0}, {460, -208}, {392, -232}}};
	made.format.nAvgBytesPerSec = made.format.nSamplesPerSec * made.format.nBlockAlign / samples_per_block;
	return made;
}

static BYTE blocks[4][38];
int raven_entry(void)
{
	HMODULE library = LoadLibraryW(L"xaudio2_9.dll");
	HRESULT (WINAPI *create)(IXAudio2 **, UINT32, XAUDIO2_PROCESSOR) = library ? (void *)GetProcAddress(library, "XAudio2Create") : NULL;
	IXAudio2 *engine = NULL;
	IXAudio2MasteringVoice *master = NULL;
	if (!create || create(&engine, 0, XAUDIO2_DEFAULT_PROCESSOR) != S_OK ||
		IXAudio2_CreateMasteringVoice(engine, &master, 2, 48000, 0, NULL, NULL, AudioCategory_GameEffects) != S_OK)
		return 1;
	adpcm_format mono = format_of(1, 64), stereo = format_of(2, 512);
	if (IXAudio2_CreateSourceVoice(engine, &source, &stereo.format, 0, 2.0f, NULL, NULL, NULL) != S_OK || !source)
		return 2;
	IXAudio2SourceVoice_DestroyVoice(source);
	source = NULL;
	adpcm_format odd = format_of(1, 100), loose = format_of(1, 64), three = format_of(3, 64);
	loose.format.nBlockAlign = 40;
	if (IXAudio2_CreateSourceVoice(engine, &source, &odd.format, 0, 2.0f, NULL, NULL, NULL) != E_INVALIDARG || source ||
		IXAudio2_CreateSourceVoice(engine, &source, &loose.format, 0, 2.0f, NULL, NULL, NULL) != E_INVALIDARG || source ||
		IXAudio2_CreateSourceVoice(engine, &source, &three.format, 0, 2.0f, NULL, NULL, NULL) != E_INVALIDARG || source)
		return 3;
	if (IXAudio2_CreateSourceVoice(engine, &source, &mono.format, 0, 2.0f, &voice_callback, NULL, NULL) != S_OK || !source)
		return 4;
	// Each block starts from its two samples and a step, and its nibbles move on from them.
	for (int block = 0; block < 4; ++block) {
		blocks[block][0] = (BYTE)(block % 7);
		blocks[block][1] = 16;
		blocks[block][3] = 0xd0;
		blocks[block][4] = 0x07;
		blocks[block][5] = 0xe8;
		blocks[block][6] = 0x03;
		for (int at = 7; at < 38; ++at)
			blocks[block][at] = (BYTE)(0x17 * at + block);
	}
	XAUDIO2_BUFFER buffer = {XAUDIO2_END_OF_STREAM, sizeof blocks, (const BYTE *)blocks, 0, 0, 0, 0, 0, NULL};
	ended = CreateEventW(NULL, TRUE, FALSE, NULL);
	XAUDIO2_BUFFER partial = {XAUDIO2_END_OF_STREAM, 50, (const BYTE *)blocks, 0, 0, 0, 0, 0, NULL};
	if (IXAudio2SourceVoice_SubmitSourceBuffer(source, &partial, NULL) != XAUDIO2_E_INVALID_CALL)
		return 5;
	if (IXAudio2SourceVoice_SubmitSourceBuffer(source, &buffer, NULL) != S_OK || IXAudio2SourceVoice_Start(source, 0, XAUDIO2_COMMIT_NOW) != S_OK ||
		WaitForSingleObject(ended, 5000) != WAIT_OBJECT_0)
		return 6;
	if (played_at_end != 4 * 64)
		return 7;
	IXAudio2SourceVoice_DestroyVoice(source);
	IXAudio2MasteringVoice_DestroyVoice(master);
	return IXAudio2_Release(engine) ? 8 : 0;
}
