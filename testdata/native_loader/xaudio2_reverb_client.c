// XAudio2 2.9's reverb, CreateAudioReverb in xaudio2_9.dll: its default parameters, invalid ones left aside, the channels it takes (one
// or two) and gives (one, two or six), and its sound: a short burst through it rings on after the burst ends, and fully dry it gives the
// burst alone. A volume meter on the submix voice it sends to hears it. The exit code names the first check that failed.
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmreg.h>
#include <xaudio2.h>
#include "xaudio2fx_types.h"
#include <xapo.h>

static const GUID iid_parameters = {0x26d95c66, 0x80f2, 0x499a, {0xad, 0x54, 0x5a, 0xe7, 0xf0, 0x1c, 0x6d, 0x98}};
static float burst[2400];
static IXAudio2SubmixVoice *submix;

// The peak the submix voice's meter reads after the time given.
static float peak_after(DWORD milliseconds)
{
	float peaks[2] = {0}, rms[2];
	levels read = {peaks, rms, 2};
	Sleep(milliseconds);
	IXAudio2SubmixVoice_GetEffectParameters(submix, 0, &read, sizeof read);
	return peaks[0] > peaks[1] ? peaks[0] : peaks[1];
}

int raven_entry(void)
{
	HMODULE library = LoadLibraryW(L"xaudio2_9.dll");
	HRESULT (WINAPI *create)(IXAudio2 **, UINT32, XAUDIO2_PROCESSOR) = library ? (void *)GetProcAddress(library, "XAudio2Create") : NULL;
	HRESULT (WINAPI *create_reverb)(IUnknown **) = library ? (void *)GetProcAddress(library, "CreateAudioReverb") : NULL;
	HRESULT (WINAPI *create_meter)(IUnknown **) = library ? (void *)GetProcAddress(library, "CreateAudioVolumeMeter") : NULL;
	IXAudio2 *engine = NULL;
	IXAudio2MasteringVoice *master = NULL;
	IXAudio2SourceVoice *source = NULL, *refused = NULL;
	IUnknown *reverb = NULL, *meter = NULL;
	IXAPOParameters *parameters = NULL;
	if (!create || !create_reverb || !create_meter || create(&engine, 0, XAUDIO2_DEFAULT_PROCESSOR) != S_OK ||
		IXAudio2_CreateMasteringVoice(engine, &master, 2, 48000, 0, NULL, NULL, AudioCategory_GameEffects) != S_OK)
		return 1;
	reverb_parameters read = {0}, invalid;
	if (create_reverb(&reverb) != S_OK || create_meter(&meter) != S_OK ||
		IUnknown_QueryInterface(reverb, &iid_parameters, (void **)&parameters) != S_OK)
		return 2;
	IXAPOParameters_GetParameters(parameters, &read, sizeof read);
	if (read.wet_dry_mix != 100 || read.reflections_delay != 5 || read.matrix_left != 27 || read.room_filter_frequency != 5000 ||
		read.decay_time != 1 || read.density != 100 || read.room_size != 100 || read.disable_late_field)
		return 3;
	invalid = read;
	invalid.room_size = 0;
	IXAPOParameters_SetParameters(parameters, &invalid, sizeof invalid);
	IXAPOParameters_GetParameters(parameters, &read, sizeof read);
	if (read.room_size != 100)
		return 4;
	XAUDIO2_EFFECT_DESCRIPTOR metering = {meter, TRUE, 2}, reverbing = {reverb, TRUE, 6};
	const XAUDIO2_EFFECT_CHAIN meter_chain = {1, &metering}, reverb_chain = {1, &reverbing};
	const WAVEFORMATEX three = {WAVE_FORMAT_IEEE_FLOAT, 3, 48000, 48000 * 12, 12, 32, 0};
	const WAVEFORMATEX mono = {WAVE_FORMAT_IEEE_FLOAT, 1, 48000, 48000 * 4, 4, 32, 0};
	if (IXAudio2_CreateSourceVoice(engine, &refused, &three, 0, 2.0f, NULL, NULL, &reverb_chain) == S_OK ||
		IXAudio2_CreateSubmixVoice(engine, &submix, 2, 48000, 0, 0, NULL, &meter_chain) != S_OK)
		return 5;
	XAUDIO2_SEND_DESCRIPTOR to_submix = {0, (IXAudio2Voice *)submix};
	const XAUDIO2_VOICE_SENDS sends = {1, &to_submix};
	reverbing.OutputChannels = 2;
	if (IXAudio2_CreateSourceVoice(engine, &source, &mono, 0, 2.0f, NULL, &sends, &reverb_chain) != S_OK)
		return 6;
	for (int index = 0; index < 2400; ++index)
		burst[index] = index & 8 ? 0.5f : -0.5f;
	XAUDIO2_BUFFER buffer = {0, 2400 * 4, (const BYTE *)burst, 0, 0, 0, 0, 0, NULL};
	if (IXAudio2SourceVoice_SubmitSourceBuffer(source, &buffer, NULL) != S_OK || IXAudio2SourceVoice_Start(source, 0, XAUDIO2_COMMIT_NOW))
		return 7;
	// The burst lasts 50 ms; 150 ms after it the room still rings, and in one and a half seconds more, past its decay time, it has died away.
	const float ringing = peak_after(200), later = peak_after(1500);
	if (ringing < 0.001f || later > ringing / 100)
		return 8;
	read.wet_dry_mix = 0;
	IXAPOParameters_SetParameters(parameters, &read, sizeof read);
	if (IXAudio2SourceVoice_SubmitSourceBuffer(source, &buffer, NULL) != S_OK || peak_after(30) < 0.49f || peak_after(200) > 0.0001f)
		return 9;
	IXAPOParameters_Release(parameters);
	IXAudio2SourceVoice_DestroyVoice(source);
	IXAudio2SubmixVoice_DestroyVoice(submix);
	if (IUnknown_Release(reverb) || IUnknown_Release(meter))
		return 10;
	IXAudio2MasteringVoice_DestroyVoice(master);
	return IXAudio2_Release(engine) ? 11 : 0;
}
