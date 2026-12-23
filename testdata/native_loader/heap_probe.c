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
		/* A block used after it was freed still holds all that was written there, as on Windows: games call a method of an object
		 * they freed, and a MinGW DLL follows the links of list nodes it freed. */
		UINT64 *freed=HeapAlloc(private,0,64), *kept=HeapAlloc(private,0,64);
		if (!freed || !kept) return FALSE;
		for (unsigned i=0;i<8;++i) freed[i]=0x1122334455667788ull;
		if (!HeapFree(private,0,freed)) return FALSE;
		/* A block of the same size allocated right after the free is another one, so writing to it leaves the freed one as it was, until
		 * more blocks were freed than the heap lets rest. */
		BOOL reused=FALSE;
		for (unsigned i=0;i<16384 && !reused;++i) {
			UINT64 *other=HeapAlloc(private,0,64);
			if (!other) return FALSE;
			other[0]=0;
			for (unsigned j=0;i<4000 && j<8;++j) if (freed[j]!=0x1122334455667788ull) return FALSE;
			reused=other==freed;
			if (!HeapFree(private,0,other)) return FALSE;
		}
		if (!reused || HeapFree(private,0,freed) || !HeapFree(private,0,kept) || !HeapDestroy(private)) return FALSE;
		/* A heap that cannot grow gives its resting blocks out when nothing else is left: it serves the same blocks a second time. */
		HANDLE fixed=HeapCreate(0,65536,65536);
		if (!fixed) return FALSE;
		for (unsigned round=0;round<2;++round) {
			BYTE *held[128];
			unsigned count=0;
			while (count<128 && (held[count]=HeapAlloc(fixed,0,900))) ++count;
			if (count<32 || count==128) return FALSE;
			while (count) if (!HeapFree(fixed,0,held[--count])) return FALSE;
		}
		if (!HeapDestroy(fixed) || !(private=HeapCreate(0,0,0))) return FALSE;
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
