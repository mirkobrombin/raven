// X3DAudio in xaudio2_9.dll: X3DAudioInitialize for a speaker layout, then X3DAudioCalculate for a mono emitter around a listener at the
// origin facing +z: its matrix pans it between the speakers it lies between at constant power and scales it by distance, its delay
// reaches the far ear first on two speakers, its Doppler factor follows its speed towards the listener, and a volume curve replaces
// the inverse distance law. The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <x3daudio.h>

typedef HRESULT (__cdecl *initialize_function)(UINT32, float, X3DAUDIO_HANDLE);
typedef void (__cdecl *calculate_function)(const X3DAUDIO_HANDLE, const X3DAUDIO_LISTENER *, const X3DAUDIO_EMITTER *, UINT32,
	X3DAUDIO_DSP_SETTINGS *);

static calculate_function calculate;
static float matrix[6], delays[2];

static BOOL close_to(float value, float wanted) { return value > wanted - 0.002f && value < wanted + 0.002f; }

// The settings for an emitter at (x, 0, z) moving at speed along x, onto so many speakers.
static X3DAUDIO_DSP_SETTINGS place(const BYTE *instance, float x, float z, float speed, UINT32 speakers, X3DAUDIO_DISTANCE_CURVE *curve)
{
	const X3DAUDIO_LISTENER listener = {{0, 0, 1}, {0, 1, 0}, {0, 0, 0}, {0, 0, 0}, NULL};
	X3DAUDIO_EMITTER emitter = {NULL, {0, 0, 1}, {0, 1, 0}, {x, 0, z}, {speed, 0, 0}, 0, 0, 1, 0, NULL, curve};
	emitter.CurveDistanceScaler = curve ? 20 : 1;
	emitter.DopplerScaler = 1;
	X3DAUDIO_DSP_SETTINGS settings = {matrix, delays, 1, speakers};
	calculate(instance, &listener, &emitter, X3DAUDIO_CALCULATE_MATRIX | X3DAUDIO_CALCULATE_DELAY | X3DAUDIO_CALCULATE_DOPPLER |
		X3DAUDIO_CALCULATE_EMITTER_ANGLE, &settings);
	return settings;
}

int raven_entry(void)
{
	HMODULE library = LoadLibraryW(L"xaudio2_9.dll");
	initialize_function initialize = library ? (void *)GetProcAddress(library, "X3DAudioInitialize") : NULL;
	calculate = library ? (void *)GetProcAddress(library, "X3DAudioCalculate") : NULL;
	X3DAUDIO_HANDLE stereo, surround;
	if (!initialize || !calculate)
		return 1;
	if (initialize(SPEAKER_STEREO, X3DAUDIO_SPEED_OF_SOUND, stereo) != S_OK || initialize(SPEAKER_5POINT1, 343.5f, surround) != S_OK ||
		SUCCEEDED(initialize(0, 343.5f, stereo)) || SUCCEEDED(initialize(SPEAKER_STEREO, 0, stereo)))
		return 2;
	// Ten metres to the right: all on the right speaker at a tenth, the left ear later, the emitter seen from its side.
	X3DAUDIO_DSP_SETTINGS settings = place(stereo, 10, 0, 0, 2, NULL);
	if (!close_to(matrix[0], 0) || !close_to(matrix[1], 0.1f) || !close_to(settings.EmitterToListenerDistance, 10) ||
		delays[0] <= delays[1] || !close_to(settings.EmitterToListenerAngle, 1.5707963f) || !close_to(settings.DopplerFactor, 1))
		return 3;
	// One metre ahead and ten behind: the same on both speakers, at constant power.
	place(stereo, 0, 1, 0, 2, NULL);
	if (!close_to(matrix[0], 0.7071f) || !close_to(matrix[1], 0.7071f))
		return 4;
	place(stereo, 0, -10, 0, 2, NULL);
	if (!close_to(matrix[0], 0.07071f) || !close_to(matrix[1], 0.07071f))
		return 5;
	// Moving towards the listener at 10 m/s raises the pitch by the speed of sound over what is left of it.
	settings = place(stereo, 10, 0, -10, 2, NULL);
	if (!close_to(settings.DopplerFactor, 343.5f / 333.5f))
		return 6;
	// Front left on 5.1 is its front left speaker alone; the centre speaker takes what is straight ahead.
	place(surround, -1, 1, 0, 6, NULL);
	if (!close_to(matrix[0], 0.7071f) || !close_to(matrix[1], 0) || !close_to(matrix[2], 0) || !close_to(matrix[3], 0))
		return 7;
	place(surround, 0, 2, 0, 6, NULL);
	if (!close_to(matrix[2], 0.5f) || !close_to(matrix[0], 0) || !close_to(matrix[1], 0))
		return 8;
	// A volume curve over distance scaled by twenty: half way along it, half the volume, split between the two speakers.
	X3DAUDIO_DISTANCE_CURVE_POINT points[2] = {{0, 1}, {1, 0}};
	X3DAUDIO_DISTANCE_CURVE curve = {points, 2};
	place(stereo, 0, 10, 0, 2, &curve);
	return close_to(matrix[0], 0.5f * 0.7071f) && close_to(matrix[1], 0.5f * 0.7071f) ? 0 : 9;
}
