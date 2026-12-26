#include "kernel_context.h"

// Services the computer does not have and hints it takes no notice of: what each call answers then, in one table.

namespace raven {

namespace {

constexpr uint32_t success = 0, truth = 1, no_error = 0;
constexpr uint32_t access_denied = 5, invalid_handle = 6, not_supported = 50, no_more_items = 259, no_network = 1222, not_connected = 2250, publisher_not_found = 15002,
	channel_not_found = 15007, no_autodetection = 12180, no_phone_book = 621, no_such_entry = 623,
	not_composed = 0x80263001, invalid_argument = 0x80070057;

struct Answer {
	const char *name;
	uint32_t arguments;
	uint64_t result;
	// The thread's last error, when the call reports there.
	uint32_t error = no_error;
};

constexpr Answer answers[] = {
	// No input method is there to compose text: what is asked of one has no answer, and a key it would have taken is VK_PROCESSKEY.
	{"ImmGetVirtualKey", 1, 0xe5}, {"ImmGetDescriptionW", 3, 0}, {"ImmGetDescriptionA", 3, 0}, {"ImmGetCandidateListW", 4, 0}, {"ImmGetCandidateListA", 4, 0},
	{"ImmGetCandidateListCountW", 2, 0}, {"ImmGetCandidateListCountA", 2, 0}, {"ImmSetCompositionFontA", 2, 0}, {"ImmGetCompositionFontW", 2, 0},
	{"ImmGetCompositionFontA", 2, 0}, {"ImmSetConversionStatus", 3, 0}, {"ImmGetCompositionWindow", 2, 0}, {"ImmGetCandidateWindow", 3, 0},
	{"ImmSetStatusWindowPos", 2, 0}, {"ImmGetStatusWindowPos", 2, 0}, {"ImmGetGuideLineW", 4, 0}, {"ImmGetGuideLineA", 4, 0}, {"ImmSimulateHotKey", 2, 0},
	{"ImmConfigureIMEW", 4, 0}, {"ImmConfigureIMEA", 4, 0}, {"ImmIsUIMessageW", 4, 0}, {"ImmIsUIMessageA", 4, 0}, {"ImmGetConversionListW", 6, 0},
	{"ImmGetConversionListA", 6, 0}, {"ImmGetImeMenuItemsW", 6, 0}, {"ImmGetImeMenuItemsA", 6, 0}, {"ImmGetCompositionStringA", 4, 0},
	{"ImmSetCompositionStringA", 6, 0}, {"ImmEscapeA", 4, 0}, {"ImmInstallIMEW", 2, 0}, {"ImmInstallIMEA", 2, 0}, {"ImmRegisterWordW", 4, 0},
	{"ImmUnregisterWordW", 4, 0}, {"ImmEnumRegisterWordW", 6, 0}, {"ImmGetRegisterWordStyleW", 3, 0}, {"ImmLockIMC", 1, 0}, {"ImmUnlockIMC", 1, 0},
	{"ImmEnumInputContext", 3, truth}, {"ImmGetHotKey", 4, 0}, {"ImmProcessKey", 5, 0}, {"ImmActivateLayout", 1, truth}, {"ImmSetActiveContext", 3, truth},
	// How a window moves when a finger reaches the end of what it scrolls, and pictures of it for the task bar.
	{"BeginPanningFeedback", 1, truth}, {"UpdatePanningFeedback", 4, truth}, {"EndPanningFeedback", 2, truth}, {"SetWindowThemeAttribute", 4, success},
	{"DwmSetIconicThumbnail", 3, success}, {"DwmSetIconicLivePreviewBitmap", 4, success}, {"DwmEnableMMCSS", 1, success}, {"DwmEnableComposition", 1, success},
	{"DwmModifyPreviousDxFrameDuration", 3, success}, {"DwmSetDxFrameDuration", 2, success}, {"DwmSetPresentParameters", 2, success},
	{"DwmRenderGesture", 4, success}, {"DwmShowContact", 2, success}, {"DwmTetherContact", 4, success}, {"DwmTransitionOwnedWindow", 2, success},
	// No window shows another's picture as it changes, which programs take as they did where the desktop was not composed.
	{"DwmRegisterThumbnail", 3, not_composed}, {"DwmUnregisterThumbnail", 1, invalid_argument}, {"DwmUpdateThumbnailProperties", 2, invalid_argument},
	{"DwmQueryThumbnailSourceSize", 2, invalid_argument}, {"DwmGetGraphicsStreamClient", 2, invalid_argument},
	{"DwmGetGraphicsStreamTransformHint", 2, invalid_argument},
	// The event log holds nothing and no program is registered to write to it.
	{"EvtRender", 7, 0, invalid_handle}, {"EvtSeek", 6, 0, invalid_handle}, {"EvtGetObjectArraySize", 2, 0, invalid_handle}, {"EvtGetObjectArrayProperty", 7, 0, invalid_handle},
	{"EvtGetLogInfo", 5, 0, invalid_handle}, {"EvtGetEventInfo", 5, 0, invalid_handle}, {"EvtGetQueryInfo", 5, 0, invalid_handle}, {"EvtFormatMessage", 9, 0, invalid_handle},
	{"EvtGetPublisherMetadataProperty", 6, 0, invalid_handle}, {"EvtGetEventMetadataProperty", 6, 0, invalid_handle}, {"EvtNextEventMetadata", 2, 0, no_more_items},
	{"EvtNextPublisherId", 4, 0, no_more_items}, {"EvtNextChannelPath", 4, 0, no_more_items}, {"EvtOpenPublisherMetadata", 5, 0, publisher_not_found},
	{"EvtOpenEventMetadataEnum", 2, 0, invalid_handle}, {"EvtOpenPublisherEnum", 2, 0, access_denied}, {"EvtOpenChannelEnum", 2, 0, access_denied},
	{"EvtOpenSession", 4, 0, access_denied}, {"EvtOpenLog", 3, 0, channel_not_found}, {"EvtExportLog", 5, 0, channel_not_found}, {"EvtClearLog", 4, 0, channel_not_found},
	{"EvtArchiveExportedLog", 4, 0, channel_not_found}, {"EvtCreateBookmark", 1, 0, not_supported}, {"EvtUpdateBookmark", 2, 0, invalid_handle},
	{"EvtGetExtendedStatus", 3, no_error}, {"EvtCancel", 1, 0, invalid_handle},
	// No script finds a proxy for an address; the settings give the one there is.
	{"WinHttpCreateProxyResolver", 2, no_autodetection}, {"WinHttpGetProxyForUrlEx", 4, no_autodetection}, {"WinHttpGetProxyResult", 2, no_autodetection},
	{"WinHttpFreeProxyResult", 1, 0},
	// No network drive or printer is connected.
	{"WNetGetResourceParentW", 3, no_network, no_network}, {"WNetGetResourceInformationW", 4, no_network, no_network}, {"WNetAddConnection3W", 5, no_network, no_network},
	{"WNetCancelConnectionW", 2, not_connected, not_connected}, {"WNetConnectionDialog", 2, no_network, no_network}, {"WNetDisconnectDialog", 2, no_network, no_network},
	{"WNetGetResourceParentA", 3, no_network, no_network}, {"WNetGetResourceInformationA", 4, no_network, no_network}, {"WNetAddConnectionW", 3, no_network, no_network},
	{"WNetAddConnectionA", 3, no_network, no_network}, {"WNetAddConnection2W", 4, no_network, no_network}, {"WNetAddConnection2A", 4, no_network, no_network},
	{"WNetAddConnection3A", 5, no_network, no_network}, {"WNetUseConnectionW", 8, no_network, no_network}, {"WNetUseConnectionA", 8, no_network, no_network},
	{"WNetCancelConnectionA", 2, not_connected, not_connected}, {"WNetCancelConnection2W", 3, not_connected, not_connected},
	{"WNetCancelConnection2A", 3, not_connected, not_connected},
	{"WNetAddConnection4A", 7, no_network, no_network}, {"WNetAddConnection4W", 7, no_network, no_network}, {"WNetUseConnection4A", 10, no_network, no_network},
	{"WNetUseConnection4W", 10, no_network, no_network}, {"WNetGetConnection2A", 3, not_connected, not_connected},
	{"WNetGetConnection2W", 3, not_connected, not_connected}, {"WNetGetNetworkInformationA", 2, no_network, no_network},
	{"WNetGetNetworkInformationW", 2, no_network, no_network}, {"WNetGetProviderNameA", 3, no_network, no_network},
	{"WNetGetProviderNameW", 3, no_network, no_network}, {"WNetSetConnectionA", 3, not_connected, not_connected},
	{"WNetSetConnectionW", 3, not_connected, not_connected}, {"WNetConnectionDialog1A", 1, no_network, no_network},
	{"WNetConnectionDialog1W", 1, no_network, no_network}, {"WNetDisconnectDialog1A", 1, no_network, no_network},
	{"WNetDisconnectDialog1W", 1, no_network, no_network}, {"MultinetGetConnectionPerformanceA", 2, no_network, no_network},
	{"MultinetGetConnectionPerformanceW", 2, no_network, no_network}, {"WNetFormatNetworkNameA", 6, no_network, no_network},
	{"WNetFormatNetworkNameW", 6, no_network, no_network}, {"WNetGetPropertyTextA", 6, no_network, no_network},
	{"WNetGetPropertyTextW", 6, no_network, no_network}, {"WNetPropertyDialogA", 5, no_network, no_network}, {"WNetPropertyDialogW", 5, no_network, no_network},
	{"WNetGetDirectoryTypeA", 3, no_network, no_network}, {"WNetGetDirectoryTypeW", 3, no_network, no_network},
	{"WNetDirectoryNotifyA", 3, no_network, no_network}, {"WNetDirectoryNotifyW", 3, no_network, no_network},
	{"WNetConnectionDialog2", 4, no_network, no_network}, {"WNetDisconnectDialog2", 4, no_network, no_network},
	// There is no modem and no phone book.
	{"RasDialW", 6, no_phone_book}, {"RasHangUpW", 1, no_error}, {"RasGetEntryDialParamsW", 3, no_such_entry}, {"RasSetEntryDialParamsW", 3, no_such_entry},
	{"RasCreatePhonebookEntryW", 2, no_phone_book}, {"RasEditPhonebookEntryW", 3, no_phone_book}, {"RasGetAutodialAddressW", 5, 2}, {"RasSetAutodialAddressW", 5, access_denied},
	{"RasGetAutodialEnableW", 2, 2}, {"RasGetAutodialParamW", 3, 2}, {"RasGetEapUserIdentityW", 5, no_such_entry}, {"RasFreeEapUserIdentityW", 1, 0},
};

}

void register_absent_services_api(ApiRegistry &registry)
{
	for (const auto &answer : answers)
		registry.add(answer.name, answer.arguments, [result = answer.result, error = answer.error](ApiCall &call) {
			if (error)
				call.fail(error, result);
			else
				call.ret(result);
		});
}

}
