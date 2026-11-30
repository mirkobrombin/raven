# Guest RTL component

Raven's own guest RTL for 64-bit programs, built by `scripts/provision-rtl.py` with
MinGW-w64. It holds the process heap and private heaps (`heap.c`), the kernel32 fast
paths for critical sections, SRW locks, condition variables and fibers, COM's task
allocator (`kernel.c`), LocalAlloc, GlobalAlloc and the functions on their blocks
(`local.c`, with its map of addresses in `address_map.c`), the generic AVL tables
documented by the Windows DDK (`tables.c`) and the few memory functions the compiler
may call (`memory.c`).

The component has no DllMain, TLS or loader. Threads the runtime's agent holds wait on
an address in the guest with the kernel's futex (`address.c`); the others use the
runtime's waits, which it imports from ntdll with the NT services. See [LICENSES.md](../../../LICENSES.md).
