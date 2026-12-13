#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static unsigned attached;
static SIZE_T initial_commit, remaining_commit;
__declspec(dllexport) unsigned heap_attached(void) { return attached; }
__declspec(dllexport) SIZE_T heap_initial_commit(void) { return initial_commit; }
__declspec(dllexport) SIZE_T heap_remaining_commit(void) { return remaining_commit; }

BOOL WINAPI DllMain(HINSTANCE instance,DWORD reason,LPVOID reserved)
{
	(void)instance; (void)reserved;
	if (reason==DLL_PROCESS_ATTACH) {
		HANDLE heap=GetProcessHeap();
		MEMORY_BASIC_INFORMATION information;
		if (VirtualQuery(heap,&information,sizeof(information))!=sizeof(information) || information.State!=MEM_COMMIT)
			return FALSE;
		initial_commit=information.RegionSize;
		BYTE *bytes=HeapAlloc(heap,HEAP_ZERO_MEMORY,32);
		if (!heap || !bytes) return FALSE;
		for (unsigned i=0;i<32;++i) if (bytes[i]) return FALSE;
		bytes[31]=0x5a;
		if (!HeapFree(heap,0,bytes)) return FALSE;
		/* The layout checks run on a private heap, where no earlier free chunk can serve a block. */
		HANDLE private=HeapCreate(0,0,0);
		if (!private) return FALSE;
		/* A block used after it was freed still starts with what was written there, as on Windows: games call a method of an object
		 * they freed. */
		UINT64 *freed=HeapAlloc(private,0,64), *kept=HeapAlloc(private,0,64);
		if (!freed || !kept) return FALSE;
		freed[0]=0x1122334455667788ull;
		if (!HeapFree(private,0,freed) || freed[0]!=0x1122334455667788ull) return FALSE;
		/* While kept holds it in its bin, the freed block serves the next block of its size, its start still intact. */
		UINT64 *again=HeapAlloc(private,0,64);
		if (again!=freed || again[0]!=0x1122334455667788ull || !HeapFree(private,0,again) || !HeapFree(private,0,kept)) return FALSE;
		/* Non-adjacent freed blocks of the same size are reused in FIFO order so a recently freed block stays intact longer. */
		UINT64 *first=HeapAlloc(private,0,64), *guard1=HeapAlloc(private,0,64),
			*second=HeapAlloc(private,0,64), *guard2=HeapAlloc(private,0,64);
		if (!first || !guard1 || !second || !guard2) return FALSE;
		if (!HeapFree(private,0,first) || !HeapFree(private,0,second)) return FALSE;
		UINT64 *reused1=HeapAlloc(private,0,64), *reused2=HeapAlloc(private,0,64);
		if (reused1!=first || reused2!=second || !HeapFree(private,0,reused1) || !HeapFree(private,0,reused2) ||
			!HeapFree(private,0,guard1) || !HeapFree(private,0,guard2))
			return FALSE;
		/* The last block shrinks and gives the rest back to the top: the next block starts inside its old space. */
		BYTE *last=HeapAlloc(private,0,4096);
		if (!last) return FALSE;
		last[0]=0x33;
		if (HeapReAlloc(private,0,last,64)!=last || last[0]!=0x33) return FALSE;
		BYTE *next=HeapAlloc(private,0,4096);
		if (!next || next<=last || next>=last+4096 || !HeapFree(private,0,next) || !HeapFree(private,0,last) || !HeapDestroy(private))
			return FALSE;
		if (VirtualQuery(heap,&information,sizeof(information))!=sizeof(information) || information.State!=MEM_COMMIT)
			return FALSE;
		remaining_commit=information.RegionSize;
		attached=1;
	}
	return TRUE;
}
