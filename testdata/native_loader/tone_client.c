#define INITGUID
#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <mmsystem.h>
#include <mmreg.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <dsound.h>
#include <xaudio2.h>
#include <x3daudio.h>
#include "xaudio2fx_types.h"
#include <stddef.h>

/* Plays or records one second of a tone through one audio API, for scripts/check-audio-tones.py, which records what the sound server
 * got and checks its frequency, length and gaps. The mode is the first argument; a recording mode takes the file to write as the second:
 *   wasapi waveout dsound playsound mix xaudio2 xaudio2-adpcm x3daudio xaudio2-fx xaudio2-reverb
 *   xwma FILE cap-wasapi cap-wavein cap-dsound
 * The exit code is 0, or the step that failed. */

void *memset(void *target, int value, size_t size)
{
	volatile unsigned char *bytes = target;
	while (size--) *bytes++ = (unsigned char)value;
	return target;
}

typedef struct tone {
	float phase, step;
} tone;

/* The sine of a phase in turns, [0, 1): this program links no C runtime. */
static float sine(float turns)
{
	float x = turns < 0.5f ? turns : turns - 1.0f;
	if (x > 0.25f) x = 0.5f - x;
	else if (x < -0.25f) x = -0.5f - x;
	x *= 6.2831853f;
	const float square = x * x;
	return x * (1 - square / 6 * (1 - square / 20 * (1 - square / 42 * (1 - square / 72))));
}

static tone tone_of(float frequency, float rate) { return (tone){0, frequency / rate}; }

/* Half of full scale. */
static float next(tone *wave)
{
	const float value = 0.5f * sine(wave->phase);
	wave->phase += wave->step;
	if (wave->phase >= 1) wave->phase -= 1;
	return value;
}

static void fill16(short *out, DWORD frames, DWORD channels, tone *wave)
{
	for (DWORD frame = 0; frame < frames; frame++) {
		const short value = (short)(next(wave) * 32767.0f);
		for (DWORD channel = 0; channel < channels; channel++) *out++ = value;
	}
}

static WAVEFORMATEX pcm(DWORD rate, WORD channels, WORD bits)
{
	WAVEFORMATEX format = {WAVE_FORMAT_PCM, channels, rate, rate * channels * bits / 8, (WORD)(channels * bits / 8), bits, 0};
	return format;
}

static BYTE recorded[1 << 20];

/* The recording with its format in front: rate, channels, bits, 1 for float. */
static int save(const WCHAR *path, const WAVEFORMATEX *format, BOOL is_float, DWORD bytes)
{
	const DWORD header[4] = {format->nSamplesPerSec, format->nChannels, format->wBitsPerSample, (DWORD)is_float};
	const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	DWORD written;
	if (file == INVALID_HANDLE_VALUE) return 90;
	if (!WriteFile(file, header, sizeof header, &written, NULL) || !WriteFile(file, recorded, bytes, &written, NULL)) return 91;
	CloseHandle(file);
	return 0;
}

static BOOL float_format(const WAVEFORMATEX *format)
{
	return format->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
		(format->wFormatTag == WAVE_FORMAT_EXTENSIBLE && ((const WAVEFORMATEXTENSIBLE *)format)->SubFormat.Data1 == WAVE_FORMAT_IEEE_FLOAT);
}

static int open_client(EDataFlow flow, IAudioClient **client, WAVEFORMATEX **format)
{
	IMMDeviceEnumerator *devices;
	IMMDevice *device;
	if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED))) return 1;
	if (FAILED(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator, (void **)&devices))) return 2;
	if (FAILED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(devices, flow, eConsole, &device))) return 3;
	if (FAILED(IMMDevice_Activate(device, &IID_IAudioClient, CLSCTX_ALL, NULL, (void **)client))) return 4;
	if (FAILED(IAudioClient_GetMixFormat(*client, format))) return 5;
	if ((*format)->wBitsPerSample != (float_format(*format) ? 32 : 16)) return 6;
	if (FAILED(IAudioClient_Initialize(*client, AUDCLNT_SHAREMODE_SHARED, 0, 2000000, 0, *format, NULL))) return 7;
	return 0;
}

