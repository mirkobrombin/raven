// XAudio2 2.9's volume meter, CreateAudioVolumeMeter in xaudio2_9.dll, on a source voice: the peak and RMS of each channel over the last
// processing pass, read through the voice's effect parameters. One voice plays float samples; another plays a Microsoft ADPCM block
// whose samples rise from 1000 by 16 each, so its peak shows the block decoded. The exit code names the first check that failed.
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmreg.h>
#include <xaudio2.h>

#pragma pack(push, 1)
typedef struct levels {
	float *peaks, *rms;
	UINT32 channels;
} levels;
#pragma pack(pop)

typedef struct adpcm_format {
	WAVEFORMATEX format;
	WORD samples_per_block, coefficient_count;
	short coefficients[7][2];
} adpcm_format;
static float samples[4800 * 2];
static BYTE block[7 + 31];
static BOOL close_to(float value, float wanted) { return value > wanted - 0.0005f && value < wanted + 0.0005f; }

// Reads the meter once passes have run with the voice playing from their start, its first pass having begun with it, or gives up.
static BOOL meter(IXAudio2SourceVoice *voice, UINT32 channels, float *peaks, float *rms, float peak)
{
	levels read = {peaks, rms, channels};
	for (int tries = 0; tries < 200; ++tries) {
		Sleep(10);
		if (IXAudio2SourceVoice_GetEffectParameters(voice, 0, &read, sizeof read) != S_OK)
			return FALSE;
		if (close_to(peaks[0], peak))
			return Sleep(50), IXAudio2SourceVoice_GetEffectParameters(voice, 0, &read, sizeof read) == S_OK;
	}
	return FALSE;
}

int raven_entry(void)
{
	HMODULE library = LoadLibraryW(L"xaudio2_9.dll");
	HRESULT (WINAPI *create)(IXAudio2 **, UINT32, XAUDIO2_PROCESSOR) = library ? (void *)GetProcAddress(library, "XAudio2Create") : NULL;
	HRESULT (WINAPI *create_meter)(IUnknown **) = library ? (void *)GetProcAddress(library, "CreateAudioVolumeMeter") : NULL;
	IXAudio2 *engine = NULL;
	IXAudio2MasteringVoice *master = NULL;
	IXAudio2SourceVoice *source = NULL, *adpcm = NULL;
	IUnknown *first = NULL, *second = NULL;
	if (!create || !create_meter || create(&engine, 0, XAUDIO2_DEFAULT_PROCESSOR) != S_OK ||
		IXAudio2_CreateMasteringVoice(engine, &master, 2, 48000, 0, NULL, NULL, AudioCategory_GameEffects) != S_OK)
		return 1;
	if (create_meter(&first) != S_OK || !first || create_meter(&second) != S_OK)
		return 2;
	XAUDIO2_EFFECT_DESCRIPTOR descriptor = {first, TRUE, 2};
	const XAUDIO2_EFFECT_CHAIN chain = {1, &descriptor};
	const WAVEFORMATEX format = {WAVE_FORMAT_IEEE_FLOAT, 2, 48000, 48000 * 8, 8, 32, 0};
	if (IXAudio2_CreateSourceVoice(engine, &source, &format, 0, 2.0f, NULL, NULL, &chain) != S_OK)
		return 3;
	IUnknown_Release(first);
	for (int index = 0; index < 4800; ++index) {
		samples[index * 2] = index & 1 ? 0.5f : -0.5f;
		samples[index * 2 + 1] = -0.25f;
	}
	XAUDIO2_BUFFER buffer = {0, sizeof samples, (const BYTE *)samples, 0, 0, 0, 0, XAUDIO2_LOOP_INFINITE, NULL};
	float peaks[2] = {0}, rms[2] = {0};
	if (IXAudio2SourceVoice_SubmitSourceBuffer(source, &buffer, NULL) != S_OK || IXAudio2SourceVoice_Start(source, 0, XAUDIO2_COMMIT_NOW) ||
		!meter(source, 2, peaks, rms, 0.5f) || !close_to(peaks[1], 0.25f) || !close_to(rms[0], 0.5f) || !close_to(rms[1], 0.25f))
		return 4;
	// Levels of fewer channels than the meter's are left as they are.
	levels wrong = {peaks, rms, 1};
	if (IXAudio2SourceVoice_GetEffectParameters(source, 0, &wrong, sizeof wrong) != S_OK || peaks[1] != 0.25f)
		return 5;
	adpcm_format mono = {{WAVE_FORMAT_ADPCM, 1, 48000, 48000 * 38 / 64, 38, 4, 32}, 64, 7,
		{{256, 0}, {512, -256}, {0, 0}, {192, 64}, {240, 0}, {460, -208}, {392, -232}}};
	block[1] = 16, block[3] = block[5] = 0xe8, block[4] = block[6] = 0x03;
	for (int at = 7; at < 38; ++at)
		block[at] = 0x11;
	descriptor.pEffect = second, descriptor.OutputChannels = 1;
	XAUDIO2_BUFFER blocks = {0, sizeof block, block, 0, 0, 0, 0, XAUDIO2_LOOP_INFINITE, NULL};
	if (IXAudio2_CreateSourceVoice(engine, &adpcm, &mono.format, 0, 2.0f, NULL, NULL, &chain) != S_OK ||
		IXAudio2SourceVoice_SubmitSourceBuffer(adpcm, &blocks, NULL) != S_OK || IXAudio2SourceVoice_Start(adpcm, 0, XAUDIO2_COMMIT_NOW) ||
		!meter(adpcm, 1, peaks, rms, (1000 + 62 * 16) / 32768.0f))
		return 6;
	IXAudio2SourceVoice_DestroyVoice(adpcm), IXAudio2SourceVoice_DestroyVoice(source);
	if (IUnknown_Release(second))
		return 7;
	IXAudio2MasteringVoice_DestroyVoice(master);
	return IXAudio2_Release(engine) ? 8 : 0;
}
