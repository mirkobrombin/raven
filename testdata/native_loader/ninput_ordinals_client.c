// The two calls ninput.dll exports only by number that DirectManipulation imports: #2500 tells where inertia would leave a context, as
// a translation and a scale, and #2505 the velocity of its pointer over a span of time. A context that never moved stays where it is,
// at scale one, and a handle that is not a context is refused. The exit code names the first check that failed.
#define _WIN32_WINNT 0x0a00
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <interactioncontext.h>

typedef HRESULT (WINAPI *create_method)(HINTERACTIONCONTEXT *);
typedef HRESULT (WINAPI *destroy_method)(HINTERACTIONCONTEXT);
typedef HRESULT (WINAPI *end_method)(HINTERACTIONCONTEXT, float *, UINT_PTR, UINT_PTR, UINT_PTR);
typedef HRESULT (WINAPI *velocity_method)(HINTERACTIONCONTEXT, UINT32, UINT_PTR, UINT_PTR, UINT_PTR, float *);

int raven_entry(void)
{
	HMODULE ninput = LoadLibraryW(L"ninput.dll");
	create_method create = (create_method)GetProcAddress(ninput, "CreateInteractionContext");
	destroy_method destroy = (destroy_method)GetProcAddress(ninput, "DestroyInteractionContext");
	end_method end = (end_method)GetProcAddress(ninput, MAKEINTRESOURCEA(2500));
	velocity_method velocity = (velocity_method)GetProcAddress(ninput, MAKEINTRESOURCEA(2505));
	if (!create || !destroy || !end || !velocity)
		return 1;
	HINTERACTIONCONTEXT context = NULL;
	if (create(&context) != S_OK)
		return 2;
	float at[3] = {5, 5, 5};
	if (end(context, at, 0, 0, 0) != S_OK || at[0] != 0 || at[1] != 0 || at[2] != 1)
		return 3;
	float speed[2] = {5, 5};
	if (velocity(context, 1000, 0, 0, 0, speed) != S_OK || speed[0] != 0 || speed[1] != 0)
		return 4;
	if (end(context, NULL, 0, 0, 0) != E_POINTER || velocity(context, 1000, 0, 0, 0, NULL) != E_POINTER)
		return 5;
	destroy(context);
	if (end((HINTERACTIONCONTEXT)at, at, 0, 0, 0) != E_HANDLE)
		return 6;
	return 0;
}