static int wasapi(void)
{
	IAudioClient *client;
	IAudioRenderClient *render;
	WAVEFORMATEX *format;
	UINT32 size, padding;
	const int failed = open_client(eRender, &client, &format);
	if (failed) return failed;
	if (FAILED(IAudioClient_GetService(client, &IID_IAudioRenderClient, (void **)&render))) return 8;
	if (FAILED(IAudioClient_GetBufferSize(client, &size)) || FAILED(IAudioClient_Start(client))) return 9;
	tone wave = tone_of(440, (float)format->nSamplesPerSec);
	for (DWORD left = format->nSamplesPerSec, spins = 0; left; spins++) {
		BYTE *data;
		if (spins > 2000 || FAILED(IAudioClient_GetCurrentPadding(client, &padding))) return 10;
		const UINT32 frames = size - padding < left ? size - padding : left;
		if (!frames) {
			Sleep(5);
			continue;
		}
		if (FAILED(IAudioRenderClient_GetBuffer(render, frames, &data))) return 11;
		if (float_format(format))
			for (UINT32 frame = 0; frame < frames; frame++) {
				const float value = next(&wave);
				for (WORD channel = 0; channel < format->nChannels; channel++) ((float *)data)[frame * format->nChannels + channel] = value;
			}
		else
			fill16((short *)data, frames, format->nChannels, &wave);
		if (FAILED(IAudioRenderClient_ReleaseBuffer(render, frames, 0))) return 12;
		left -= frames;
	}
	for (int spins = 0; spins < 400 && SUCCEEDED(IAudioClient_GetCurrentPadding(client, &padding)) && padding; spins++) Sleep(5);
	if (padding) return 13;
	Sleep(300);
	return FAILED(IAudioClient_Stop(client)) ? 14 : 0;
}

static short samples[48000];

static int waveout(void)
{
	const WAVEFORMATEX format = pcm(22050, 1, 16);
	HWAVEOUT device;
	WAVEHDR header = {0};
	tone wave = tone_of(660, 22050);
	fill16(samples, 22050, 1, &wave);
	header.lpData = (LPSTR)samples;
	header.dwBufferLength = 22050 * 2;
	if (waveOutOpen(&device, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL)) return 20;
	if (waveOutPrepareHeader(device, &header, sizeof header) || waveOutWrite(device, &header, sizeof header)) return 21;
	for (int spins = 0; !(header.dwFlags & WHDR_DONE); spins++) {
		if (spins > 1000) return 22;
		Sleep(5);
	}
	Sleep(300);
	return waveOutUnprepareHeader(device, &header, sizeof header) || waveOutClose(device) ? 23 : 0;
}

/* One second of a mono tone in a buffer of its own rate, panned hard when asked. */
static IDirectSoundBuffer *sound_buffer(IDirectSound8 *sound, DWORD rate, float frequency, LONG pan)
{
	WAVEFORMATEX format = pcm(rate, 1, 16);
	DSBUFFERDESC description = {sizeof description, DSBCAPS_GLOBALFOCUS | DSBCAPS_GETCURRENTPOSITION2 | DSBCAPS_CTRLPAN, rate * 2, 0, &format};
	IDirectSoundBuffer *buffer;
	void *first, *second;
	DWORD first_bytes, second_bytes;
	tone wave = tone_of(frequency, (float)rate);
	if (FAILED(IDirectSound8_CreateSoundBuffer(sound, &description, &buffer, NULL))) return NULL;
	if (FAILED(IDirectSoundBuffer_Lock(buffer, 0, rate * 2, &first, &first_bytes, &second, &second_bytes, 0)) || first_bytes != rate * 2)
		return NULL;
	fill16(first, rate, 1, &wave);
	if (FAILED(IDirectSoundBuffer_Unlock(buffer, first, first_bytes, second, second_bytes))) return NULL;
	return FAILED(IDirectSoundBuffer_SetPan(buffer, pan)) ? NULL : buffer;
}

