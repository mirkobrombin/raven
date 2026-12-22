/* The Media Control Interface with strings and structures: a wave and a song written here are opened, asked, sought, played to their end
   with a wait and with a message to a window, and closed; a new wave is given a format and saved. The exit code names the first check that
   failed. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>

static char answer[128];
static WCHAR folder[MAX_PATH];

static BOOL says(const char *command, const char *text) { return !mciSendStringA(command, answer, sizeof answer, NULL) && !lstrcmpA(answer, text); }
static MCIERROR runs(const char *command) { return mciSendStringA(command, NULL, 0, NULL); }

static BOOL writes(const WCHAR *name, const BYTE *head, DWORD head_size, DWORD zeros)
{
	static BYTE quiet[1600];
	DWORD done;
	const HANDLE file = CreateFileW(name, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	const BOOL written = file != INVALID_HANDLE_VALUE && WriteFile(file, head, head_size, &done, NULL) && WriteFile(file, quiet, zeros, &done, NULL);
	CloseHandle(file);
	return written;
}

/* Waits for the notification of a device. */
static WPARAM notified(HWND window, MCIDEVICEID id)
{
	const DWORD start = GetTickCount();
	MSG message;
	while (GetTickCount() - start < 10000) {
		while (PeekMessageW(&message, window, 0, 0, PM_REMOVE))
			if (message.message == MM_MCINOTIFY && (MCIDEVICEID)message.lParam == id)
				return message.wParam;
		Sleep(5);
	}
	return 0;
}

static int wave(HWND window)
{
	/* 8000 frames a second, 16 bits and one channel: 1600 bytes are 100 milliseconds. */
	static const BYTE head[] = {'R', 'I', 'F', 'F', 0x64, 6, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 1, 0,
		0x40, 0x1f, 0, 0, 0x80, 0x3e, 0, 0, 2, 0, 16, 0, 'd', 'a', 't', 'a', 0x40, 6, 0, 0};
	MCI_STATUS_PARMS status = {0, 0, MCI_STATUS_LENGTH};
	if (!writes(L"sound.wav", head, sizeof head, 1600) || mciSendStringA("open sound.wav alias tune", answer, sizeof answer, NULL))
		return 1;
	const MCIDEVICEID id = mciGetDeviceIDA("tune");
	if (!id || answer[0] < '1' || mciSendCommandW(id, MCI_STATUS, MCI_STATUS_ITEM, (DWORD_PTR)&status) || status.dwReturn != 100)
		return 2;
	if (!says("status tune mode", "stopped") || !says("status tune time format", "milliseconds") || !says("status tune samplespersec", "8000"))
		return 3;
	if (!says("capability tune device type", "waveaudio") || !says("capability tune can record", "true") || !says("status tune length", "100"))
		return 4;
	if (runs("set tune time format samples") || !says("status tune length", "800") || runs("seek tune to 400") || !says("status tune position", "400"))
		return 5;
	if (runs("play tune from 700 to 900") != MCIERR_OUTOFRANGE || runs("open sound.wav alias tune") != MCIERR_DUPLICATE_ALIAS)
		return 6;
	if (runs("play tune from 0 wait") || !says("status tune mode", "stopped") || !says("status tune position", "800"))
		return 7;
	if (mciSendStringA("play tune from 0 notify", NULL, 0, window) || notified(window, id) != MCI_NOTIFY_SUCCESSFUL)
		return 8;
	if (mciSendStringA("play tune from 0 notify", NULL, 0, window) || runs("pause tune") || !says("status tune mode", "paused"))
		return 9;
	if (runs("resume tune") || runs("stop tune") || notified(window, id) != MCI_NOTIFY_ABORTED || runs("close tune") || mciGetDeviceIDA("tune"))
		return 10;
	if (runs("play sound.wav wait") || !says("sysinfo all quantity open", "0") || !says("sysinfo waveaudio quantity", "1"))
		return 11;
	if (runs("open new type waveaudio alias blank") || runs("set blank bitspersample 16 channels 2 samplespersec 22050"))
		return 12;
	if (!says("status blank alignment", "4") || runs("save blank blank.wav") || runs("close blank") || runs("open blank.wav alias blank") != MCIERR_INVALID_FILE)
		return 13;
	return 0;
}

static int song(HWND window)
{
	/* 96 ticks a quarter note at 100 milliseconds: an exclusive message, a note of a quarter, and the end a quarter later. */
	static const BYTE file[] = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96, 'M', 'T', 'r', 'k', 0, 0, 0, 26, 0, 0xff, 0x51, 3, 1, 0x86, 0xa0,
		0, 0xf0, 5, 0x7e, 0x7f, 9, 1, 0xf7, 0, 0x90, 60, 100, 96, 60, 0, 96, 0xff, 0x2f, 0};
	if (!writes(L"song.mid", file, sizeof file, 0) || runs("open sequencer!song.mid alias song"))
		return 20;
	if (!says("status song time format", "song pointer") || !says("status song length", "8") || !says("status song tempo", "600"))
		return 21;
	if (!says("status song division type", "PPQN") || runs("set song time format ms") || !says("status song length", "200"))
		return 22;
	const DWORD start = GetTickCount();
	if (runs("play song wait") || GetTickCount() - start < 100 || !says("status song position", "200"))
		return 23;
	if (runs("set song tempo 300") || !says("status song length", "400") || runs("seek song to start") || !says("status song position", "0"))
		return 24;
	return runs("close all") || !says("sysinfo all quantity open", "0") ? 25 : 0;
}

int raven_entry(void)
{
	GetTempPathW(MAX_PATH, folder);
	SetCurrentDirectoryW(folder);
	const HWND window = CreateWindowW(L"STATIC", L"", 0, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
	int failed = wave(window);
	if (!failed)
		failed = song(window);
	if (failed)
		return failed;
	if (runs("play nothing") != MCIERR_INVALID_DEVICE_NAME || runs("dance tune") != MCIERR_UNRECOGNIZED_COMMAND || runs("") != MCIERR_MISSING_COMMAND_STRING)
		return 30;
	if (runs("open missing.wav") != MCIERR_FILE_NOT_FOUND || runs("open cdaudio") != MCIERR_DEVICE_NOT_INSTALLED)
		return 31;
	return mciGetErrorStringA(MCIERR_FILE_NOT_FOUND, answer, sizeof answer) && answer[0] && !mciGetErrorStringA(12345, answer, sizeof answer) ? 0 : 32;
}
