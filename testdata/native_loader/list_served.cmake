# Lists what the host answers through RAVEN_LIST_SERVED and checks a name of each kind: handlers registered under their name, names
# that dispatchers answer only under the probe, and a function nothing in Raven answers.
set(ENV{RAVEN_LIST_SERVED} ${LIST})
file(REMOVE ${LIST})
execute_process(COMMAND ${RAVEN} --run-process --execution=native ${PROGRAM})
file(STRINGS ${LIST} served)
foreach(name kernel32.dll!CreateFileW kernel32.dll!CreateFileA kernel32.dll!GetStdHandle kernel32.dll!GetProcessHeap kernel32.dll!FindResourceW
	kernel32.dll!VirtualAllocFromApp kernel32.dll!LoadLibraryExW)
	if(NOT name IN_LIST served)
		message(FATAL_ERROR "${name} is not listed as answered")
	endif()
endforeach()
if("kernel32.dll!BaseDumpAppcompatCacheWorker" IN_LIST served)
	message(FATAL_ERROR "a function nothing answers is listed")
endif()
list(LENGTH served count)
message(STATUS "${count} functions answered")
