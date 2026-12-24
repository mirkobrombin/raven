/* A driver of ODBC for the test of the manager, with one table of three people in memory. Built with MODERN it is one of ODBC 3 in UTF-16, without
 * it one of ODBC 2 in the code page of the system, which lacks all that ODBC 3 brought. */
#ifdef MODERN
#define SQLColAttributeW header_SQLColAttributeW
#else
#define SQLConnect header_SQLConnect
#define SQLDriverConnect header_SQLDriverConnect
#define SQLExecDirect header_SQLExecDirect
#define SQLPrepare header_SQLPrepare
#define SQLDescribeCol header_SQLDescribeCol
#define SQLTables header_SQLTables
#endif
#include <windows.h>
#include <sql.h>
#include <sqlext.h>
#include <sqlucode.h>
#include <odbcinst.h>
/* The driver defines these with texts of its own kind of letters. */
#undef SQLColAttributeW
#undef SQLConnect
#undef SQLDriverConnect
#undef SQLExecDirect
#undef SQLPrepare
#undef SQLDescribeCol
#undef SQLTables

#ifdef MODERN
typedef WCHAR letter;
#define T(text) L##text
#define F(name) name##W
#define UNIT 2
#define copy_text lstrcpynW
#define join_text lstrcatW
#define length_of lstrlenW
#define compare lstrcmpW
#define format wsprintfW
#else
typedef char letter;
#define T(text) text
#define F(name) name
#define UNIT 1
#define copy_text lstrcpynA
#define join_text lstrcatA
#define length_of lstrlenA
#define compare lstrcmpA
#define format wsprintfA
#endif

typedef struct {
	int kind, version, row, needs, commits;
	letter state[6], text[80], source[40];
	SQLUSMALLINT rowset;
	SQLUINTEGER timeout, automatic;
	SQLLEN *length;
} thing;

/* What the manager passed on, for the program to look at. */
letter seen[256];
int alive;

static SQLRETURN complain(thing *self, const letter *state, const letter *text)
{
	copy_text(self->state, state, 6);
	copy_text(self->text, text, 80);
	return SQL_ERROR;
}

static SQLRETURN make(int kind, SQLHANDLE *out)
{
	thing *const self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self);
	self->kind = kind;
	self->automatic = 1;
	*out = self;
	++alive;
	return SQL_SUCCESS;
}

static SQLRETURN drop(SQLHANDLE given)
{
	HeapFree(GetProcessHeap(), 0, given);
	--alive;
	return SQL_SUCCESS;
}

static SQLRETURN say(const letter *text, void *out, int room, SQLSMALLINT *length)
{
	if (out && room > 0)
		copy_text(out, text, room);
	if (length)
		*length = (SQLSMALLINT)length_of(text);
	return length_of(text) < room ? SQL_SUCCESS : SQL_SUCCESS_WITH_INFO;
}
