// XAudio2 2.9 voices of xWMA, decoded on the host: a voice of WMA version 2 takes a buffer only with its table of decoded bytes after
// each packet, and then plays what the packets hold, here a second of 1000 Hz at half of full scale, which a volume meter on the voice
// must see. The packets come from the file named on the command line, made by an encoder at 48 kb/s, 22 packets of 278 bytes; its
// codec data, which xWMA files themselves leave out, follows the format. The exit code names the first check that failed.
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmreg.h>
#include <xaudio2.h>
#include "xaudio2fx_types.h"

#pragma pack(push, 1)
static const struct {
	WAVEFORMATEX format;
	BYTE codec[10];
} wma = {{WAVE_FORMAT_WMAUDIO2, 1, 44100, 6000, 278, 16, 10}, {0, 0, 0, 0, 1, 0, 0, 0, 0, 0}};
#pragma pack(pop)

static BYTE packets[22 * 278];
static UINT32 decoded[22];

int raven_entry(void)
{
	const WCHAR *path = GetCommandLineW();
	while (*path && *path != L' ') path++;
	while (*path == L' ') path++;
	HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	DWORD read = 0;
	if (file == INVALID_HANDLE_VALUE || !ReadFile(file, packets, sizeof packets, &read, NULL) || read != sizeof packets)
		return 1;
	CloseHandle(file);
	HMODULE library = LoadLibraryW(L"xaudio2_9.dll");
	HRESULT (WINAPI *create)(IXAudio2 **, UINT32, XAUDIO2_PROCESSOR) = library ? (void *)GetProcAddress(library, "XAudio2Create") : NULL;
	HRESULT (WINAPI *create_meter)(IUnknown **) = library ? (void *)GetProcAddress(library, "CreateAudioVolumeMeter") : NULL;
	IXAudio2 *engine;
	IXAudio2MasteringVoice *master;
	IXAudio2SourceVoice *source;
	IUnknown *meter;
	if (!create || !create_meter || FAILED(create(&engine, 0, XAUDIO2_DEFAULT_PROCESSOR)) ||
		FAILED(IXAudio2_CreateMasteringVoice(engine, &master, 2, 48000, 0, NULL, NULL, AudioCategory_GameEffects)) ||
		FAILED(create_meter(&meter)))
		return 2;
	XAUDIO2_EFFECT_DESCRIPTOR descriptor = {meter, TRUE, 1};
	const XAUDIO2_EFFECT_CHAIN chain = {1, &descriptor};
	if (IXAudio2_CreateSourceVoice(engine, &source, &wma.format, 0, 2.0f, NULL, NULL, &chain) != S_OK)
		return 3;
	IUnknown_Release(meter);
	// Each packet decodes to a frame of 2048 samples of 16 bits.
	for (int index = 0; index < 22; index++)
		decoded[index] = (index + 1) * 2048 * 2;
	const XAUDIO2_BUFFER buffer = {XAUDIO2_END_OF_STREAM, sizeof packets, packets, 0, 0, 0, 0, 0, NULL};
	const XAUDIO2_BUFFER_WMA table = {decoded, 22}, short_table = {decoded, 21};
	if (IXAudio2SourceVoice_SubmitSourceBuffer(source, &buffer, NULL) != XAUDIO2_E_INVALID_CALL ||
		IXAudio2SourceVoice_SubmitSourceBuffer(source, &buffer, &short_table) != XAUDIO2_E_INVALID_CALL)
		return 4;
	if (IXAudio2SourceVoice_SubmitSourceBuffer(source, &buffer, &table) != S_OK || FAILED(IXAudio2SourceVoice_Start(source, 0, 0)))
		return 5;
	float loudest = 0, peaks[1], rms[1];
	levels levels_read = {peaks, rms, 1};
	// The count of samples played starts again at the end of the stream, so the most it reached is kept.
	XAUDIO2_VOICE_STATE state;
	UINT64 played = 0;
	for (int spins = 0;; spins++) {
		IXAudio2SourceVoice_GetState(source, &state, 0);
		if (!state.BuffersQueued) break;
		if (state.SamplesPlayed > played) played = state.SamplesPlayed;
		if (spins > 600) return 6;
		if (SUCCEEDED(IXAudio2SourceVoice_GetEffectParameters(source, 0, &levels_read, sizeof levels_read)) && peaks[0] > loudest)
			loudest = peaks[0];
		Sleep(5);
	}
	if (played < 44100)
		return 7;
	if (loudest < 0.4f || loudest > 0.6f)
		return 8;
	IXAudio2SourceVoice_DestroyVoice(source);
	IXAudio2MasteringVoice_DestroyVoice(master);
	IXAudio2_Release(engine);
	return 0;
}