static int dsound(BOOL mix)
{
	IDirectSound8 *sound;
	IDirectSoundBuffer *buffers[2] = {NULL, NULL};
	if (FAILED(DirectSoundCreate8(NULL, &sound, NULL))) return 30;
	if (FAILED(IDirectSound8_SetCooperativeLevel(sound, GetDesktopWindow(), DSSCL_PRIORITY))) return 31;
	buffers[0] = mix ? sound_buffer(sound, 44100, 1000, DSBPAN_LEFT) : sound_buffer(sound, 44100, 880, DSBPAN_CENTER);
	if (mix) buffers[1] = sound_buffer(sound, 22050, 1500, DSBPAN_RIGHT);
	if (!buffers[0] || (mix && !buffers[1])) return 32;
	for (int index = 0; index < 2; index++)
		if (buffers[index] && FAILED(IDirectSoundBuffer_Play(buffers[index], 0, 0, 0))) return 33;
	for (int spins = 0;; spins++) {
		DWORD status = 0, playing = 0;
		for (int index = 0; index < 2; index++)
			if (buffers[index] && SUCCEEDED(IDirectSoundBuffer_GetStatus(buffers[index], &status)) && (status & DSBSTATUS_PLAYING)) playing = 1;
		if (!playing) break;
		if (spins > 1000) return 34;
		Sleep(5);
	}
	Sleep(300);
	return 0;
}

/* Plays a buffer (with its packet table, for xWMA) through one XAudio2 2.9 source voice onto a stereo mastering voice at 48000 Hz, after `setup` has had its say over the
 * voice, then waits for its end and `tail` milliseconds more; `watch` sees the voice every 5 ms while it plays, and once at the end. */
