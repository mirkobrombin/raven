/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Microsoft.Internal.FrameworkUdk: the system services Microsoft.UI.Xaml reaches through flat functions instead of public APIs, as its
 * source calls them.
 *
 * - A WindowId is the HWND it names, so the two convert both ways without a table.
 * - The touch keyboard, the system back button, the input pane and the host backdrop do not exist on the desktops Raven draws on: their
 *   settings are taken and their listeners kept without ever being called.
 * - A text's reading direction is that of its first strong character, left to right when it has none.
 * - An application's languages are the user's own, so there are none to hand on to the process. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <unknwn.h>

typedef struct {
	UINT64 value;
} window_id;

__declspec(dllexport) HRESULT WINAPI Windowing_GetWindowIdFromWindow(HWND window, window_id *id)
{
	if (!id)
		return E_POINTER;
	id->value = (UINT64)(ULONG_PTR)window;
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI Windowing_GetWindowFromWindowId(window_id id, HWND *window)
{
	if (!window)
		return E_POINTER;
	*window = (HWND)(ULONG_PTR)id.value;
	return S_OK;
}

/* The text source both text analysis functions take begins with IDWriteTextAnalysisSource's methods. */
typedef struct text_source text_source;
struct text_source {
	const struct {
		HRESULT (WINAPI *query)(text_source *, const IID *, void **);
		ULONG (WINAPI *add_ref)(text_source *);
		ULONG (WINAPI *release)(text_source *);
		HRESULT (WINAPI *text_at)(text_source *, UINT32, const WCHAR **, UINT32 *);
	} *table;
};

enum { left_to_right = 0, right_to_left = 1 };

__declspec(dllexport) HRESULT WINAPI TextAnalysis_GetContentReadingDirection(void *analyzer, text_source *source, UINT32 position,
	UINT32 length, int *direction, BOOL *ambiguous)
{
	if (!source || !direction || !ambiguous)
		return E_INVALIDARG;
	*direction = left_to_right;
	*ambiguous = TRUE;
	const UINT32 end = position + length;
	while (position < end) {
		const WCHAR *text = NULL;
		UINT32 count = 0;
		const HRESULT result = source->table->text_at(source, position, &text, &count);
		if (FAILED(result))
			return result;
		if (!text || !count)
			break;
		if (count > end - position)
			count = end - position;
		for (UINT32 index = 0; index < count; index++) {
			WORD type = 0;
			GetStringTypeW(CT_CTYPE2, &text[index], 1, &type);
			if (type == C2_LEFTTORIGHT || type == C2_RIGHTTOLEFT) {
				*direction = type == C2_RIGHTTOLEFT ? right_to_left : left_to_right;
				*ambiguous = FALSE;
				return S_OK;
			}
		}
		position += count;
	}
	return S_OK;
}

/* The callbacks Microsoft.UI.Xaml passes extend IDWriteTextAnalysisSource, so they serve as their own proxy; the caller releases it. */
__declspec(dllexport) HRESULT WINAPI TextAnalysis_CreateDWritePrivateTextAnalysisSourceProxy(text_source *callbacks, text_source **proxy)
{
	if (!callbacks || !proxy)
		return E_INVALIDARG;
	callbacks->table->add_ref(callbacks);
	*proxy = callbacks;
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI TextAnalysis_SetLocaleNameList(void *format, const WCHAR *locales)
{
	return format ? S_OK : E_INVALIDARG;
}

__declspec(dllexport) HRESULT WINAPI Mui_PropagateApplicationLanguages(void)
{
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI TextInput_SetKeyboardSkin(int skin, HWND window)
{
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI TextInput_SetTextPrediction(HWND window)
{
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI TextInputProxy_putInputSettings(IUnknown *context, DWORD settings)
{
	return context ? S_OK : E_INVALIDARG;
}

__declspec(dllexport) HRESULT WINAPI Theming_TryEnableHostBackdropBrush(HWND window)
{
	return IsWindow(window) ? S_OK : E_INVALIDARG;
}

__declspec(dllexport) HRESULT WINAPI BackButtonIntegration_RegisterListener(void *listener)
{
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI BackButtonIntegration_UnregisterListener(void *listener)
{
	return S_OK;
}

/* No back button exists to press, so no listener handles it. */
__declspec(dllexport) HRESULT WINAPI BackButtonIntegration_InjectBackButtonPress(BOOL *handled)
{
	if (!handled)
		return E_POINTER;
	*handled = FALSE;
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI WindowPositionChanged_RegisterListener(void *listener)
{
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI WindowPositionChanged_UnregisterListener(void *listener)
{
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI InputPaneFramework_RegisterListener(IUnknown *pane, void *listener)
{
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI InputPaneFramework_UnregisterListener(IUnknown *pane, void *listener)
{
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI InputPaneFramework_Advise(IUnknown *pane, IUnknown *window, void *handler, DWORD *cookie)
{
	if (!cookie)
		return E_POINTER;
	*cookie = 1;
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI FrameworkInputView_RegisterListener(IUnknown *view, void *listener)
{
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI FrameworkInputView_UnregisterListener(IUnknown *view, void *listener)
{
	return S_OK;
}

/* No tool attaches to the visual tree through the diagnostics port. */
__declspec(dllexport) HRESULT WINAPI VisualDiagnosticsPort_Register(const WCHAR *endpoint, void *callback, void *context)
{
	return S_OK;
}

__declspec(dllexport) void WINAPI VisualDiagnosticsPort_Unregister(void)
{
}
