// XAudio2 2.9 effect chains of the program's own XAPOs. A stereo source voice runs a gain the program sets through its parameters, done in
// place, then a downmix to mono, which becomes the voice's output; a mono submix voice runs a probe that keeps what reaches it. The voice
// locks each effect for its formats, passes it whether it is enabled, gives back its parameters, refuses a chain that would change its
// output channels, and lets the effects go with it. The exit code names the first check that failed.
#include "test_xapo.h"
#include <xaudio2.h>

static effect gain = {{&xapo_table}, {&parameters_table}, 1, XAPO_FLAG_CHANNELS_MUST_MATCH | XAPO_FLAG_INPLACE_SUPPORTED, 0, 0, 0, 0, 0, 1};
static effect downmix = {{&xapo_table}, {&parameters_table}, 1, 0};
static effect probe = {{&xapo_table}, {&parameters_table}, 1, 0};

static float samples[4800 * 2];

// Waits for the probe to see this much once two passes have reached it since the wait began, so that a whole pass ran after the change.
static BOOL probe_sees(float wanted)
{
	const LONG start = probe.frames;
	for (int tries = 0; tries < 400; ++tries) {
		Sleep(10);
		if (probe.frames > start + 960 && probe.seen > wanted - 0.001f && probe.seen < wanted + 0.001f)
			return TRUE;
	}
	return FALSE;
}

int raven_entry(void)
{
	HMODULE library = LoadLibraryW(L"xaudio2_9.dll");
	HRESULT (WINAPI *create)(IXAudio2 **, UINT32, XAUDIO2_PROCESSOR) = library ? (void *)GetProcAddress(library, "XAudio2Create") : NULL;
	IXAudio2 *engine = NULL;
	IXAudio2MasteringVoice *master = NULL;
	IXAudio2SubmixVoice *submix = NULL;
	IXAudio2SourceVoice *source = NULL;
	if (!create || create(&engine, 0, XAUDIO2_DEFAULT_PROCESSOR) != S_OK ||
		IXAudio2_CreateMasteringVoice(engine, &master, 2, 48000, 0, NULL, NULL, AudioCategory_GameEffects) != S_OK)
		return 1;
	XAUDIO2_EFFECT_DESCRIPTOR probing = {(IUnknown *)&probe.IXAPO_iface, TRUE, 1};
	const XAUDIO2_EFFECT_CHAIN probe_chain = {1, &probing};
	if (IXAudio2_CreateSubmixVoice(engine, &submix, 1, 48000, 0, 0, NULL, &probe_chain) != S_OK || probe.refs != 2 ||
		probe.locked_in != 1 || probe.locked_out != 1 || probe.locked_rate != 48000)
		return 2;
	XAUDIO2_EFFECT_DESCRIPTOR chain[2] = {{(IUnknown *)&gain.IXAPO_iface, TRUE, 2}, {(IUnknown *)&downmix.IXAPO_iface, TRUE, 1}};
	const XAUDIO2_EFFECT_CHAIN source_chain = {2, chain};
	XAUDIO2_SEND_DESCRIPTOR to_submix = {0, (IXAudio2Voice *)submix};
	const XAUDIO2_VOICE_SENDS sends = {1, &to_submix};
	const WAVEFORMATEX format = {WAVE_FORMAT_IEEE_FLOAT, 2, 48000, 48000 * 8, 8, 32, 0};
	if (IXAudio2_CreateSourceVoice(engine, &source, &format, 0, 2.0f, NULL, &sends, &source_chain) != S_OK || gain.locked_in != 2 ||
		gain.locked_out != 2 || downmix.locked_in != 2 || downmix.locked_out != 1)
		return 3;
	XAUDIO2_VOICE_DETAILS details = {0};
	IXAudio2SourceVoice_GetVoiceDetails(source, &details);
	float matrix[2] = {5, 5};
	IXAudio2SourceVoice_GetOutputMatrix(source, (IXAudio2Voice *)submix, 1, 1, matrix);
	if (details.InputChannels != 2 || matrix[0] != 1)
		return 4;
	for (int index = 0; index < 4800 * 2; ++index)
		samples[index] = 0.25f;
	XAUDIO2_BUFFER buffer = {0, sizeof samples, (const BYTE *)samples, 0, 0, 0, 0, XAUDIO2_LOOP_INFINITE, NULL};
	const float twice = 2;
	if (IXAudio2SourceVoice_SubmitSourceBuffer(source, &buffer, NULL) != S_OK || IXAudio2SourceVoice_Start(source, 0, XAUDIO2_COMMIT_NOW) ||
		!probe_sees(0.25f))
		return 5;
	float read = 0;
	if (IXAudio2SourceVoice_SetEffectParameters(source, 0, &twice, sizeof twice, XAUDIO2_COMMIT_NOW) != S_OK || !probe_sees(0.5f) ||
		IXAudio2SourceVoice_GetEffectParameters(source, 0, &read, sizeof read) != S_OK || read != 2)
		return 6;
	BOOL enabled = FALSE;
	IXAudio2SourceVoice_GetEffectState(source, 0, &enabled);
	if (!enabled || IXAudio2SourceVoice_DisableEffect(source, 0, XAUDIO2_COMMIT_NOW) != S_OK || !probe_sees(0.25f) || !gain.disabled_passes)
		return 7;
	IXAudio2SourceVoice_GetEffectState(source, 0, &enabled);
	if (enabled || IXAudio2SourceVoice_EnableEffect(source, 0, XAUDIO2_COMMIT_NOW) != S_OK || !probe_sees(0.5f))
		return 8;
	// A chain of the gain alone would leave the voice with two output channels where it has one.
	const XAUDIO2_EFFECT_CHAIN gain_alone = {1, chain};
	if (IXAudio2SourceVoice_SetEffectChain(source, &gain_alone) == S_OK ||
		SUCCEEDED(IXAudio2SourceVoice_EnableEffect(source, 2, XAUDIO2_COMMIT_NOW)) ||
		SUCCEEDED(IXAudio2SourceVoice_GetEffectParameters(source, 1, &read, sizeof read)))
		return 9;
	IXAudio2SourceVoice_DestroyVoice(source);
	IXAudio2SubmixVoice_DestroyVoice(submix);
	if (gain.refs != 1 || downmix.refs != 1 || probe.refs != 1 || !gain.unlocks || !downmix.unlocks || !probe.unlocks)
		return 10;
	IXAudio2MasteringVoice_DestroyVoice(master);
	return IXAudio2_Release(engine) ? 11 : 0;
}