typedef int (*voice_step)(IXAudio2SourceVoice *source, HMODULE library);
typedef int (*voice_watch)(IXAudio2SourceVoice *source, BOOL ended);
static int xaudio2_play(const WAVEFORMATEX *format, const void *data, UINT32 bytes, const XAUDIO2_BUFFER_WMA *wma, voice_step setup,
	voice_watch watch, DWORD tail)
{
	HMODULE library = LoadLibraryW(L"xaudio2_9.dll");
	HRESULT (WINAPI *create)(IXAudio2 **, UINT32, XAUDIO2_PROCESSOR) = library ? (void *)GetProcAddress(library, "XAudio2Create") : NULL;
	IXAudio2 *engine;
	IXAudio2MasteringVoice *master;
	IXAudio2SourceVoice *source;
	int failed;
	if (!create || FAILED(create(&engine, 0, XAUDIO2_DEFAULT_PROCESSOR))) return 80;
	if (FAILED(IXAudio2_CreateMasteringVoice(engine, &master, 2, 48000, 0, NULL, NULL, AudioCategory_GameEffects))) return 81;
	if (FAILED(IXAudio2_CreateSourceVoice(engine, &source, format, 0, 2.0f, NULL, NULL, NULL))) return 82;
	if (setup && (failed = setup(source, library))) return failed;
	const XAUDIO2_BUFFER buffer = {XAUDIO2_END_OF_STREAM, bytes, data, 0, 0, 0, 0, 0, NULL};
	if (FAILED(IXAudio2SourceVoice_SubmitSourceBuffer(source, &buffer, wma)) || FAILED(IXAudio2SourceVoice_Start(source, 0, 0))) return 83;
	for (int spins = 0;; spins++) {
		XAUDIO2_VOICE_STATE state;
		IXAudio2SourceVoice_GetState(source, &state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
		if (!state.BuffersQueued) break;
		if (spins > 1000) return 84;
		if (watch) watch(source, FALSE);
		Sleep(5);
	}
	Sleep(tail);
	if (watch && (failed = watch(source, TRUE))) return failed;
	IXAudio2SourceVoice_DestroyVoice(source);
	IXAudio2MasteringVoice_DestroyVoice(master);
	IXAudio2_Release(engine);
	return 0;
}

static short frames[44100 * 2];

/* One second of 16-bit stereo at 44100 Hz, `left` Hz on the left and `right` Hz on the right. */
static WAVEFORMATEX stereo_tones(float left, float right)
{
	tone first = tone_of(left, 44100), second = tone_of(right, 44100);
	for (int index = 0; index < 44100; index++) {
		frames[index * 2] = (short)(next(&first) * 32767.0f);
		frames[index * 2 + 1] = (short)(next(&second) * 32767.0f);
	}
	return pcm(44100, 2, 16);
}

/* XAudio2 2.9: one source voice of 1200 Hz on the left and 1800 Hz on the right, ended by its last buffer. */
static int xaudio2(void)
{
	const WAVEFORMATEX format = stereo_tones(1200, 1800);
	return xaudio2_play(&format, frames, sizeof frames, NULL, NULL, NULL, 300);
}

/* MS ADPCM, as XAudio2 takes it: mono blocks of 512 frames, each 262 bytes with its header, with the standard seven coefficient pairs. */
#pragma pack(push, 1)
static struct {
	WAVEFORMATEX format;
	WORD frames_per_block, coefficient_count;
	short coefficients[7][2];
} adpcm_format = {{WAVE_FORMAT_ADPCM, 1, 44100, 44100 * 262 / 512, 262, 4, 32}, 512, 7,
	{{256, 0}, {512, -256}, {0, 0}, {192, 64}, {240, 0}, {460, -208}, {392, -232}}};
#pragma pack(pop)
static BYTE adpcm_blocks[87 * 262];

/* Each block predicts with the second pair from its last two samples and keeps the nibble nearest to what is left. */
static void adpcm_encode(const short *samples, int count)
{
	static const int adapt[16] = {230, 230, 230, 230, 307, 409, 512, 614, 768, 614, 512, 409, 307, 230, 230, 230};
	int delta = 16;
	for (int block = 0; block * 512 < count; block++) {
		const short *in = samples + block * 512;
		BYTE *out = adpcm_blocks + block * 262;
		int older = in[0], newer = in[1];
		out[0] = 1, out[1] = (BYTE)delta, out[2] = (BYTE)(delta >> 8);
		out[3] = (BYTE)newer, out[4] = (BYTE)(newer >> 8), out[5] = (BYTE)older, out[6] = (BYTE)(older >> 8);
		for (int index = 2; index < 512; index++) {
			const int wanted = block * 512 + index < count ? in[index] : 0, guess = (newer * 512 - older * 256) / 256;
			int nibble = (wanted - guess + (wanted >= guess ? delta / 2 : -delta / 2)) / delta;
			nibble = nibble < -8 ? -8 : nibble > 7 ? 7 : nibble;
			int value = guess + nibble * delta;
			value = value < -32768 ? -32768 : value > 32767 ? 32767 : value;
			out[7 + (index - 2) / 2] |= (BYTE)((nibble & 15) << (index & 1 ? 0 : 4));
			delta = adapt[nibble & 15] * delta / 256;
			delta = delta < 16 ? 16 : delta;
			older = newer, newer = value;
		}
	}
}

/* XAudio2 2.9: a second of 1200 Hz in MS ADPCM. */
static int xaudio2_adpcm(void)
{
	tone wave = tone_of(1200, 44100);
	fill16(frames, 44100, 1, &wave);
	adpcm_encode(frames, 44100);
	return xaudio2_play(&adpcm_format.format, adpcm_blocks, sizeof adpcm_blocks, NULL, NULL, NULL, 300);
}

/* Pans the voice by X3DAudio, for an emitter a metre to the right of a listener facing ahead. */
static int place_right(IXAudio2SourceVoice *source, HMODULE library)
{
	HRESULT (__cdecl *initialize)(UINT32, float, X3DAUDIO_HANDLE) = (void *)GetProcAddress(library, "X3DAudioInitialize");
	void (__cdecl *calculate)(const X3DAUDIO_HANDLE, const X3DAUDIO_LISTENER *, const X3DAUDIO_EMITTER *, UINT32, X3DAUDIO_DSP_SETTINGS *) =
		(void *)GetProcAddress(library, "X3DAudioCalculate");
	X3DAUDIO_HANDLE handle;
	float matrix[2];
	const X3DAUDIO_LISTENER listener = {{0, 0, 1}, {0, 1, 0}, {0, 0, 0}, {0, 0, 0}, NULL};
	X3DAUDIO_EMITTER emitter = {NULL, {0, 0, 1}, {0, 1, 0}, {1, 0, 0}, {0, 0, 0}, 0, 0, 1};
	emitter.CurveDistanceScaler = emitter.DopplerScaler = 1;
	X3DAUDIO_DSP_SETTINGS settings = {matrix, NULL, 1, 2};
	if (!initialize || !calculate || FAILED(initialize(SPEAKER_STEREO, X3DAUDIO_SPEED_OF_SOUND, handle))) return 85;
	calculate(handle, &listener, &emitter, X3DAUDIO_CALCULATE_MATRIX, &settings);
	return FAILED(IXAudio2SourceVoice_SetOutputMatrix(source, NULL, 1, 2, matrix, XAUDIO2_COMMIT_NOW)) ? 86 : 0;
}

/* XAudio2 2.9 with X3DAudio: a mono voice of 1000 Hz a metre to the right of the listener, so on the right speaker alone. */
static int x3daudio(void)
{
	tone wave = tone_of(1000, 44100);
	fill16(frames, 44100, 1, &wave);
	const WAVEFORMATEX format = pcm(44100, 1, 16);
	return xaudio2_play(&format, frames, 44100 * 2, NULL, place_right, NULL, 300);
}

/* Puts these effects on the voice, each keeping its two channels, and lets the chain hold them. */
static int chain_effects(IXAudio2SourceVoice *source, IUnknown **effects, UINT32 count)
{
	XAUDIO2_EFFECT_DESCRIPTOR descriptors[2];
	for (UINT32 index = 0; index < count; index++)
		descriptors[index] = (XAUDIO2_EFFECT_DESCRIPTOR){effects[index], TRUE, 2};
	const XAUDIO2_EFFECT_CHAIN chain = {count, descriptors};
	const HRESULT result = IXAudio2SourceVoice_SetEffectChain(source, &chain);
	for (UINT32 index = 0; index < count; index++)
		IUnknown_Release(effects[index]);
	return FAILED(result) ? 87 : 0;
}

/* An equaliser that halves 1500 Hz, then a volume meter. */
static int equalise(IXAudio2SourceVoice *source, HMODULE library)
{
	HRESULT (__cdecl *create_fx)(REFCLSID, IUnknown **, const void *, UINT32) = (void *)GetProcAddress(library, "CreateFX");
	HRESULT (WINAPI *create_meter)(IUnknown **) = (void *)GetProcAddress(library, "CreateAudioVolumeMeter");
	IUnknown *effects[2];
	const eq_parameters bands = {{1500, 800, 2000, 10000}, {0.5f, 1, 1, 1}, {1, 1, 1, 1}};
	if (!create_fx || !create_meter || FAILED(create_fx(&clsid_eq, &effects[0], NULL, 0)) || FAILED(create_meter(&effects[1]))) return 85;
	const int failed = chain_effects(source, effects, 2);
	return failed ? failed : FAILED(IXAudio2SourceVoice_SetEffectParameters(source, 0, &bands, sizeof bands, XAUDIO2_COMMIT_NOW)) ? 86 : 0;
}

/* The loudest peak the meter saw on the left, which the equaliser must have halved from the tone's half of full scale. */
static int metered(IXAudio2SourceVoice *source, BOOL ended)
{
	static float loudest;
	float peaks[2], rms[2];
	levels read = {peaks, rms, 2};
	if (ended) return loudest > 0.2f && loudest < 0.3f ? 0 : 88;
	if (SUCCEEDED(IXAudio2SourceVoice_GetEffectParameters(source, 1, &read, sizeof read)) && peaks[0] > loudest) loudest = peaks[0];
	return 0;
}

/* XAudio2 2.9 with an XAPO chain: 1500 Hz on both channels through CreateFX's equaliser and CreateAudioVolumeMeter. */
static int xaudio2_fx(void)
{
	const WAVEFORMATEX format = stereo_tones(1500, 1500);
	return xaudio2_play(&format, frames, sizeof frames, NULL, equalise, metered, 300);
}

/* CreateAudioReverb with its defaults, all wet, which rings on for a while after the voice ends. */
static int reverberate(IXAudio2SourceVoice *source, HMODULE library)
{
	HRESULT (WINAPI *create_reverb)(IUnknown **) = (void *)GetProcAddress(library, "CreateAudioReverb");
	IUnknown *reverb;
	return !create_reverb || FAILED(create_reverb(&reverb)) ? 85 : chain_effects(source, &reverb, 1);
}

/* XAudio2 2.9 with its reverb: 900 Hz on both channels. */
static int xaudio2_reverb(void)
{
	const WAVEFORMATEX format = stereo_tones(900, 900);
	return xaudio2_play(&format, frames, sizeof frames, NULL, reverberate, NULL, 2500);
}

/* XAudio2 2.9: the xWMA packets of a second of 1000 Hz in the file `path`, 22 packets of WMA version 2 of 278 bytes at 48 kb/s, each
 * decoding to 2048 samples; the encoder's codec data follows the format. */
static int xwma(const WCHAR *path)
{
	static BYTE packets[22 * 278];
	static UINT32 decoded[22];
	static const struct {
		WAVEFORMATEX format;
		BYTE codec[10];
	} __attribute__((packed)) format = {{WAVE_FORMAT_WMAUDIO2, 1, 44100, 6000, 278, 16, 10}, {0, 0, 0, 0, 1, 0, 0, 0, 0, 0}};
	HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	DWORD read = 0;
	if (file == INVALID_HANDLE_VALUE || !ReadFile(file, packets, sizeof packets, &read, NULL) || read != sizeof packets) return 89;
	CloseHandle(file);
	for (int index = 0; index < 22; index++)
		decoded[index] = (index + 1) * 2048 * 2;
	const XAUDIO2_BUFFER_WMA table = {decoded, 22};
	return xaudio2_play(&format.format, packets, sizeof packets, &table, NULL, NULL, 300);
}

static int playsound(void)
{
	/* A WAVE file in memory: 8-bit mono at 11025 Hz. */
	static BYTE file[44 + 11025];
	const DWORD rate = 11025, riff[11] = {0x46464952, 36 + rate, 0x45564157, 0x20746d66, 16, 0x00010001, rate, rate, 0x00080001, 0x61746164, rate};
	tone wave = tone_of(550, (float)rate);
	for (int index = 0; index < 44; index++) file[index] = ((const BYTE *)riff)[index];
	for (DWORD index = 0; index < rate; index++) file[44 + index] = (BYTE)(128 + (int)(next(&wave) * 127.0f));
	if (!PlaySoundW((LPCWSTR)file, NULL, SND_MEMORY | SND_SYNC | SND_NODEFAULT)) return 40;
	Sleep(300);
	return 0;
}

static int capture_wasapi(const WCHAR *path)
{
	IAudioClient *client;
	IAudioCaptureClient *capture;
	WAVEFORMATEX *format;
	DWORD bytes = 0;
	const int failed = open_client(eCapture, &client, &format);
	if (failed) return 50 + failed;
	if (FAILED(IAudioClient_GetService(client, &IID_IAudioCaptureClient, (void **)&capture)) || FAILED(IAudioClient_Start(client))) return 58;
	const DWORD wanted = format->nSamplesPerSec * format->nBlockAlign;
	if (wanted > sizeof recorded) return 59;
	for (int spins = 0; bytes < wanted; spins++) {
		BYTE *data;
		UINT32 frames = 0;
		DWORD flags;
		if (spins > 1000) return 60;
		if (FAILED(IAudioCaptureClient_GetNextPacketSize(capture, &frames)) || !frames) {
			Sleep(5);
			continue;
		}
		if (FAILED(IAudioCaptureClient_GetBuffer(capture, &data, &frames, &flags, NULL, NULL))) return 61;
		DWORD size = frames * format->nBlockAlign;
		if (size > wanted - bytes) size = wanted - bytes;
		for (DWORD index = 0; index < size; index++) recorded[bytes + index] = (flags & AUDCLNT_BUFFERFLAGS_SILENT) ? 0 : data[index];
		bytes += size;
		if (FAILED(IAudioCaptureClient_ReleaseBuffer(capture, frames))) return 62;
	}
	IAudioClient_Stop(client);
	return save(path, format, float_format(format), bytes);
}

static int capture_wavein(const WCHAR *path)
{
	const WAVEFORMATEX format = pcm(16000, 1, 16);
	HWAVEIN device;
	WAVEHDR header = {0};
	header.lpData = (LPSTR)recorded;
	header.dwBufferLength = 16000 * 2;
	if (waveInOpen(&device, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL)) return 70;
	if (waveInPrepareHeader(device, &header, sizeof header) || waveInAddBuffer(device, &header, sizeof header) || waveInStart(device)) return 71;
	for (int spins = 0; !(header.dwFlags & WHDR_DONE); spins++) {
		if (spins > 1000) return 72;
		Sleep(5);
	}
	waveInStop(device);
	return save(path, &format, FALSE, header.dwBytesRecorded);
}

static int capture_dsound(const WCHAR *path)
{
	WAVEFORMATEX format = pcm(22050, 1, 16);
	DSCBUFFERDESC description = {sizeof description, 0, 22050 * 2, 0, &format, 0, NULL};
	IDirectSoundCapture8 *device;
	IDirectSoundCaptureBuffer *buffer;
	void *first, *second;
	DWORD first_bytes, second_bytes, status = 0;
	if (FAILED(DirectSoundCaptureCreate8(NULL, &device, NULL))) return 80;
	if (FAILED(IDirectSoundCapture_CreateCaptureBuffer(device, &description, &buffer, NULL))) return 81;
	if (FAILED(IDirectSoundCaptureBuffer_Start(buffer, 0))) return 82;
	for (int spins = 0; SUCCEEDED(IDirectSoundCaptureBuffer_GetStatus(buffer, &status)) && (status & DSCBSTATUS_CAPTURING); spins++) {
		if (spins > 1000) return 83;
		Sleep(5);
	}
	if (FAILED(IDirectSoundCaptureBuffer_Lock(buffer, 0, 22050 * 2, &first, &first_bytes, &second, &second_bytes, 0))) return 84;
	for (DWORD index = 0; index < first_bytes; index++) recorded[index] = ((const BYTE *)first)[index];
	return save(path, &format, FALSE, first_bytes);
}

/* The argument that starts with `word`, or NULL; *rest is what follows it. */
static BOOL argument(const WCHAR *line, const WCHAR *word, const WCHAR **rest)
{
	for (; *line; line++) {
		if (line[-1] != L' ') continue;
		const WCHAR *at = line, *want = word;
		while (*want && *at == *want) at++, want++;
		if (*want || (*at && *at != L' ')) continue;
		while (*at == L' ') at++;
		*rest = at;
		return TRUE;
	}
	return FALSE;
}

int raven_entry(void)
{
	const WCHAR *line = GetCommandLineW() + 1, *rest;
	if (argument(line, L"wasapi", &rest)) return wasapi();
	if (argument(line, L"waveout", &rest)) return waveout();
	if (argument(line, L"dsound", &rest)) return dsound(FALSE);
	if (argument(line, L"mix", &rest)) return dsound(TRUE);
	if (argument(line, L"playsound", &rest)) return playsound();
	if (argument(line, L"xaudio2", &rest)) return xaudio2();
	if (argument(line, L"xaudio2-adpcm", &rest)) return xaudio2_adpcm();
	if (argument(line, L"x3daudio", &rest)) return x3daudio();
	if (argument(line, L"xaudio2-fx", &rest)) return xaudio2_fx();
	if (argument(line, L"xaudio2-reverb", &rest)) return xaudio2_reverb();
	if (argument(line, L"xwma", &rest)) return xwma(rest);
	if (argument(line, L"cap-wasapi", &rest)) return capture_wasapi(rest);
	if (argument(line, L"cap-wavein", &rest)) return capture_wavein(rest);
	if (argument(line, L"cap-dsound", &rest)) return capture_dsound(rest);
	return 99;
}
