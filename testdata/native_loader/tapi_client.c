/* tapi32.dll on a computer without lines and phones: programs start telephony, learn where the computer is and how a number is dialled there,
 * and have the host call one, for which testdata/native_loader/mail_tool.sh stands. The exit code is the line of the first check that
 * failed. */
#include <windows.h>
#include <tapi.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

static union {
	BYTE bytes[60000];
	DWORD total;
	LINECOUNTRYLIST countries;
	LINETRANSLATECAPS caps;
	LINETRANSLATEOUTPUT dialled;
	LINEPROVIDERLIST providers;
} room;

static const WCHAR location[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Telephony\\Locations";

static void CALLBACK hear(DWORD device, DWORD message, DWORD_PTR instance, DWORD_PTR first, DWORD_PTR second, DWORD_PTR third) {}

static int check_start(HLINEAPP *out)
{
	LINEINITIALIZEEXPARAMS options = {sizeof options, 0, 0, LINEINITIALIZEEXOPTION_USEEVENT};
	LINEMESSAGE message;
	DWORD count = 9, version = 0x00020000;
	HLINEAPP plain = 0;
	HPHONEAPP phones = 0;
	HLINE line = 0;
	CHECK(lineInitializeExW(out, GetModuleHandleW(NULL), NULL, L"Test", &count, &version, &options) == 0);
	CHECK(*out && !count && version >= 0x00020000 && options.Handles.hEvent && WaitForSingleObject(options.Handles.hEvent, 0) == WAIT_TIMEOUT);
	CHECK(lineGetMessage(*out, &message, 10) == LINEERR_OPERATIONFAILED);
	count = 9;
	CHECK(lineInitialize(&plain, GetModuleHandleW(NULL), hear, "Test", &count) == 0 && plain && plain != *out && !count);
	CHECK(lineShutdown(plain) == 0 && lineShutdown(plain) == LINEERR_INVALAPPHANDLE);
	CHECK(lineOpenW(*out, 0, &line, 0x00020000, 0, 0, LINECALLPRIVILEGE_NONE, LINEMEDIAMODE_DATAMODEM, NULL) == LINEERR_BADDEVICEID);
	CHECK(lineClose((HLINE)1) == LINEERR_INVALLINEHANDLE && lineDrop((HCALL)1, NULL, 0) == LINEERR_INVALCALLHANDLE);
	CHECK(phoneInitialize(&phones, GetModuleHandleW(NULL), hear, "Test", &count) == 0 && !count && phoneShutdown(phones) == 0);
	room.total = sizeof room;
	CHECK(lineGetProviderListW(0x00020000, &room.providers) == 0 && !room.providers.dwNumProviders);
	return 0;
}

static int check_countries(void)
{
	const LINECOUNTRYENTRY *entry;
	DWORD index, italy = 0, needed;
	room.total = sizeof room.countries;
	CHECK(lineGetCountryW(0, 0x00020000, &room.countries) == 0 && !room.countries.dwNumCountries);
	needed = room.countries.dwNeededSize;
	CHECK(needed > sizeof room.countries && needed < sizeof room);
	room.total = sizeof room;
	CHECK(lineGetCountryW(0, 0x00020000, &room.countries) == 0 && room.countries.dwNumCountries > 150 && room.countries.dwUsedSize == needed);
	entry = (const LINECOUNTRYENTRY *)(room.bytes + room.countries.dwCountryListOffset);
	for (index = 0; index < room.countries.dwNumCountries; ++index)
		if (entry[index].dwCountryID == 39 && !lstrcmpW((const WCHAR *)(room.bytes + entry[index].dwCountryNameOffset), L"Italy"))
			++italy;
	CHECK(italy == 1);
	room.total = sizeof room;
	CHECK(lineGetCountryA(44, 0x00020000, &room.countries) == 0 && room.countries.dwNumCountries == 1);
	entry = (const LINECOUNTRYENTRY *)(room.bytes + room.countries.dwCountryListOffset);
	CHECK(entry->dwCountryCode == 44 && !lstrcmpA((const char *)room.bytes + entry->dwCountryNameOffset, "United Kingdom"));
	CHECK(!lstrcmpA((const char *)room.bytes + entry->dwLongDistanceRuleOffset, "0FG"));
	CHECK(lineGetCountryA(9999, 0x00020000, &room.countries) == LINEERR_INVALCOUNTRYCODE);
	return 0;
}

/* What is dialled for a number, and what is shown. */
static BOOL dials(HLINEAPP application, const WCHAR *number, const WCHAR *dialled, const WCHAR *shown, DWORD results)
{
	room.total = sizeof room;
	return !lineTranslateAddressW(application, 0, 0x00020000, number, 0, 0, &room.dialled) &&
		!lstrcmpW((const WCHAR *)(room.bytes + room.dialled.dwDialableStringOffset), dialled) &&
		!lstrcmpW((const WCHAR *)(room.bytes + room.dialled.dwDisplayableStringOffset), shown) && room.dialled.dwTranslateResults == results;
}
