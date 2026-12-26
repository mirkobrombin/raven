// CreateFX in xaudio2_9.dll: the equaliser, mastering limiter, reverb and echo of xapofx.h by their classes, each with the defaults
// xapofx.h gives, invalid parameters left aside, the echo's initial data bounding its delay, and no class it does not know. The exit code
// names the first check that failed.
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <xapo.h>
#include "xaudio2fx_types.h"

static const GUID iid_parameters = {0x26d95c66, 0x80f2, 0x499a, {0xad, 0x54, 0x5a, 0xe7, 0xf0, 0x1c, 0x6d, 0x98}};
static HRESULT (__cdecl *create_fx)(REFCLSID, IUnknown **, const void *, UINT32);

// The effect of a class, its parameters' interface and what they read.
static IXAPOParameters *make(const GUID *clsid, const void *initial, UINT32 size, void *read, UINT32 read_size)
{
	IUnknown *made = NULL;
	IXAPOParameters *parameters = NULL;
	if (create_fx(clsid, &made, initial, size) != S_OK || !made)
		return NULL;
	IUnknown_QueryInterface(made, &iid_parameters, (void **)&parameters);
	IUnknown_Release(made);
	if (parameters)
		IXAPOParameters_GetParameters(parameters, read, read_size);
	return parameters;
}

int raven_entry(void)
{
	HMODULE library = LoadLibraryW(L"xaudio2_9.dll");
	create_fx = library ? (void *)GetProcAddress(library, "CreateFX") : NULL;
	IUnknown *unknown = NULL;
	if (!create_fx)
		return 1;
	eq_parameters eq = {0};
	IXAPOParameters *equaliser = make(&clsid_eq, NULL, 0, &eq, sizeof eq);
	if (!equaliser || eq.centre[0] != 100 || eq.centre[1] != 800 || eq.centre[2] != 2000 || eq.centre[3] != 10000 || eq.gain[2] != 1 ||
		eq.bandwidth[3] != 1)
		return 2;
	eq.gain[0] = 100;
	IXAPOParameters_SetParameters(equaliser, &eq, sizeof eq);
	IXAPOParameters_GetParameters(equaliser, &eq, sizeof eq);
	if (eq.gain[0] != 1)
		return 3;
	limiter_parameters limiter = {0};
	IXAPOParameters *limiting = make(&clsid_limiter, NULL, 0, &limiter, sizeof limiter);
	if (!limiting || limiter.release != 6 || limiter.loudness != 1000)
		return 4;
	fx_reverb_parameters reverb = {0};
	IXAPOParameters *reverbing = make(&clsid_fx_reverb, NULL, 0, &reverb, sizeof reverb);
	if (!reverbing || reverb.diffusion != 0.9f || reverb.room_size != 0.6f)
		return 5;
	echo_parameters echo = {0};
	const echo_initial short_echo = {100};
	IXAPOParameters *echoing = make(&clsid_echo, &short_echo, sizeof short_echo, &echo, sizeof echo);
	if (!echoing || echo.wet_dry_mix != 0.5f || echo.feedback != 0.5f || echo.delay != 100)
		return 6;
	// The echo's delay stays within the maximum its initial data gave.
	echo.delay = 200;
	IXAPOParameters_SetParameters(echoing, &echo, sizeof echo);
	IXAPOParameters_GetParameters(echoing, &echo, sizeof echo);
	if (echo.delay != 100)
		return 7;
	if (SUCCEEDED(create_fx(&iid_parameters, &unknown, NULL, 0)) || unknown)
		return 8;
	IXAPOParameters_Release(equaliser);
	IXAPOParameters_Release(limiting);
	IXAPOParameters_Release(reverbing);
	return IXAPOParameters_Release(echoing) ? 9 : 0;
}
