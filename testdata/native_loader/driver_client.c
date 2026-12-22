/* The program as an installable driver of its own: DriverProc hears it loaded, opened, spoken to and closed. Then the tasks, the callback
   and the renames of winmm. The exit code names the first check that failed. */
#include <windows.h>
#include <mmsystem.h>
#include <mmddk.h>

static UINT heard[8];
static int count;
static HANDLE done;
static DWORD called;

__declspec(dllexport) LRESULT CALLBACK DriverProc(DWORD_PTR id, HDRVR driver, UINT message, LPARAM first, LPARAM second)
{
	if (count < 8)
		heard[count++] = message;
	if (message == DRV_OPEN)
		return second == 7 ? 42 : 0;
	if (message == DRV_USER)
		return (LRESULT)(id + (DWORD_PTR)first + (DWORD_PTR)second);
	return 1;
}

static VOID CALLBACK task(DWORD_PTR parameter)
{
	mmTaskBlock(0);
	if (parameter == 5)
		SetEvent(done);
}

static VOID CALLBACK callback(HDRVR driver, UINT message, DWORD_PTR user, DWORD_PTR first, DWORD_PTR second)
{
	called = message + (DWORD)(user + first + second);
}

int raven_entry(void)
{
	static const UINT opened[3] = {DRV_LOAD, DRV_ENABLE, DRV_OPEN}, closed[3] = {DRV_CLOSE, DRV_DISABLE, DRV_FREE};
	WCHAR path[MAX_PATH];
	GetModuleFileNameW(NULL, path, MAX_PATH);
	if (OpenDriver(L"no-such-driver.drv", NULL, 7))
		return 1;
	const HDRVR driver = OpenDriver(path, NULL, 7);
	if (!driver || count != 3)
		return 2;
	for (int index = 0; index < 3; ++index)
		if (heard[index] != opened[index])
			return 3;
	if (GetDriverModuleHandle(driver) != GetModuleHandleW(NULL) || SendDriverMessage(driver, DRV_USER, 3, 4) != 49)
		return 4;
	count = 0;
	if (!CloseDriver(driver, 0, 0) || count != 3 || CloseDriver(driver, 0, 0))
		return 5;
	for (int index = 0; index < 3; ++index)
		if (heard[index] != closed[index])
			return 6;
	if (OpenDriver(path, NULL, 8))
		return 7;

	done = CreateEventW(NULL, FALSE, FALSE, NULL);
	HANDLE thread = NULL;
	if (mmTaskCreate((LPTASKCALLBACK)task, &thread, 5) || !thread)
		return 8;
	/* The task has no queue to be signalled in until it waits. */
	for (int tries = 0; tries < 500 && !mmTaskSignal(GetThreadId(thread)); ++tries)
		Sleep(10);
	if (WaitForSingleObject(done, 10000) || WaitForSingleObject(thread, 10000))
		return 9;
	if (!DriverCallback((DWORD_PTR)callback, DCB_FUNCTION, NULL, 1, 10, 100, 1000) || called != 1111)
		return 10;
	if (DriverCallback(0, DCB_FUNCTION, NULL, 1, 10, 100, 1000))
		return 11;
	if (mmioRenameW(L"no-such-file.wav", L"other.wav", NULL, 0) != MMIOERR_FILENOTFOUND)
		return 12;
	MMTIME time = {0};
	if (timeGetSystemTime(&time, sizeof time) || time.wType != TIME_MS || !time.u.ms)
		return 13;
	return 0;
}
