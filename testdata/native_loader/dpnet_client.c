/* Sessions of DirectPlay 8 on one machine: addresses, finding and joining, a wrong password, players and groups, short and long messages, one that
 * is answered when it was dealt with, the host that leaves, and a server with a client. Then a lobby starts this program again as a game, and the
 * two talk. The exit code is the line of the first check that failed; the game gives its own as a message. */
#define INITGUID
#define COBJMACROS
#include <winsock2.h>
#include <windows.h>
#include <objbase.h>
#include <dplay8.h>
#include <dpaddr.h>
#include <dplobby8.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

DEFINE_GUID(OUR_GAME, 0x6b1f3c12, 0x9d28, 0x4c1c, 0xa2, 0x03, 0x34, 0x45, 0x56, 0x67, 0x78, 0x89);

enum { PATIENCE = 12000, PORT = 2345, LONG_MESSAGE = 100000, MOST_EVENTS = 64 };

/* What one player hears. */
typedef struct {
	DWORD kind, number, size;
	DPNID id;
	HRESULT status;
	void *context;
	char bytes[40];
} event;

typedef struct {
	CRITICAL_SECTION lock;
	event events[MOST_EVENTS];
	DWORD count, sum;
	DPNID own;
} ear;

static ear ears[3], lobby_ear;
static IDirectPlay8Peer *peers[3];
static BYTE bytes[LONG_MESSAGE];
static DPNHANDLE kept;
static char greeting[] = "who hosts?", answer[] = "I do", hello[] = "let me in", welcome[] = "come in";
static WCHAR session_name[] = L"The session", password[] = L"sesame", wrong[] = L"open";

/* ---- hearing ---- */

static void note(ear *self, event one, const void *data)
{
	EnterCriticalSection(&self->lock);
	if (data)
		CopyMemory(one.bytes, data, min(one.size, sizeof one.bytes));
	if (self->count < MOST_EVENTS)
		self->events[self->count++] = one;
	LeaveCriticalSection(&self->lock);
}

static BOOL hears(ear *self, DWORD kind, event *out)
{
	const DWORD began = GetTickCount();
	BOOL found = FALSE;
	DWORD index;
	do {
		EnterCriticalSection(&self->lock);
		for (index = 0; index < self->count && self->events[index].kind != kind; ++index)
			;
		if ((found = index < self->count)) {
			*out = self->events[index];
			MoveMemory(self->events + index, self->events + index + 1, (--self->count - index) * sizeof *self->events);
		}
		LeaveCriticalSection(&self->lock);
		if (!found)
			Sleep(2);
	} while (!found && GetTickCount() - began < PATIENCE);
	return found;
}

static BOOL heard_nothing(ear *self, DWORD kind)
{
	BOOL found = FALSE;
	DWORD index;
	EnterCriticalSection(&self->lock);
	for (index = 0; index < self->count; ++index)
		found |= self->events[index].kind == kind;
	LeaveCriticalSection(&self->lock);
	return !found;
}

static void forget(ear *self)
{
	EnterCriticalSection(&self->lock);
	self->count = 0;
	LeaveCriticalSection(&self->lock);
}
