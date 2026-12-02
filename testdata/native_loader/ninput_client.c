// The interaction context of NInput, as the composition engine of the Windows App SDK feeds it the mouse: nothing is recognised
// until configured, a press and release in place is a tap (a double one when asked), the right button's is a secondary tap, a
// press moved past the drag distance is a manipulation with its translation, and positions come in the units asked for. The exit
// code names the first check that failed.
#define _WIN32_WINNT 0x0a00
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <interactioncontext.h>

typedef HRESULT (WINAPI *create_function)(HINTERACTIONCONTEXT *);
typedef HRESULT (WINAPI *context_function)(HINTERACTIONCONTEXT);
typedef HRESULT (WINAPI *register_function)(HINTERACTIONCONTEXT, INTERACTION_CONTEXT_OUTPUT_CALLBACK, void *);
typedef HRESULT (WINAPI *configure_function)(HINTERACTIONCONTEXT, UINT32, const INTERACTION_CONTEXT_CONFIGURATION *);
typedef HRESULT (WINAPI *read_configuration_function)(HINTERACTIONCONTEXT, UINT32, INTERACTION_CONTEXT_CONFIGURATION *);
typedef HRESULT (WINAPI *property_function)(HINTERACTIONCONTEXT, INTERACTION_CONTEXT_PROPERTY, UINT32);
typedef HRESULT (WINAPI *read_property_function)(HINTERACTIONCONTEXT, INTERACTION_CONTEXT_PROPERTY, UINT32 *);
typedef HRESULT (WINAPI *frames_function)(HINTERACTIONCONTEXT, UINT32, UINT32, const POINTER_INFO *);

static INTERACTION_CONTEXT_OUTPUT seen[16];
static UINT count;

static void CALLBACK on_output(void *data, const INTERACTION_CONTEXT_OUTPUT *output)
{
	if (data == &count && count < ARRAYSIZE(seen))
		seen[count++] = *output;
}

static frames_function frames;

static void send(HINTERACTIONCONTEXT context, UINT32 flags, UINT32 change, LONG x, LONG y)
{
	POINTER_INFO info = {0};
	info.pointerType = PT_MOUSE;
	info.pointerId = 1;
	info.pointerFlags = flags;
	info.ptPixelLocation.x = info.ptPixelLocationRaw.x = x;
	info.ptPixelLocation.y = info.ptPixelLocationRaw.y = y;
	info.ptHimetricLocation.x = x * 10;
	info.ptHimetricLocation.y = y * 10;
	info.dwTime = GetTickCount();
	info.ButtonChangeType = change;
	frames(context, 1, 1, &info);
}

#define PRESS (POINTER_FLAG_DOWN | POINTER_FLAG_INCONTACT | POINTER_FLAG_INRANGE)

