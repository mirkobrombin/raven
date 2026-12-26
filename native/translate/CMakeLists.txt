# The x86-64 to AArch64 translator. A project of its own until the build is split by host; then native/CMakeLists.txt adds this directory.
cmake_minimum_required(VERSION 3.20)
project(RavenTranslate LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
enable_testing()
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(RAVEN_NATIVE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(RAVEN_TESTDATA ${CMAKE_CURRENT_SOURCE_DIR}/../../testdata)

if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    set(RAVEN_TRANSLATE_PLATFORM platform_darwin.cpp)
else()
    set(RAVEN_TRANSLATE_PLATFORM platform_linux.cpp)
endif()
# The guest core (guest_core.h): its sources freestanding for AArch64, linked into one position-independent image and written out as
# the bytes guest_core.cpp includes. LLVM's tools, which the tests below need as well, build it whatever the host's compiler is.
find_program(RAVEN_OBJDUMP llvm-objdump REQUIRED)
# The decoder's test holds it to llvm-objdump. LLVM 18 and 19 reject an instruction with two REX prefixes; 20 to 23 read it as the
# decoder does.
execute_process(COMMAND ${RAVEN_OBJDUMP} --version OUTPUT_VARIABLE RAVEN_OBJDUMP_VERSION COMMAND_ERROR_IS_FATAL ANY)
string(REGEX MATCH "LLVM version ([0-9]+)" RAVEN_OBJDUMP_VERSION "${RAVEN_OBJDUMP_VERSION}")
if(CMAKE_MATCH_1 STREQUAL "" OR CMAKE_MATCH_1 VERSION_LESS 20)
    message(FATAL_ERROR "native/translate needs LLVM 20 or later; ${RAVEN_OBJDUMP} says \"${RAVEN_OBJDUMP_VERSION}\"")
endif()
get_filename_component(RAVEN_LLVM_BIN ${RAVEN_OBJDUMP} DIRECTORY)
find_program(RAVEN_LLVM_CXX clang++ HINTS ${RAVEN_LLVM_BIN} NO_DEFAULT_PATH REQUIRED)
find_program(RAVEN_LLD ld.lld HINTS ${RAVEN_LLVM_BIN} NO_DEFAULT_PATH REQUIRED)
find_program(RAVEN_OBJCOPY llvm-objcopy HINTS ${RAVEN_LLVM_BIN} NO_DEFAULT_PATH REQUIRED)
set(GUEST_CORE ${CMAKE_CURRENT_BINARY_DIR}/guest_core)
file(MAKE_DIRECTORY ${GUEST_CORE})
set(GUEST_CORE_FLAGS --target=aarch64-none-elf -std=c++20 -O2 -DRAVEN_GUEST_CORE=1 -ffreestanding -nostdinc++ -fno-exceptions -fno-rtti
    -fno-stack-protector -fno-asynchronous-unwind-tables -mgeneral-regs-only -ffixed-x18 -mcmodel=tiny -fPIE
    -Wall -Wextra -Wpedantic -Wconversion)
add_custom_command(OUTPUT ${GUEST_CORE}/guest_core.inc
    COMMAND ${RAVEN_LLVM_CXX} --target=aarch64-none-elf -c -o ${GUEST_CORE}/entries.o ${CMAKE_CURRENT_SOURCE_DIR}/guest_core.S
    COMMAND ${RAVEN_LLVM_CXX} ${GUEST_CORE_FLAGS} -c -o ${GUEST_CORE}/x87.o ${CMAKE_CURRENT_SOURCE_DIR}/x87.cpp
    COMMAND ${RAVEN_LLVM_CXX} ${GUEST_CORE_FLAGS} -c -o ${GUEST_CORE}/string_compare.o ${CMAKE_CURRENT_SOURCE_DIR}/string_compare.cpp
    COMMAND ${RAVEN_LLD} -pie --no-dynamic-linker -T ${CMAKE_CURRENT_SOURCE_DIR}/guest_core.ld -o ${GUEST_CORE}/guest_core.elf
        ${GUEST_CORE}/entries.o ${GUEST_CORE}/x87.o ${GUEST_CORE}/string_compare.o
    COMMAND ${RAVEN_OBJCOPY} -O binary -j .text ${GUEST_CORE}/guest_core.elf ${GUEST_CORE}/guest_core.bin
    COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/guest_core.py ${GUEST_CORE}/guest_core.bin ${GUEST_CORE}/guest_core.inc
    DEPENDS guest_core.S guest_core.ld guest_core.py x87.cpp string_compare.cpp string_compare.h cpu_state.h x87_operation.h x86_mnemonic.h
    VERBATIM)
# One target runs the rule for both libraries that include its output.
add_custom_target(raven_guest_core DEPENDS ${GUEST_CORE}/guest_core.inc)

set(RAVEN_TRANSLATE_SOURCES x86_decoder.cpp a64_emitter.cpp translator.cpp x87.cpp guest_core.cpp ${GUEST_CORE}/guest_core.inc cpuid.cpp string_compare.cpp xsave.cpp divide.cpp locked.cpp code_cache.cpp runtime.cpp ${RAVEN_TRANSLATE_PLATFORM})
add_library(raven_translate STATIC ${RAVEN_TRANSLATE_SOURCES})
add_dependencies(raven_translate raven_guest_core)
target_include_directories(raven_translate PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} PRIVATE ${GUEST_CORE})
target_compile_options(raven_translate PRIVATE -Wall -Wextra -Wpedantic -Wconversion)

# The PE reader in Rust, built as native/CMakeLists.txt builds it.
find_program(RAVEN_CARGO cargo REQUIRED)
file(GLOB RAVEN_PEPARSE_SOURCES CONFIGURE_DEPENDS ${RAVEN_NATIVE_DIR}/peparse/src/*.rs)
set(RAVEN_PEPARSE_LIBRARY ${CMAKE_CURRENT_BINARY_DIR}/peparse/release/libraven_peparse.a)
add_custom_command(OUTPUT ${RAVEN_PEPARSE_LIBRARY}
    COMMAND ${CMAKE_COMMAND} -E env CARGO_TARGET_DIR=${CMAKE_CURRENT_BINARY_DIR}/peparse
        ${RAVEN_CARGO} build --locked --release --lib --manifest-path ${RAVEN_NATIVE_DIR}/peparse/Cargo.toml
    DEPENDS ${RAVEN_PEPARSE_SOURCES} ${RAVEN_NATIVE_DIR}/peparse/Cargo.toml ${RAVEN_NATIVE_DIR}/peparse/Cargo.lock
    VERBATIM)
add_custom_target(raven_translate_peparse DEPENDS ${RAVEN_PEPARSE_LIBRARY})

# The PE parser is OS-neutral; LoadedImage is not (memfd, 4 KiB pages), so only the parser comes along.
add_library(raven_translate_pe STATIC ${RAVEN_NATIVE_DIR}/pe/pe.cpp ${RAVEN_NATIVE_DIR}/pe/resources.cpp)
target_include_directories(raven_translate_pe PUBLIC ${RAVEN_NATIVE_DIR})
add_dependencies(raven_translate_pe raven_translate_peparse)
target_link_libraries(raven_translate_pe PUBLIC ${RAVEN_PEPARSE_LIBRARY})
add_library(raven_translate_test_process STATIC test_process.cpp)
target_link_libraries(raven_translate_test_process PUBLIC raven_translate raven_translate_pe)

# The guest programs the tests run, built as Raven's own build builds them (native/CMakeLists.txt, scripts/provision-fixtures.py).
find_program(RAVEN_MINGW64 x86_64-w64-mingw32-clang REQUIRED)
set(GUEST ${CMAKE_CURRENT_BINARY_DIR}/guest)
file(MAKE_DIRECTORY ${GUEST})
add_custom_command(OUTPUT ${GUEST}/return-73.exe
    COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -DRAVEN_RETURN_STATUS=73 -Wl,--entry,raven_entry,--no-insert-timestamp
        -o ${GUEST}/return-73.exe ${RAVEN_TESTDATA}/native_loader/return_client.c
    DEPENDS ${RAVEN_TESTDATA}/native_loader/return_client.c VERBATIM)
add_custom_command(OUTPUT ${GUEST}/entry.exe
    COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -Wl,--entry,raven_entry,--no-insert-timestamp
        -o ${GUEST}/entry.exe ${RAVEN_TESTDATA}/native_cpu/entry.c
    DEPENDS ${RAVEN_TESTDATA}/native_cpu/entry.c VERBATIM)
add_custom_command(OUTPUT ${GUEST}/startup.exe
    COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -Wl,--entry,entry,--no-insert-timestamp
        -o ${GUEST}/startup.exe ${RAVEN_TESTDATA}/benchmark/startup.c -lkernel32
    DEPENDS ${RAVEN_TESTDATA}/benchmark/startup.c VERBATIM)
add_custom_command(OUTPUT ${GUEST}/arguments.exe
    COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -Wl,--entry,raven_entry,--image-base,0x18e000000
        -o ${GUEST}/arguments.exe ${RAVEN_TESTDATA}/native_loader/arguments_client.c -lkernel32
    DEPENDS ${RAVEN_TESTDATA}/native_loader/arguments_client.c VERBATIM)
add_custom_command(OUTPUT ${GUEST}/api_loop.exe
    COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -Wl,--entry,raven_entry,--image-base,0x187000000
        -o ${GUEST}/api_loop.exe ${RAVEN_TESTDATA}/native_cpu/api_loop.c -lkernel32
    DEPENDS ${RAVEN_TESTDATA}/native_cpu/api_loop.c VERBATIM)
add_custom_command(OUTPUT ${GUEST}/rewrite.exe
    COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -Wl,--entry,raven_entry,--no-insert-timestamp
        -o ${GUEST}/rewrite.exe ${CMAKE_CURRENT_SOURCE_DIR}/testdata/rewrite_client.c
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/testdata/rewrite_client.c VERBATIM)
# The integer workloads every engine runs in the Linux arm64 comparison with FEX (testdata/workloads.c).
set(GUEST_WORKLOADS "")
foreach(WORKLOAD crc32 fnv histogram)
    string(TOUPPER ${WORKLOAD} WORKLOAD_DEFINE)
    add_custom_command(OUTPUT ${GUEST}/${WORKLOAD}.exe
        COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -DWORKLOAD_${WORKLOAD_DEFINE}
            -Wl,--entry,raven_entry,--no-insert-timestamp -o ${GUEST}/${WORKLOAD}.exe ${CMAKE_CURRENT_SOURCE_DIR}/testdata/workloads.c
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/testdata/workloads.c VERBATIM)
    list(APPEND GUEST_WORKLOADS ${GUEST}/${WORKLOAD}.exe)
endforeach()
set(GUEST_PROGRAMS ${GUEST}/return-73.exe ${GUEST}/entry.exe ${GUEST}/startup.exe ${GUEST}/arguments.exe ${GUEST}/api_loop.exe
    ${GUEST}/rewrite.exe ${GUEST_WORKLOADS})
add_custom_target(translate_guests ALL DEPENDS ${GUEST_PROGRAMS})

# The decoder's oracle: LLVM's disassembly of random instances, random bytes, the guest programs and, where it is installed, the
# Notepad++ x64 build the port tests with.
set(RAVEN_CORPUS_IMAGES "" CACHE STRING "More x64 PE files whose code the decoder is checked against")
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86_corpus.txt
    COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/x86_corpus.py ${RAVEN_MINGW64} ${RAVEN_OBJDUMP}
        ${CMAKE_CURRENT_BINARY_DIR}/x86_corpus.txt ${GUEST_PROGRAMS} ${RAVEN_CORPUS_IMAGES}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/x86_corpus.py ${GUEST_PROGRAMS} VERBATIM)
add_custom_target(x86_corpus ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/x86_corpus.txt)

add_executable(x86_decoder_test x86_decoder_test.cpp)
target_link_libraries(x86_decoder_test PRIVATE raven_translate)
add_dependencies(x86_decoder_test x86_corpus)
add_test(NAME translate_x86_decoder COMMAND x86_decoder_test ${CMAKE_CURRENT_BINARY_DIR}/x86_corpus.txt)
set_tests_properties(translate_x86_decoder PROPERTIES TIMEOUT 120)

# The emitter's oracle: the host assembler and LLVM's disassembler read the same instructions the emitter encodes.
add_executable(a64_emitter_test a64_emitter_test.cpp)
target_link_libraries(a64_emitter_test PRIVATE raven_translate)
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/a64_cases.txt
    COMMAND a64_emitter_test --assembly ${CMAKE_CURRENT_BINARY_DIR}/a64_cases.S
    COMMAND ${CMAKE_C_COMPILER} -c -march=armv8.4-a+lse+rcpc+flagm -o ${CMAKE_CURRENT_BINARY_DIR}/a64_cases.o
        ${CMAKE_CURRENT_BINARY_DIR}/a64_cases.S
    COMMAND ${RAVEN_OBJDUMP} -d ${CMAKE_CURRENT_BINARY_DIR}/a64_cases.o > ${CMAKE_CURRENT_BINARY_DIR}/a64_cases.txt
    DEPENDS a64_emitter_test VERBATIM)
add_custom_target(a64_cases ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/a64_cases.txt)
add_test(NAME translate_a64_emitter COMMAND a64_emitter_test ${CMAKE_CURRENT_BINARY_DIR}/a64_cases.txt)
set_tests_properties(translate_a64_emitter PROPERTIES TIMEOUT 30)

# What CPUID and XGETBV tell translated code (cpuid_check.h); also run in a vCPU by native/hvf's hvf_cpuid_test. This test and the three
# after it return 77 on a CPU without FEAT_AFP, where a runtime refuses to start in this process.
add_executable(cpuid_test cpuid_test.cpp)
target_link_libraries(cpuid_test PRIVATE raven_translate)
add_test(NAME translate_cpuid COMMAND cpuid_test)
# xsave and xrstor (xsave.h), which come with AVX.
add_executable(xsave_test xsave_test.cpp)
target_link_libraries(xsave_test PRIVATE raven_translate)
add_test(NAME translate_xsave COMMAND xsave_test)
set_tests_properties(translate_cpuid PROPERTIES TIMEOUT 30)

add_executable(runtime_test runtime_test.cpp)
target_link_libraries(runtime_test PRIVATE raven_translate_test_process)
add_dependencies(runtime_test translate_guests)
add_test(NAME translate_runtime COMMAND runtime_test ${GUEST})
set_tests_properties(translate_runtime PROPERTIES TIMEOUT 60)
# Guest memory accesses that fault, one of every shape in the decoder's corpus and among all opcodes, held to what an x86 CPU says of each
# (testdata/x86_fault_access.txt); also run in a vCPU by native/hvf's hvf_memory_fault_test.
add_executable(memory_fault_test memory_fault_test.cpp)
target_link_libraries(memory_fault_test PRIVATE raven_translate)
add_dependencies(memory_fault_test x86_corpus)
add_test(NAME translate_memory_fault COMMAND memory_fault_test ${CMAKE_CURRENT_BINARY_DIR}/x86_corpus.txt
    ${CMAKE_CURRENT_SOURCE_DIR}/testdata/x86_fault_access.txt)
set_tests_properties(translate_memory_fault PROPERTIES TIMEOUT 120)
set_tests_properties(translate_cpuid translate_xsave translate_runtime translate_memory_fault PROPERTIES SKIP_RETURN_CODE 77)

# The translator's semantics against an x86-64 CPU: on a Mac, Rosetta runs the x86-64 build of the oracle, held to an x86 CPU where
# Rosetta differs (testdata/x86_silicon.txt); also run in a vCPU by native/hvf's hvf_integer_test. Elsewhere this needs an x86-64
# machine or emulator to produce the results file, and is not built.
if(APPLE)
    set(SEMANTICS ${CMAKE_CURRENT_BINARY_DIR}/semantics)
    file(MAKE_DIRECTORY ${SEMANTICS})
    add_custom_command(OUTPUT ${SEMANTICS}/x86_semantics_cases.s ${SEMANTICS}/x86_semantics_cases.h
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/x86_semantics.py ${SEMANTICS}/x86_semantics_cases.s
            ${SEMANTICS}/x86_semantics_cases.h
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/x86_semantics.py VERBATIM)
    add_custom_command(OUTPUT ${SEMANTICS}/oracle.bin
        COMMAND ${CMAKE_C_COMPILER} -arch x86_64 -O1 -I ${SEMANTICS} -o ${SEMANTICS}/x86_semantics_oracle
            ${CMAKE_CURRENT_SOURCE_DIR}/x86_semantics_oracle.c ${SEMANTICS}/x86_semantics_cases.s
        COMMAND ${SEMANTICS}/x86_semantics_oracle ${SEMANTICS}/oracle.bin
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/x86_semantics_oracle.c ${SEMANTICS}/x86_semantics_cases.s ${SEMANTICS}/x86_semantics_cases.h
        VERBATIM)
    add_custom_target(x86_semantics_oracle ALL DEPENDS ${SEMANTICS}/oracle.bin)
    add_executable(x86_semantics_test x86_semantics_test.cpp)
    target_link_libraries(x86_semantics_test PRIVATE raven_translate)
    add_dependencies(x86_semantics_test x86_semantics_oracle)
    add_test(NAME translate_x86_semantics COMMAND x86_semantics_test ${SEMANTICS}/oracle.bin
        ${CMAKE_CURRENT_SOURCE_DIR}/testdata/x86_silicon.txt)
    set_tests_properties(translate_x86_semantics PROPERTIES TIMEOUT 120)

    # The same for SSE and SSE2 (x86_sse.py): also run in a vCPU by native/hvf's hvf_sse_test, which reads sse_oracle.bin.
    add_custom_command(OUTPUT ${SEMANTICS}/x86_sse_cases.s ${SEMANTICS}/x86_sse_cases.h
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/x86_sse.py ${SEMANTICS}/x86_sse_cases.s ${SEMANTICS}/x86_sse_cases.h
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/x86_sse.py VERBATIM)
    add_custom_command(OUTPUT ${SEMANTICS}/sse_oracle.bin
        COMMAND ${CMAKE_C_COMPILER} -arch x86_64 -O1 -I ${SEMANTICS} -o ${SEMANTICS}/x86_sse_oracle
            ${CMAKE_CURRENT_SOURCE_DIR}/x86_sse_oracle.c ${SEMANTICS}/x86_sse_cases.s
        COMMAND ${SEMANTICS}/x86_sse_oracle ${SEMANTICS}/sse_oracle.bin
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/x86_sse_oracle.c ${SEMANTICS}/x86_sse_cases.s ${SEMANTICS}/x86_sse_cases.h VERBATIM)
    add_custom_target(x86_sse_oracle ALL DEPENDS ${SEMANTICS}/sse_oracle.bin)
    add_executable(x86_sse_test x86_sse_test.cpp)
    target_link_libraries(x86_sse_test PRIVATE raven_translate)
    add_dependencies(x86_sse_test x86_sse_oracle)
    add_test(NAME translate_x86_sse COMMAND x86_sse_test ${SEMANTICS}/sse_oracle.bin)
    set_tests_properties(translate_x86_sse PROPERTIES TIMEOUT 120)

    # The same for AVX, AVX2 and FMA3 (x86_avx.py), held to an x86 CPU where Rosetta differs (testdata/x86_avx_silicon.txt); also
    # run in a vCPU by native/hvf's hvf_avx_test.
    add_custom_command(OUTPUT ${SEMANTICS}/x86_avx_cases.s ${SEMANTICS}/x86_avx_cases.h
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/x86_avx.py ${SEMANTICS}/x86_avx_cases.s ${SEMANTICS}/x86_avx_cases.h
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/x86_avx.py ${CMAKE_CURRENT_SOURCE_DIR}/x86_sse.py VERBATIM)
    add_custom_command(OUTPUT ${SEMANTICS}/avx_oracle.bin
        COMMAND ${CMAKE_C_COMPILER} -arch x86_64 -O1 -I ${SEMANTICS} -o ${SEMANTICS}/x86_avx_oracle
            ${CMAKE_CURRENT_SOURCE_DIR}/x86_avx_oracle.c ${SEMANTICS}/x86_avx_cases.s
        COMMAND ${SEMANTICS}/x86_avx_oracle ${SEMANTICS}/avx_oracle.bin
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/x86_avx_oracle.c ${SEMANTICS}/x86_avx_cases.s ${SEMANTICS}/x86_avx_cases.h VERBATIM)
    add_custom_target(x86_avx_oracle ALL DEPENDS ${SEMANTICS}/avx_oracle.bin)
    add_executable(x86_avx_test x86_avx_test.cpp)
    target_link_libraries(x86_avx_test PRIVATE raven_translate)
    add_dependencies(x86_avx_test x86_avx_oracle)
    add_test(NAME translate_x86_avx COMMAND x86_avx_test ${SEMANTICS}/avx_oracle.bin
        ${CMAKE_CURRENT_SOURCE_DIR}/testdata/x86_avx_silicon.txt)
    set_tests_properties(translate_x86_avx PROPERTIES TIMEOUT 120)

    # The same for x87 (x87.py), held to an x86 CPU where Rosetta differs (testdata/x87_silicon.txt); also run in a vCPU by
    # native/hvf's hvf_x87_test.
    add_custom_command(OUTPUT ${SEMANTICS}/x87_cases.s ${SEMANTICS}/x87_cases.h
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/x87.py ${SEMANTICS}/x87_cases.s ${SEMANTICS}/x87_cases.h
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/x87.py VERBATIM)
    add_custom_command(OUTPUT ${SEMANTICS}/x87_oracle.bin
        COMMAND ${CMAKE_C_COMPILER} -arch x86_64 -O1 -I ${SEMANTICS} -o ${SEMANTICS}/x87_oracle ${CMAKE_CURRENT_SOURCE_DIR}/x87_oracle.c
            ${SEMANTICS}/x87_cases.s
        COMMAND ${SEMANTICS}/x87_oracle ${SEMANTICS}/x87_oracle.bin
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/x87_oracle.c ${SEMANTICS}/x87_cases.s ${SEMANTICS}/x87_cases.h VERBATIM)
    add_custom_target(x87_oracle ALL DEPENDS ${SEMANTICS}/x87_oracle.bin)
    add_executable(x87_test x87_test.cpp)
    target_link_libraries(x87_test PRIVATE raven_translate)
    add_dependencies(x87_test x87_oracle)
    add_test(NAME translate_x87 COMMAND x87_test ${SEMANTICS}/x87_oracle.bin ${CMAKE_CURRENT_SOURCE_DIR}/testdata/x87_silicon.txt)
    set_tests_properties(translate_x87 PROPERTIES TIMEOUT 120)
    # The measurements of docs/macos/x87.md (x87_measure ORACLE SILICON --doubles or --core-time): a build of the library whose x87
    # core can do its arithmetic in doubles. Not a test, and not what the runtime links.
    add_library(raven_translate_x87_doubles STATIC EXCLUDE_FROM_ALL ${RAVEN_TRANSLATE_SOURCES})
    add_dependencies(raven_translate_x87_doubles raven_guest_core)
    target_include_directories(raven_translate_x87_doubles PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} PRIVATE ${GUEST_CORE})
    target_compile_definitions(raven_translate_x87_doubles PUBLIC RAVEN_X87_DOUBLES=1)
    add_executable(x87_measure EXCLUDE_FROM_ALL x87_test.cpp)
    target_link_libraries(x87_measure PRIVATE raven_translate_x87_doubles)

    # entry.c's loop as a native arm64 program and as an x86-64 one Rosetta runs, for translate_bench to be compared with.
    add_executable(bench_entry_native bench_entry_host.c ${RAVEN_TESTDATA}/native_cpu/entry.c)
    target_compile_options(bench_entry_native PRIVATE -O2)
    add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/bench_entry_rosetta
        COMMAND ${CMAKE_C_COMPILER} -arch x86_64 -O2 -o ${CMAKE_CURRENT_BINARY_DIR}/bench_entry_rosetta
            ${CMAKE_CURRENT_SOURCE_DIR}/bench_entry_host.c ${RAVEN_TESTDATA}/native_cpu/entry.c
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/bench_entry_host.c ${RAVEN_TESTDATA}/native_cpu/entry.c VERBATIM)
    add_custom_target(bench_entry_rosetta_program ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/bench_entry_rosetta)
endif()

add_executable(translate_bench translate_bench.cpp)
target_link_libraries(translate_bench PRIVATE raven_translate_test_process)
add_dependencies(translate_bench translate_guests)
