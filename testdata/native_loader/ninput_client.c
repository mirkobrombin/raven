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
typedef HRESULT (WINAPI *wheel_function)(HINTERACTIONCONTEXT, MOUSE_WHEEL_PARAMETER, float);
typedef HRESULT (WINAPI *pointer_function)(HINTERACTIONCONTEXT, UINT32);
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

int raven_entry(void)
{
	HMODULE library = LoadLibraryW(L"ninput.dll");
	if (!library)
		return 1;
	create_function create = (create_function)GetProcAddress(library, "CreateInteractionContext");
	context_function destroy = (context_function)GetProcAddress(library, "DestroyInteractionContext");
	register_function listen = (register_function)GetProcAddress(library, "RegisterOutputCallbackInteractionContext");
	configure_function configure = (configure_function)GetProcAddress(library, "SetInteractionConfigurationInteractionContext");
	read_configuration_function read_configuration = (read_configuration_function)GetProcAddress(library, "GetInteractionConfigurationInteractionContext");
	property_function set_property = (property_function)GetProcAddress(library, "SetPropertyInteractionContext");
	read_property_function get_property = (read_property_function)GetProcAddress(library, "GetPropertyInteractionContext");
	pointer_function add_pointer = (pointer_function)GetProcAddress(library, "AddPointerInteractionContext");
	pointer_function remove_pointer = (pointer_function)GetProcAddress(library, "RemovePointerInteractionContext");
	frames = (frames_function)GetProcAddress(library, "ProcessPointerFramesInteractionContext");
	if (!create || !destroy || !listen || !configure || !read_configuration || !set_property || !get_property || !add_pointer || !remove_pointer || !frames)
		return 2;
	HINTERACTIONCONTEXT context = NULL;
	if (create(&context) != S_OK || !context || create(NULL) != E_POINTER)
		return 3;
	if (listen(context, on_output, &count) != S_OK)
		return 4;
	// Nothing is configured at first, so a click is nothing, even from a pointer added.
	if (add_pointer(context, 1) != S_OK)
		return 19;
	INTERACTION_CONTEXT_CONFIGURATION configuration[2] = {{INTERACTION_ID_TAP, 0xff}, {INTERACTION_ID_MANIPULATION, 0xff}};
	if (read_configuration(context, 2, configuration) != S_OK || configuration[0].enable || configuration[1].enable)
		return 5;
	send(context, PRESS | POINTER_FLAG_FIRSTBUTTON, POINTER_CHANGE_FIRSTBUTTON_DOWN, 100, 100);
	send(context, POINTER_FLAG_UP | POINTER_FLAG_INRANGE, POINTER_CHANGE_FIRSTBUTTON_UP, 100, 100);
	if (count)
		return 6;
	UINT32 units = 7, filter = 7;
	if (get_property(context, INTERACTION_CONTEXT_PROPERTY_MEASUREMENT_UNITS, &units) != S_OK || units != 0 ||
		get_property(context, INTERACTION_CONTEXT_PROPERTY_FILTER_POINTERS, &filter) != S_OK || filter != 1)
		return 7;
	const INTERACTION_CONTEXT_CONFIGURATION wanted[] = {{INTERACTION_ID_TAP, INTERACTION_CONFIGURATION_FLAG_TAP},
		{INTERACTION_ID_SECONDARY_TAP, INTERACTION_CONFIGURATION_FLAG_SECONDARY_TAP},
		{INTERACTION_ID_MANIPULATION, INTERACTION_CONFIGURATION_FLAG_MANIPULATION | INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_X |
			INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_Y}};
	if (configure(context, ARRAYSIZE(wanted), wanted) != S_OK || read_configuration(context, 1, configuration) != S_OK ||
		configuration[0].enable != INTERACTION_CONFIGURATION_FLAG_TAP)
		return 8;
	// Pointers are filtered by default: one removed is not looked at.
	if (remove_pointer(context, 1) != S_OK)
		return 18;
	send(context, PRESS | POINTER_FLAG_FIRSTBUTTON, POINTER_CHANGE_FIRSTBUTTON_DOWN, 100, 100);
	send(context, POINTER_FLAG_UP | POINTER_FLAG_INRANGE, POINTER_CHANGE_FIRSTBUTTON_UP, 100, 100);
	if (count || add_pointer(context, 1) != S_OK)
		return 20;
	// A tap, in HIMETRIC as the context measures by default.
	send(context, PRESS | POINTER_FLAG_FIRSTBUTTON, POINTER_CHANGE_FIRSTBUTTON_DOWN, 100, 100);
	send(context, POINTER_FLAG_UP | POINTER_FLAG_INRANGE, POINTER_CHANGE_FIRSTBUTTON_UP, 101, 100);
	if (count != 1 || seen[0].interactionId != INTERACTION_ID_TAP || seen[0].arguments.tap.count != 1 || seen[0].inputType != PT_MOUSE ||
		seen[0].x != 1010.0f || seen[0].y != 1000.0f)
		return 9;
	// The right button, in screen pixels.
	if (set_property(context, INTERACTION_CONTEXT_PROPERTY_MEASUREMENT_UNITS, 1) != S_OK)
		return 10;
	count = 0;
	send(context, PRESS | POINTER_FLAG_SECONDBUTTON, POINTER_CHANGE_SECONDBUTTON_DOWN, 50, 60);
	send(context, POINTER_FLAG_UP | POINTER_FLAG_INRANGE, POINTER_CHANGE_SECONDBUTTON_UP, 50, 60);
	if (count != 1 || seen[0].interactionId != INTERACTION_ID_SECONDARY_TAP || seen[0].x != 50.0f || seen[0].y != 60.0f)
		return 11;
	// A drag: the manipulation begins, moves by what the pointer moved, and ends; no tap follows it.
	count = 0;
	send(context, PRESS | POINTER_FLAG_FIRSTBUTTON, POINTER_CHANGE_FIRSTBUTTON_DOWN, 200, 200);
	send(context, POINTER_FLAG_UPDATE | POINTER_FLAG_INCONTACT | POINTER_FLAG_INRANGE | POINTER_FLAG_FIRSTBUTTON, 0, 240, 210);
	send(context, POINTER_FLAG_UPDATE | POINTER_FLAG_INCONTACT | POINTER_FLAG_INRANGE | POINTER_FLAG_FIRSTBUTTON, 0, 250, 230);
	send(context, POINTER_FLAG_UP | POINTER_FLAG_INRANGE, POINTER_CHANGE_FIRSTBUTTON_UP, 250, 230);
	if (count != 3)
		return 12;
	if (seen[0].interactionId != INTERACTION_ID_MANIPULATION || seen[0].interactionFlags != INTERACTION_FLAG_BEGIN ||
		seen[0].arguments.manipulation.cumulative.translationX != 40.0f || seen[0].arguments.manipulation.cumulative.translationY != 10.0f)
		return 13;
	if (seen[1].interactionFlags != INTERACTION_FLAG_NONE || seen[1].arguments.manipulation.delta.translationX != 10.0f ||
		seen[1].arguments.manipulation.delta.translationY != 20.0f || seen[1].arguments.manipulation.cumulative.translationY != 30.0f ||
		seen[1].arguments.manipulation.cumulative.scale != 1.0f)
		return 14;
	if (seen[2].interactionFlags != INTERACTION_FLAG_END || seen[2].arguments.manipulation.cumulative.translationX != 50.0f)
		return 15;
	// Double taps, once asked for, count the second press.
	const INTERACTION_CONTEXT_CONFIGURATION doubled = {INTERACTION_ID_TAP, INTERACTION_CONFIGURATION_FLAG_TAP | INTERACTION_CONFIGURATION_FLAG_TAP_DOUBLE};
	configure(context, 1, &doubled);
	count = 0;
	for (int press = 0; press < 2; press++) {
		send(context, PRESS | POINTER_FLAG_FIRSTBUTTON, POINTER_CHANGE_FIRSTBUTTON_DOWN, 300, 300);
		send(context, POINTER_FLAG_UP | POINTER_FLAG_INRANGE, POINTER_CHANGE_FIRSTBUTTON_UP, 300, 300);
	}
	if (count != 2 || seen[0].arguments.tap.count != 1 || seen[1].arguments.tap.count != 2)
		return 16;
	// A notch of the wheel down scrolls one line of the size asked for, in a manipulation that begins and ends at once.
	wheel_function wheel = (wheel_function)GetProcAddress(library, "SetMouseWheelParameterInteractionContext");
	if (!wheel || wheel(context, MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_Y, 30.0f) != S_OK)
		return 21;
	count = 0;
	POINTER_INFO notch = {0};
	notch.pointerType = PT_MOUSE;
	notch.pointerId = 1;
	notch.pointerFlags = POINTER_FLAG_WHEEL | POINTER_FLAG_INRANGE;
	notch.InputData = -WHEEL_DELTA;
	frames(context, 1, 1, &notch);
	if (count != 1 || seen[0].interactionFlags != (INTERACTION_FLAG_BEGIN | INTERACTION_FLAG_END) ||
		seen[0].arguments.manipulation.delta.translationY != -30.0f || seen[0].arguments.manipulation.delta.translationX != 0.0f)
		return 22;
	if (destroy(context) != S_OK)
		return 17;
	return 0;
}
