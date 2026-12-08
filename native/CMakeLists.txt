# The PE reader (native/peparse), in Rust: cargo builds the static library raven_pe reads files through.
find_program(RAVEN_CARGO cargo REQUIRED)
file(GLOB RAVEN_PEPARSE_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/peparse/src/*.rs)
set(RAVEN_PEPARSE_LIBRARY ${CMAKE_CURRENT_BINARY_DIR}/peparse/release/libraven_peparse.a)
add_custom_command(OUTPUT ${RAVEN_PEPARSE_LIBRARY}
    COMMAND ${CMAKE_COMMAND} -E env CARGO_TARGET_DIR=${CMAKE_CURRENT_BINARY_DIR}/peparse
        ${RAVEN_CARGO} build --locked --release --lib --manifest-path ${CMAKE_CURRENT_SOURCE_DIR}/peparse/Cargo.toml
    DEPENDS ${RAVEN_PEPARSE_SOURCES} ${CMAKE_CURRENT_SOURCE_DIR}/peparse/Cargo.toml ${CMAKE_CURRENT_SOURCE_DIR}/peparse/Cargo.lock
    VERBATIM)
add_custom_target(raven_peparse_library DEPENDS ${RAVEN_PEPARSE_LIBRARY})
add_library(raven_peparse STATIC IMPORTED)
set_target_properties(raven_peparse PROPERTIES IMPORTED_LOCATION ${RAVEN_PEPARSE_LIBRARY} INTERFACE_LINK_LIBRARIES "pthread;dl;m")
add_dependencies(raven_peparse raven_peparse_library)

add_library(raven_pe STATIC pe/pe.cpp pe/loaded_image.cpp pe/module_set.cpp pe/resources.cpp)
target_include_directories(raven_pe PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(raven_pe PRIVATE -Wall -Wextra -Wpedantic -Wconversion)
add_dependencies(raven_pe raven_peparse_library)
target_link_libraries(raven_pe PUBLIC raven_peparse)

add_library(raven_pixels STATIC graphics/icon_bitmap.cpp graphics/icon_group.cpp graphics/stretch.cpp)
target_include_directories(raven_pixels PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(raven_pixels PRIVATE -Wall -Wextra -Wpedantic -Wconversion)
add_executable(icon_bitmap_test graphics/icon_bitmap_test.cpp)
target_link_libraries(icon_bitmap_test PRIVATE raven_pixels raven_pe)
add_test(NAME native_icon_dib_contract COMMAND icon_bitmap_test
    ${RAVEN_TESTDATA_DIR}/npp/notepad++.exe ${CMAKE_CURRENT_BINARY_DIR}/icon-output)
set_tests_properties(native_icon_dib_contract PROPERTIES TIMEOUT 30)
add_executable(icon_group_test graphics/icon_group_test.cpp)
target_link_libraries(icon_group_test PRIVATE raven_pixels raven_pe)
add_test(NAME native_icon_group_contract COMMAND icon_group_test ${RAVEN_TESTDATA_DIR}/npp/notepad++.exe)
set_tests_properties(native_icon_group_contract PROPERTIES TIMEOUT 30)
add_executable(stretch_test graphics/stretch_test.cpp)
target_include_directories(stretch_test PRIVATE ${PROJECT_SOURCE_DIR}/testdata/native_loader)
target_link_libraries(stretch_test PRIVATE raven_pixels)
add_test(NAME native_blackonwhite_contract COMMAND stretch_test
    ${RAVEN_TESTDATA_DIR}/native_loader/blackonwhite_reference.bin)
set_tests_properties(native_blackonwhite_contract PROPERTIES TIMEOUT 30)

add_library(raven_shader STATIC shader/dxbc.cpp shader/hlsl_lexer.cpp shader/hlsl_parser.cpp shader/hlsl_codegen.cpp
    shader/hlsl_compile.cpp shader/d3dbc.cpp shader/hlsl_effect.cpp shader/hlsl_effect9.cpp shader/hlsl_legacy.cpp shader/sm4.cpp shader/link.cpp)
target_include_directories(raven_shader PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(raven_shader PRIVATE -Wall -Wextra)
add_executable(hlsl_compile_test shader/hlsl_compile_test.cpp)
target_link_libraries(hlsl_compile_test PRIVATE raven_shader)
add_test(NAME native_hlsl_compiler COMMAND hlsl_compile_test ${PROJECT_SOURCE_DIR}/testdata/hlsl ${CMAKE_CURRENT_BINARY_DIR}/hlsl-output)
add_executable(shader_link_test shader/link_test.cpp)
target_link_libraries(shader_link_test PRIVATE raven_shader)
add_test(NAME native_shader_link COMMAND shader_link_test)
set_tests_properties(native_hlsl_compiler PROPERTIES TIMEOUT 120)

# The manifest of lavapipe, the software Vulkan driver tests run on: lvp_icd.json on Debian and Ubuntu, lvp_icd.x86_64.json on
# Fedora and Arch.
find_file(RAVEN_LAVAPIPE_ICD NAMES lvp_icd.json lvp_icd.x86_64.json PATHS /usr/share/vulkan/icd.d NO_DEFAULT_PATH)
# The Khronos validation layer: the tests that need the driver's calls checked run only where it is installed.
find_file(RAVEN_VULKAN_VALIDATION_LAYER VkLayer_khronos_validation.json PATHS /usr/share/vulkan/explicit_layer.d NO_DEFAULT_PATH)
find_package(PNG 1.6.59 QUIET)
find_package(OpenSSL QUIET)
find_package(Freetype QUIET)
if(PNG_FOUND)
    target_sources(raven_pixels PRIVATE graphics/png_codec.cpp)
    target_compile_definitions(raven_pixels PUBLIC RAVEN_PNG=1)
    target_link_libraries(raven_pixels PUBLIC PNG::PNG)
    add_executable(png_codec_test graphics/png_codec_test.cpp)
    target_link_libraries(png_codec_test PRIVATE raven_pixels raven_pe)
    add_test(NAME native_png_codec_contract COMMAND png_codec_test
        ${RAVEN_TESTDATA_DIR}/npp/notepad++.exe ${CMAKE_CURRENT_BINARY_DIR}/png-output)
    set_tests_properties(native_png_codec_contract PROPERTIES TIMEOUT 30)
else()
    # Tests that decode PNG images need libpng 1.6.59 or newer; without it they are not built, so say so instead of staying silent.
    message(WARNING "libpng 1.6.59 or newer not found: PNG decoding and the tests that depend on it are disabled. "
        "Run scripts/provision-libpng.py and configure with the PNG_LIBRARY_RELEASE and PNG_PNG_INCLUDE_DIR it prints.")
    add_test(NAME native_png_dependent_tests_unavailable COMMAND ${CMAKE_COMMAND} -E echo
        "libpng 1.6.59 or newer is missing: PNG-dependent tests were not built (see scripts/provision-libpng.py)")
    set_tests_properties(native_png_dependent_tests_unavailable PROPERTIES SKIP_REGULAR_EXPRESSION "libpng 1.6.59 or newer is missing")
endif()

# The runtime, and the raven command that runs it: a launcher with nothing but the C library, which asks a warm host for a start before
# the runtime and the system libraries it links are loaded (nt/warm_host.h).
add_executable(raven-runtime main.cpp)
target_link_libraries(raven-runtime PRIVATE raven_pe)
add_executable(raven launcher.cpp nt/warm_client.cpp)
# Linked statically where the toolchain can, as loading the C++ library is a share of a warm start; the sanitizers need it shared.
include(CheckCXXSourceCompiles)
set(CMAKE_REQUIRED_LINK_OPTIONS -static)
check_cxx_source_compiles("#include <string>\nint main(int count, char **) { return int(std::to_string(count).size()); }" RAVEN_STATIC_LAUNCHER)
unset(CMAKE_REQUIRED_LINK_OPTIONS)
if(RAVEN_STATIC_LAUNCHER AND NOT RAVEN_SANITIZERS)
    target_link_options(raven PRIVATE -static)
endif()
add_dependencies(raven raven-runtime)

add_executable(pe_test pe/pe_test.cpp)
target_link_libraries(pe_test PRIVATE raven_pe)
add_test(NAME pe_contracts COMMAND pe_test)
set_tests_properties(pe_contracts PROPERTIES TIMEOUT 10)

add_executable(module_set_test pe/module_set_test.cpp)
target_link_libraries(module_set_test PRIVATE raven_pe)
add_test(NAME module_set_contracts COMMAND module_set_test)
set_tests_properties(module_set_contracts PROPERTIES TIMEOUT 10)

if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$")
    enable_language(ASM)
    add_executable(raven-bootstrap cpu/bootstrap.S cpu/bootstrap_gate.S)
    target_compile_options(raven-bootstrap PRIVATE -fno-sanitize=all)
    target_link_options(raven-bootstrap PRIVATE -fno-sanitize=all -nostdlib -static
        -Wl,-no-pie,-Ttext-segment=0x700000000000,-e,_start,--build-id=none)
    add_library(raven_cpu STATIC cpu/native_cpu.cpp cpu/linux_reach.cpp cpu/gates.S cpu/preludes.S cpu/agent.S cpu/agent_tasks.cpp nt/normalization.cpp nt/environment.cpp nt/system.cpp nt/firmware.cpp nt/interfaces.cpp nt/providers.cpp nt/audio_engine.cpp nt/audio_service.cpp nt/link_service.cpp nt/wma_decoder.cpp nt/wma_service.cpp nt/warm_host.cpp nt/warm_client.cpp nt/event_pulse.cpp nt/api.cpp nt/unwind.cpp nt/seh.cpp nt/apiset.cpp nt/system_exports.cpp nt/text.cpp nt/paths.cpp nt/file_api.cpp nt/ansi_api.cpp nt/shlwapi_api.cpp nt/registry_api.cpp nt/shell_api.cpp nt/platform_api.cpp nt/hash.cpp nt/version_api.cpp nt/system_api.cpp nt/process_api.cpp nt/actctx.cpp nt/security_api.cpp nt/access_token.cpp nt/event.cpp nt/guest_events.cpp nt/mutex.cpp nt/child_api.cpp nt/child_process.cpp nt/winsock_api.cpp nt/host_api.cpp nt/pipe.cpp nt/job_api.cpp nt/wave_api.cpp nt/mmio_api.cpp nt/inherit.cpp nt/handle_channel.cpp nt/elevation.cpp nt/snapshot.cpp nt/apps.cpp nt/sandbox.cpp nt/sandbox_api.cpp nt/confine.cpp nt/restart.cpp nt/service_api.cpp nt/crypt32_api.cpp nt/bcrypt_api.cpp nt/authenticode.cpp nt/process_info_api.cpp nt/font_service.cpp nt/shader_service.cpp nt/canvas_service.cpp nt/sync_api.cpp nt/threads.cpp nt/vulkan_inprocess.cpp nt/gpu_share.cpp nt/d3dkmt_api.cpp nt/thread_api.cpp nt/text_api.cpp nt/console.cpp nt/console_api.cpp nt/memory_api.cpp nt/guest_allocator.cpp nt/unload_trace.cpp nt/module_api.cpp nt/loader.cpp nt/tls.cpp nt/exceptions.cpp nt/resources.cpp nt/memory.cpp nt/objects.cpp nt/object_api.cpp nt/heap.cpp desktop/objects.cpp desktop/nonclient.cpp desktop/api.cpp desktop/surface.cpp desktop/windows.cpp desktop/system.cpp desktop/user_api.cpp desktop/window_manager.cpp desktop/window_ansi.cpp desktop/menu_manager.cpp desktop/shared_pixels.cpp desktop/foreign_surface.cpp desktop/user_ext.cpp desktop/send_input.cpp desktop/scrollbar.cpp desktop/window_long.cpp desktop/child_frame.cpp desktop/gdi.cpp desktop/gdi_api.cpp desktop/gdi_text.cpp desktop/theme.cpp nt/alpc_api.cpp)
    target_sources(raven_cpu PRIVATE nt/msix.cpp)
    target_include_directories(raven_cpu PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    set(NLS_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/upstream/windows-codepages)
    file(SHA256 ${NLS_SOURCE}/c_1252.txt NLS_TEXT_HASH)
    if(NOT NLS_TEXT_HASH STREQUAL "d606b8bf22f35178703d201cf81c45783bc211f0437f0d17db61c13fe53f1c69")
        message(FATAL_ERROR "Pinned CP1252 data differs")
    endif()
    file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/nls-generated)
    add_executable(raven-nls-tables nt/nls_tables.cpp)
    add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/nls-generated/nls-cp1252.h
        COMMAND raven-nls-tables ${NLS_SOURCE}/c_1252.txt ${CMAKE_CURRENT_BINARY_DIR}/nls-generated/c_1252.nls
        COMMAND ${CMAKE_COMMAND} -DINPUT=${CMAKE_CURRENT_BINARY_DIR}/nls-generated/c_1252.nls
            -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/nls-generated/nls-cp1252.h -P ${NLS_SOURCE}/embed.cmake
        DEPENDS raven-nls-tables ${NLS_SOURCE}/c_1252.txt ${NLS_SOURCE}/embed.cmake VERBATIM)
    # The other Windows single-byte code pages, which rich text and ANSI programs written for other regions convert through.
    set(NLS_SINGLE_BYTE_PAGES 1250 1251 1253 1254 1255 1256 1257 1258)
    set(NLS_SINGLE_BYTE_HASHES
        d6479e3a622ae1c80eced54ce11551f6e7bf40f68d1f45ba54fb274a5e9c592e 7ced69ac085f129fc0ba78f847d0519bc47092c1625a33e35828bfed4972005a
        15a6b99022011f70fad05221d7be4c6fccc5213bf7c75c7146bb565808e6c8d9 736c96e1f8135e7db4bec13517193ba42a81f773e6aa94df1b50c0ca25e02549
        e73e5fcf861fc9612688dc5abc11c348a998aa9e64420b296bb9b5c6990fa3d8 554a127084d0d30e94fc6f9b2d21c616900c78bde9498c7e4bdc14ae1e4a83bf
        efbee49b9e1094a46adc96ad8149d989aa5ab3e2c0fbaf1564516da9b49f42ab 6956c82004b36fbf480aeeba541e0abbe329a2c42964353e4e54baf1d227242b)
    set(NLS_SINGLE_BYTE_TEXTS "")
    foreach(PAGE HASH IN ZIP_LISTS NLS_SINGLE_BYTE_PAGES NLS_SINGLE_BYTE_HASHES)
        file(SHA256 ${NLS_SOURCE}/c_${PAGE}.txt PAGE_HASH)
        if(NOT PAGE_HASH STREQUAL HASH)
            message(FATAL_ERROR "Pinned code page ${PAGE} data differs")
        endif()
        list(APPEND NLS_SINGLE_BYTE_TEXTS ${NLS_SOURCE}/c_${PAGE}.txt)
    endforeach()
    # The OEM pages of a console: Unicode's tables as published.
    set(NLS_OEM_PAGES 437 850)
    set(NLS_OEM_HASHES 6bad4dabcdf5940227c7d81fab130dcb18a77850b5d79de28b5dc4e047b0aaac ffdcc3c1c72f1aef600a63547100ef3dc452a09ad84923d382085519751c7479)
    foreach(PAGE HASH IN ZIP_LISTS NLS_OEM_PAGES NLS_OEM_HASHES)
        file(SHA256 ${NLS_SOURCE}/CP${PAGE}.TXT PAGE_HASH)
        if(NOT PAGE_HASH STREQUAL HASH)
            message(FATAL_ERROR "Pinned Unicode code page ${PAGE} differs")
        endif()
        list(APPEND NLS_SINGLE_BYTE_TEXTS ${NLS_SOURCE}/CP${PAGE}.TXT)
    endforeach()
    list(APPEND NLS_SINGLE_BYTE_PAGES ${NLS_OEM_PAGES})
    list(JOIN NLS_SINGLE_BYTE_PAGES "," NLS_SINGLE_BYTE_ARGUMENT)
    add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/nls-generated/nls-sbcs.h
        COMMAND ${CMAKE_COMMAND} -DSOURCE=${NLS_SOURCE} -DPAGES=${NLS_SINGLE_BYTE_ARGUMENT}
            -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/nls-generated/nls-sbcs.h -P ${NLS_SOURCE}/sbcs.cmake
        DEPENDS ${NLS_SINGLE_BYTE_TEXTS} ${NLS_SOURCE}/sbcs.cmake VERBATIM)
    # The Windows double-byte pages: Japanese, Simplified Chinese, Korean and Traditional Chinese, from Unicode's best-fit tables.
    set(DBCS_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/upstream/windows-bestfit)
    set(NLS_DOUBLE_BYTE_PAGES 932 936 949 950)
    set(NLS_DOUBLE_BYTE_HASHES
        1b272514615653acd8031a22ea7fd2229a2b517afed26af606e8e2b5cbe85408 fceff446a5a8e70b9543c9a659757e6a36278101033900b879d99415303a8687
        41cb5a618fd0a6ba859d8ba78e3621573700426ea5da67cd680855b3d3a7de73 2fe67e3872ede8eb2358c4ca084146dcb5b88b6ac71e640d262785c40bc3fa59)
    set(NLS_DOUBLE_BYTE_TEXTS "")
    foreach(PAGE HASH IN ZIP_LISTS NLS_DOUBLE_BYTE_PAGES NLS_DOUBLE_BYTE_HASHES)
        file(SHA256 ${DBCS_SOURCE}/bestfit${PAGE}.txt PAGE_HASH)
        if(NOT PAGE_HASH STREQUAL HASH)
            message(FATAL_ERROR "Pinned Unicode code page ${PAGE} differs")
        endif()
        list(APPEND NLS_DOUBLE_BYTE_TEXTS ${DBCS_SOURCE}/bestfit${PAGE}.txt)
    endforeach()
    add_executable(raven-dbcs-tables nt/dbcs_tables.cpp)
    add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/nls-generated/nls-dbcs.h
        COMMAND raven-dbcs-tables ${CMAKE_CURRENT_BINARY_DIR}/nls-generated/nls-dbcs.h ${NLS_DOUBLE_BYTE_TEXTS}
        DEPENDS raven-dbcs-tables ${NLS_DOUBLE_BYTE_TEXTS} VERBATIM)
    # The case tables of l_intl.nls, which the .NET Framework 2.0 runtime maps from the system directory of either width.
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_FOUND)
        add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/l_intl.nls ${CMAKE_CURRENT_BINARY_DIR}/x86/l_intl.nls
            COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/generate-intl-nls.py ${CMAKE_CURRENT_BINARY_DIR}/l_intl.nls
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
            COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_BINARY_DIR}/l_intl.nls ${CMAKE_CURRENT_BINARY_DIR}/x86/l_intl.nls
            DEPENDS ${PROJECT_SOURCE_DIR}/scripts/generate-intl-nls.py VERBATIM)
        add_custom_target(intl_nls ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/l_intl.nls ${CMAKE_CURRENT_BINARY_DIR}/x86/l_intl.nls)
        # The runtime's Windows Runtime metadata, which prefixes keep in System32\WinMetadata for .NET programs that call the Windows Runtime.
        add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/WinMetadata/Windows.winmd
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/WinMetadata
            COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/scripts/generate-winmd.py ${PROJECT_SOURCE_DIR}/native/guest/raven-winmd/windows.types
                ${CMAKE_CURRENT_BINARY_DIR}/WinMetadata/Windows.winmd
            DEPENDS ${PROJECT_SOURCE_DIR}/scripts/generate-winmd.py ${PROJECT_SOURCE_DIR}/native/guest/raven-winmd/windows.types VERBATIM)
        add_custom_target(windows_winmd ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/WinMetadata/Windows.winmd)
    endif()
    target_sources(raven_cpu PRIVATE nt/nls.cpp nt/multibyte.cpp nt/startup.cpp nt/launch.cpp nt/file.cpp nt/prefix.cpp nt/registry.cpp nt/advapi_api.cpp nt/msvcrt_api.cpp nt/profile_api.cpp nt/x86_process.cpp nt/x86_thread_api.cpp nt/x86_compat_api.cpp nt/x86_loader.cpp nt/x86_system_api.cpp nt/registry_words.cpp nt/x86_tls.cpp nt/x86_com.cpp nt/x86_dsound.cpp nt/x86_d3d9.cpp ${CMAKE_CURRENT_BINARY_DIR}/nls-generated/nls-cp1252.h
        ${CMAKE_CURRENT_BINARY_DIR}/nls-generated/nls-sbcs.h ${CMAKE_CURRENT_BINARY_DIR}/nls-generated/nls-dbcs.h)
    # The browser version of the runtime's WebView2 runtime, which the registry names and the runtime's folder carries: the Chromium
    # version of the page engine it draws with.
    file(READ ${PROJECT_SOURCE_DIR}/native/guest/raven-webengine/cef.json cef_manifest)
    string(JSON cef_release GET ${cef_manifest} version)
    string(REGEX REPLACE ".*chromium-" "" RAVEN_WEBVIEW_VERSION ${cef_release})
    target_compile_definitions(raven_cpu PRIVATE RAVEN_WEBVIEW_VERSION=u"${RAVEN_WEBVIEW_VERSION}")
    file(SHA256 ${CMAKE_CURRENT_SOURCE_DIR}/upstream/unicode/cp1252-decomposition.inc DECOMPOSITION_HASH)
    if(NOT DECOMPOSITION_HASH STREQUAL "dc36d1023c7fcd96043122aae2854b6f67febb7debfe4be8780aadbb5a9ba30b")
        message(FATAL_ERROR "Pinned CP1252 decompositions differ")
    endif()
    add_executable(authenticode_test nt/authenticode_test.cpp)
    target_link_libraries(authenticode_test PRIVATE raven_cpu)
    add_executable(launch_test nt/launch_test.cpp)
    target_link_libraries(launch_test PRIVATE raven_cpu)
    add_test(NAME native_launch_arguments_contract COMMAND launch_test)
    set_tests_properties(native_launch_arguments_contract PROPERTIES TIMEOUT 15)
    add_executable(clock_calibration_test nt/clock_calibration_test.cpp)
    target_link_libraries(clock_calibration_test PRIVATE raven_cpu)
    add_test(NAME native_clock_calibration COMMAND clock_calibration_test)
    add_executable(installer_name_test nt/installer_name_test.cpp)
    target_link_libraries(installer_name_test PRIVATE raven_cpu)
    target_include_directories(raven_cpu PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/nls-generated)
    add_executable(nls_test nt/nls_test.cpp)
    target_link_libraries(nls_test PRIVATE raven_cpu)
    add_test(NAME native_ansi_code_page COMMAND nls_test ${RAVEN_TESTDATA_DIR}/native_loader/cp1252_reference.bin)
    set_tests_properties(native_ansi_code_page PROPERTIES TIMEOUT 15)
    target_sources(raven_cpu PRIVATE desktop/brush.cpp desktop/bitblt.cpp)
    target_link_libraries(raven_cpu PUBLIC raven_pe raven_pixels raven_shader)
    # The waits on kernel objects (native/waits), in Rust: cargo builds the static library the host links.
    file(GLOB RAVEN_WAITS_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/waits/src/*.rs)
    set(RAVEN_WAITS_LIBRARY ${CMAKE_CURRENT_BINARY_DIR}/waits/release/libraven_waits.a)
    add_custom_command(OUTPUT ${RAVEN_WAITS_LIBRARY}
        COMMAND ${CMAKE_COMMAND} -E env CARGO_TARGET_DIR=${CMAKE_CURRENT_BINARY_DIR}/waits
            ${RAVEN_CARGO} build --locked --release --lib --manifest-path ${CMAKE_CURRENT_SOURCE_DIR}/waits/Cargo.toml
        DEPENDS ${RAVEN_WAITS_SOURCES} ${CMAKE_CURRENT_SOURCE_DIR}/waits/Cargo.toml ${CMAKE_CURRENT_SOURCE_DIR}/waits/Cargo.lock
        VERBATIM)
    add_custom_target(raven_waits_library DEPENDS ${RAVEN_WAITS_LIBRARY})
    add_library(raven_waits STATIC IMPORTED)
    set_target_properties(raven_waits PROPERTIES IMPORTED_LOCATION ${RAVEN_WAITS_LIBRARY}
        INTERFACE_INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/waits INTERFACE_LINK_LIBRARIES "pthread;dl;m")
    add_dependencies(raven_waits raven_waits_library)
    add_dependencies(raven_cpu raven_waits_library)
    target_link_libraries(raven_cpu PUBLIC raven_waits)
    # The certificate chain functions of crypt32 are answered by the host's X.509 verifier when OpenSSL is there.
    if(OPENSSL_FOUND)
        target_link_libraries(raven_cpu PUBLIC OpenSSL::Crypto)
        target_compile_definitions(raven_cpu PRIVATE RAVEN_OPENSSL=1)
        target_compile_definitions(authenticode_test PRIVATE RAVEN_OPENSSL=1)
        # The Schannel package of SSPI is a TLS client over the same library.
        target_sources(raven_cpu PRIVATE nt/schannel_api.cpp nt/ntlm.cpp)
        add_executable(ntlm_test nt/ntlm_test.cpp)
        target_link_libraries(ntlm_test PRIVATE raven_cpu)
        add_test(NAME native_ntlm_contract COMMAND ntlm_test)
        set_tests_properties(native_ntlm_contract PROPERTIES TIMEOUT 15)
        # WinINet's HTTP client uses it for HTTPS.
        target_sources(raven_cpu PRIVATE nt/wininet_api.cpp)
        target_link_libraries(raven_cpu PUBLIC OpenSSL::SSL)
    endif()
    # Font files are read and rasterized for the DirectWrite component with FreeType when it is there.
    if(FREETYPE_FOUND)
        target_link_libraries(raven_cpu PUBLIC Freetype::Freetype)
        # The Skia library that some programs link after it needs FreeType too; keep the library whatever the link order drops.
        target_link_options(raven_cpu INTERFACE LINKER:--no-as-needed)
        target_compile_definitions(raven_cpu PRIVATE RAVEN_FREETYPE=1)
    endif()
    set(RAVEN_SKIA_SOURCE "" CACHE PATH "Pinned Skia source directory")
    set(RAVEN_SKIA_LIBRARY "" CACHE FILEPATH "Font-enabled CPU Skia library")
    set(RAVEN_FONT_DIRECTORY "" CACHE PATH "Qualified regular font directory")
    if(RAVEN_SKIA_SOURCE OR RAVEN_SKIA_LIBRARY OR RAVEN_FONT_DIRECTORY)
        if(NOT EXISTS "${RAVEN_SKIA_SOURCE}/include/core/SkFont.h" OR NOT EXISTS "${RAVEN_SKIA_LIBRARY}" OR NOT IS_DIRECTORY "${RAVEN_FONT_DIRECTORY}")
            message(FATAL_ERROR "Skia text requires source, CPU library and qualified font directory")
        endif()
        set(FONT_FILES LiberationSans-Regular.ttf LiberationMono-Regular.ttf LiberationSerif-Regular.ttf)
        set(FONT_HASHES 075e71be4c58beda172ecb574a799308f04c3d054c6a5b7434954d3b0f1b28d8
            d18235f1e874771f4eaec3ddd6ddb4db849d334bdc6930c5c2185d9344834e62
            350f4ffd773cae53560c63dca3d89a5070595614fde12f772bf43feb63d81064 CACHE STRING "SHA-256 of the qualified Sans, Mono and Serif fonts")
        foreach(INDEX RANGE 0 2)
            list(GET FONT_FILES ${INDEX} FONT_FILE)
            list(GET FONT_HASHES ${INDEX} FONT_HASH)
            file(SHA256 "${RAVEN_FONT_DIRECTORY}/${FONT_FILE}" ACTUAL_FONT_HASH)
            if(NOT ACTUAL_FONT_HASH STREQUAL FONT_HASH)
                message(FATAL_ERROR "Qualified font checksum differs: ${FONT_FILE}")
            endif()
        endforeach()
        find_package(Freetype REQUIRED)
        find_package(Threads REQUIRED)
        # Skia's boolean path operations, which the CPU library is built without: the Direct2D component combines geometries with them.
        file(GLOB RAVEN_SKIA_PATHOPS ${RAVEN_SKIA_SOURCE}/src/pathops/*.cpp)
        add_library(raven_text STATIC graphics/text.cpp graphics/canvas.cpp ${RAVEN_SKIA_PATHOPS})
        set_source_files_properties(${RAVEN_SKIA_PATHOPS} PROPERTIES COMPILE_OPTIONS "-w")
        target_include_directories(raven_text PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
        target_include_directories(raven_text SYSTEM PRIVATE ${RAVEN_SKIA_SOURCE})
        target_compile_definitions(raven_text PRIVATE SK_RELEASE)
        target_compile_options(raven_text PRIVATE -Wall -Wextra -Wpedantic -Wconversion)
        target_link_libraries(raven_text PUBLIC ${RAVEN_SKIA_LIBRARY} Freetype::Freetype Threads::Threads ${CMAKE_DL_LIBS})
        target_sources(raven_cpu PRIVATE desktop/text.cpp)
        target_link_libraries(raven_cpu PUBLIC raven_text)
        target_compile_definitions(raven_cpu PUBLIC RAVEN_SKIA=1 PRIVATE RAVEN_FONT_DIRECTORY="${RAVEN_FONT_DIRECTORY}")
    else()
        # Without Skia the build still succeeds, but GDI text is left out and a desktop program stops at its first text call.
        message(WARNING "Skia and fonts not configured: GDI text is not built, and desktop programs stop at their first text call, such as "
            "CreateFontW or GetTextMetricsW, with \"unimplemented native API\". Run scripts/provision-text.py and configure again with "
            "RAVEN_SKIA_SOURCE, RAVEN_SKIA_LIBRARY and RAVEN_FONT_DIRECTORY, as the README shows.")
    endif()
    find_package(Vulkan QUIET)
    if(Vulkan_FOUND)
        # Commands that no hand-written handler covers are marshaled from the Khronos registry when it is installed.
        find_file(RAVEN_VK_XML vk.xml PATHS /usr/share/vulkan/registry /usr/local/share/vulkan/registry)
        find_file(RAVEN_VULKAN_CORE_HEADER vulkan/vulkan_core.h PATHS ${Vulkan_INCLUDE_DIRS} /usr/include)
        find_package(Python3 COMPONENTS Interpreter QUIET)
        set(VULKAN_GENERATED_DIR ${CMAKE_CURRENT_BINARY_DIR}/vulkan-generated)
        if(RAVEN_VK_XML)
            set(VULKAN_CHAIN_REGISTRY ${RAVEN_VK_XML})
        endif()
        add_custom_command(OUTPUT ${VULKAN_GENERATED_DIR}/vulkan_chain_table.inc
            COMMAND ${CMAKE_COMMAND} -E make_directory ${VULKAN_GENERATED_DIR}
            COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/generate-vulkan-chains.py
                ${RAVEN_VULKAN_CORE_HEADER} ${VULKAN_GENERATED_DIR}/vulkan_chain_table.inc ${VULKAN_CHAIN_REGISTRY}
            DEPENDS ${PROJECT_SOURCE_DIR}/scripts/generate-vulkan-chains.py ${RAVEN_VULKAN_CORE_HEADER} ${VULKAN_CHAIN_REGISTRY} VERBATIM)
        add_custom_target(vulkan_chains_generated DEPENDS ${VULKAN_GENERATED_DIR}/vulkan_chain_table.inc)
        target_include_directories(raven_cpu PRIVATE ${VULKAN_GENERATED_DIR})
        add_dependencies(raven_cpu vulkan_chains_generated)
        if(RAVEN_VK_XML AND RAVEN_VULKAN_CORE_HEADER AND Python3_Interpreter_FOUND)
            add_custom_command(OUTPUT ${VULKAN_GENERATED_DIR}/vulkan_marshal_generated.inc ${VULKAN_GENERATED_DIR}/vulkan_handle_types.inc
                    ${VULKAN_GENERATED_DIR}/vulkan_generated_exports.def ${VULKAN_GENERATED_DIR}/vulkan_all_exports.def
                COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/generate-vulkan-marshal.py ${RAVEN_VK_XML}
                    ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan.def ${VULKAN_GENERATED_DIR} ${RAVEN_VULKAN_CORE_HEADER}
                DEPENDS ${PROJECT_SOURCE_DIR}/scripts/generate-vulkan-marshal.py ${RAVEN_VK_XML} ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan.def VERBATIM)
            add_custom_target(vulkan_marshal_generated DEPENDS ${VULKAN_GENERATED_DIR}/vulkan_marshal_generated.inc)
            set(VULKAN_GENERATED_SOURCES graphics/vulkan_marshal.cpp graphics/vulkan_generated.cpp graphics/vulkan_foreign.cpp)
        endif()
        target_sources(raven_cpu PRIVATE graphics/vulkan_bridge.cpp graphics/vulkan_resources.cpp graphics/shared_gpu_memory.cpp graphics/vulkan_enumerate.cpp graphics/vulkan_queries.cpp
            graphics/vulkan_present.cpp)
        # 32-bit programs reach the bridge through tables built with an i686 compiler, which also lays out Vulkan structures for them.
        find_program(RAVEN_MINGW32_VULKAN i686-w64-mingw32-gcc)
        if(VULKAN_GENERATED_SOURCES AND RAVEN_MINGW32_VULKAN)
            get_filename_component(RAVEN_VULKAN_HEADER_DIR ${RAVEN_VULKAN_CORE_HEADER} DIRECTORY)
            get_filename_component(RAVEN_VULKAN_INCLUDE_ROOT ${RAVEN_VULKAN_HEADER_DIR} DIRECTORY)
            file(COPY ${RAVEN_VULKAN_HEADER_DIR} DESTINATION ${VULKAN_GENERATED_DIR}/mingw-include)
            if(EXISTS ${RAVEN_VULKAN_INCLUDE_ROOT}/vk_video)
                file(COPY ${RAVEN_VULKAN_INCLUDE_ROOT}/vk_video DESTINATION ${VULKAN_GENERATED_DIR}/mingw-include)
            endif()
            add_custom_command(OUTPUT ${VULKAN_GENERATED_DIR}/vulkan_thunk32.inc ${VULKAN_GENERATED_DIR}/vulkan_thunk32_exports.def
                COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/generate-vulkan-thunk32.py ${RAVEN_VK_XML} ${RAVEN_VULKAN_CORE_HEADER}
                    ${VULKAN_GENERATED_DIR}/vulkan_thunk32.inc ${RAVEN_MINGW32_VULKAN} ${VULKAN_GENERATED_DIR}/mingw-include
                DEPENDS ${PROJECT_SOURCE_DIR}/scripts/generate-vulkan-thunk32.py ${PROJECT_SOURCE_DIR}/scripts/generate-vulkan-layout32.py
                    ${PROJECT_SOURCE_DIR}/scripts/generate-vulkan-marshal.py ${RAVEN_VK_XML} VERBATIM)
            add_custom_target(vulkan_thunk32_generated DEPENDS ${VULKAN_GENERATED_DIR}/vulkan_thunk32.inc)
            target_sources(raven_cpu PRIVATE graphics/vulkan_thunk32.cpp graphics/vulkan_thunk32_tables.cpp)
            target_include_directories(raven_cpu PRIVATE ${VULKAN_GENERATED_DIR})
            target_compile_definitions(raven_cpu PUBLIC RAVEN_VULKAN_THUNK32=1)
            add_dependencies(raven_cpu vulkan_thunk32_generated)
            add_executable(vulkan_thunk32_test graphics/vulkan_thunk32_test.cpp graphics/vulkan_thunk32_tables.cpp)
            target_include_directories(vulkan_thunk32_test PRIVATE ${VULKAN_GENERATED_DIR})
            target_link_libraries(vulkan_thunk32_test PRIVATE Vulkan::Vulkan)
            add_dependencies(vulkan_thunk32_test vulkan_thunk32_generated)
            add_test(NAME native_vulkan_thunk32_tables COMMAND vulkan_thunk32_test)
            set_tests_properties(native_vulkan_thunk32_tables PROPERTIES TIMEOUT 30)
        endif()
        if(VULKAN_GENERATED_SOURCES)
            target_sources(raven_cpu PRIVATE ${VULKAN_GENERATED_SOURCES})
            target_include_directories(raven_cpu PRIVATE ${VULKAN_GENERATED_DIR})
            target_compile_definitions(raven_cpu PUBLIC RAVEN_VULKAN_GENERATED=1)
            add_dependencies(raven_cpu vulkan_marshal_generated)
        endif()
        target_link_libraries(raven_cpu PUBLIC Vulkan::Vulkan)
        target_compile_definitions(raven_cpu PUBLIC RAVEN_VULKAN=1)
        # Compute shaders from the compiler run on the CPU driver and their results are checked.
        if(RAVEN_LAVAPIPE_ICD)
            add_executable(hlsl_run_test shader/hlsl_run_test.cpp)
            target_link_libraries(hlsl_run_test PRIVATE raven_shader Vulkan::Vulkan)
            add_test(NAME native_hlsl_execution COMMAND hlsl_run_test ${PROJECT_SOURCE_DIR}/testdata/hlsl/run ${CMAKE_CURRENT_BINARY_DIR}/hlsl-run-output)
            set_tests_properties(native_hlsl_execution PROPERTIES TIMEOUT 120
                ENVIRONMENT "VK_DRIVER_FILES=${RAVEN_LAVAPIPE_ICD};LP_NUM_THREADS=2")
        endif()
    endif()
    target_compile_options(raven_cpu PRIVATE -Wall -Wextra -Wpedantic -Wconversion)
    target_link_libraries(raven-runtime PRIVATE raven_cpu)
    find_package(PkgConfig QUIET)
    target_sources(raven_cpu PRIVATE desktop/keyboard.cpp)
    target_sources(raven_cpu PRIVATE desktop/window_data.cpp)
    target_sources(raven_cpu PRIVATE desktop/clip.cpp)
    target_sources(raven_cpu PRIVATE desktop/pen.cpp desktop/caps.cpp desktop/load.cpp desktop/accelerator.cpp)
    target_sources(raven_cpu PRIVATE desktop/frame.cpp desktop/menu_loop.cpp)
    target_sources(raven_cpu PRIVATE desktop/class_info.cpp desktop/colors.cpp desktop/hierarchy.cpp desktop/menu.cpp desktop/menu_api.cpp desktop/extract.cpp graphics/icon_file.cpp nt/dependencies.cpp)
    target_sources(raven_cpu PRIVATE desktop/region.cpp)
    if(PkgConfig_FOUND)
        option(RAVEN_DESKTOP_WAYLAND "Build the Wayland desktop when its libraries are found" ON)
        option(RAVEN_DESKTOP_X11 "Build the experimental X11 desktop when its libraries are found" ON)
        pkg_check_modules(HOST_OPENGL QUIET IMPORTED_TARGET egl gl glu)
        if(HOST_OPENGL_FOUND)
            target_sources(raven_cpu PRIVATE graphics/opengl_bridge.cpp)
            target_link_libraries(raven_cpu PUBLIC PkgConfig::HOST_OPENGL)
            target_compile_definitions(raven_cpu PUBLIC RAVEN_OPENGL=1)
            if(RAVEN_DESKTOP_WAYLAND)
                pkg_check_modules(HOST_WAYLAND_EGL QUIET IMPORTED_TARGET wayland-egl)
                if(HOST_WAYLAND_EGL_FOUND)
                    target_link_libraries(raven_cpu PUBLIC PkgConfig::HOST_WAYLAND_EGL)
                    target_compile_definitions(raven_cpu PUBLIC RAVEN_OPENGL_WAYLAND=1)
                endif()
            endif()
        else()
            # Without the host's EGL, GL and GLU the build still succeeds, but the OpenGL bridge is left out.
            message(WARNING "EGL, GL and GLU not found: the OpenGL bridge is not built, and 64-bit programs stop at their first OpenGL "
                "call, such as ChoosePixelFormat or wglCreateContext, with \"unimplemented native API\". Install the development "
                "packages that provide egl, gl and glu to pkg-config, as the README lists, and configure again.")
        endif()
        pkg_check_modules(XKBCOMMON QUIET IMPORTED_TARGET xkbcommon)
        pkg_check_modules(PIXMAN QUIET IMPORTED_TARGET pixman-1)
        if(PIXMAN_FOUND)
            target_link_libraries(raven_cpu PUBLIC PkgConfig::PIXMAN)
            target_compile_definitions(raven_cpu PRIVATE RAVEN_PIXMAN=1)
            add_executable(region_test desktop/region_test.cpp)
            target_link_libraries(region_test PRIVATE raven_cpu)
            add_test(NAME native_update_regions COMMAND region_test)
            set_tests_properties(native_update_regions PROPERTIES TIMEOUT 15)
        else()
            # Without pixman the build still succeeds, but every program that clips or paints a window region stops at run time.
            message(WARNING "pixman-1 not found: window regions are not built, and desktop programs that use them stop with "
                "\"native region support not built\". Install the pixman development package and configure again.")
        endif()
        if(XKBCOMMON_FOUND)
            target_link_libraries(raven_cpu PUBLIC PkgConfig::XKBCOMMON)
            target_compile_definitions(raven_cpu PRIVATE RAVEN_XKB=1)
            add_executable(keyboard_map_test desktop/keyboard_test.cpp)
            target_link_libraries(keyboard_map_test PRIVATE raven_cpu)
            add_test(NAME native_keyboard_layouts COMMAND keyboard_map_test)
            set_tests_properties(native_keyboard_layouts PROPERTIES TIMEOUT 15)
        else()
            message(WARNING "xkbcommon not found: keyboard layouts are not built, and desktop programs stop with "
                "\"native keyboard keymap support not built\". Install the xkbcommon development package and configure again.")
        endif()
        if(RAVEN_DESKTOP_X11 AND XKBCOMMON_FOUND)
            pkg_check_modules(XCB_CLIENT QUIET IMPORTED_TARGET xcb xcb-xkb xcb-xfixes xcb-xinput xkbcommon-x11)
            if(XCB_CLIENT_FOUND)
                # The graphics bridges create their surfaces on the same connection, so the definition reaches them too.
                target_sources(raven_cpu PRIVATE desktop/xcb.cpp)
                target_link_libraries(raven_cpu PUBLIC PkgConfig::XCB_CLIENT)
                target_compile_definitions(raven_cpu PUBLIC RAVEN_XCB=1)
            endif()
        endif()
        if(RAVEN_DESKTOP_WAYLAND)
            pkg_check_modules(WAYLAND_CLIENT QUIET IMPORTED_TARGET wayland-client)
            pkg_get_variable(WAYLAND_PROTOCOLS_DATA wayland-protocols pkgdatadir)
            find_program(WAYLAND_SCANNER wayland-scanner)
        endif()
        if(RAVEN_DESKTOP_WAYLAND AND WAYLAND_CLIENT_FOUND AND WAYLAND_SCANNER AND EXISTS "${WAYLAND_PROTOCOLS_DATA}/stable/xdg-shell/xdg-shell.xml")
            enable_language(C)
            set(XDG_PROTOCOL ${WAYLAND_PROTOCOLS_DATA}/stable/xdg-shell/xdg-shell.xml)
            add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-client-protocol.h
                COMMAND ${WAYLAND_SCANNER} client-header ${XDG_PROTOCOL} ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-client-protocol.h
                DEPENDS ${XDG_PROTOCOL} VERBATIM)
            add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-protocol.c
                COMMAND ${WAYLAND_SCANNER} private-code ${XDG_PROTOCOL} ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-protocol.c
                DEPENDS ${XDG_PROTOCOL} VERBATIM)
            # Relative pointer motion, confinement and logical output geometry for the Windows desktop.
            set(RAVEN_WAYLAND_PROTOCOL_SOURCES)
            foreach(protocol relative-pointer pointer-constraints xdg-output)
                set(PROTOCOL_XML ${WAYLAND_PROTOCOLS_DATA}/unstable/${protocol}/${protocol}-unstable-v1.xml)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/${protocol}-unstable-v1-client-protocol.h
                    COMMAND ${WAYLAND_SCANNER} client-header ${PROTOCOL_XML} ${CMAKE_CURRENT_BINARY_DIR}/${protocol}-unstable-v1-client-protocol.h
                    DEPENDS ${PROTOCOL_XML} VERBATIM)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/${protocol}-unstable-v1-protocol.c
                    COMMAND ${WAYLAND_SCANNER} private-code ${PROTOCOL_XML} ${CMAKE_CURRENT_BINARY_DIR}/${protocol}-unstable-v1-protocol.c
                    DEPENDS ${PROTOCOL_XML} VERBATIM)
                list(APPEND RAVEN_WAYLAND_PROTOCOL_SOURCES ${CMAKE_CURRENT_BINARY_DIR}/${protocol}-unstable-v1-client-protocol.h
                    ${CMAKE_CURRENT_BINARY_DIR}/${protocol}-unstable-v1-protocol.c)
            endforeach()
            # The size the surfaces graphics drivers render to are shown at: their window's, whatever size the driver's buffers are.
            set(RAVEN_WAYLAND_VIEWPORTER OFF)
            if(EXISTS "${WAYLAND_PROTOCOLS_DATA}/stable/viewporter/viewporter.xml")
                set(RAVEN_WAYLAND_VIEWPORTER ON)
                set(PROTOCOL_XML ${WAYLAND_PROTOCOLS_DATA}/stable/viewporter/viewporter.xml)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/viewporter-client-protocol.h
                    COMMAND ${WAYLAND_SCANNER} client-header ${PROTOCOL_XML} ${CMAKE_CURRENT_BINARY_DIR}/viewporter-client-protocol.h
                    DEPENDS ${PROTOCOL_XML} VERBATIM)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/viewporter-protocol.c
                    COMMAND ${WAYLAND_SCANNER} private-code ${PROTOCOL_XML} ${CMAKE_CURRENT_BINARY_DIR}/viewporter-protocol.c
                    DEPENDS ${PROTOCOL_XML} VERBATIM)
                list(APPEND RAVEN_WAYLAND_PROTOCOL_SOURCES ${CMAKE_CURRENT_BINARY_DIR}/viewporter-client-protocol.h
                    ${CMAKE_CURRENT_BINARY_DIR}/viewporter-protocol.c)
            endif()
            # Pointer shapes by name; the protocol refers to tablet tools, so their interfaces are generated with it.
            set(RAVEN_WAYLAND_CURSOR_SHAPE OFF)
            if(EXISTS "${WAYLAND_PROTOCOLS_DATA}/staging/cursor-shape/cursor-shape-v1.xml" AND EXISTS "${WAYLAND_PROTOCOLS_DATA}/stable/tablet/tablet-v2.xml")
                set(RAVEN_WAYLAND_CURSOR_SHAPE ON)
                foreach(protocol staging/cursor-shape/cursor-shape-v1 stable/tablet/tablet-v2)
                    get_filename_component(protocol_name ${protocol} NAME)
                    set(PROTOCOL_XML ${WAYLAND_PROTOCOLS_DATA}/${protocol}.xml)
                    add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/${protocol_name}-client-protocol.h
                        COMMAND ${WAYLAND_SCANNER} client-header ${PROTOCOL_XML} ${CMAKE_CURRENT_BINARY_DIR}/${protocol_name}-client-protocol.h
                        DEPENDS ${PROTOCOL_XML} VERBATIM)
                    add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/${protocol_name}-protocol.c
                        COMMAND ${WAYLAND_SCANNER} private-code ${PROTOCOL_XML} ${CMAKE_CURRENT_BINARY_DIR}/${protocol_name}-protocol.c
                        DEPENDS ${PROTOCOL_XML} VERBATIM)
                    list(APPEND RAVEN_WAYLAND_PROTOCOL_SOURCES ${CMAKE_CURRENT_BINARY_DIR}/${protocol_name}-client-protocol.h
                        ${CMAKE_CURRENT_BINARY_DIR}/${protocol_name}-protocol.c)
                endforeach()
            endif()
            add_library(raven_wayland STATIC desktop/wayland.cpp
                ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-client-protocol.h ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-protocol.c
                ${RAVEN_WAYLAND_PROTOCOL_SOURCES})
            if(RAVEN_WAYLAND_CURSOR_SHAPE)
                target_compile_definitions(raven_wayland PRIVATE RAVEN_WAYLAND_CURSOR_SHAPE=1)
            endif()
            if(RAVEN_WAYLAND_VIEWPORTER)
                target_compile_definitions(raven_wayland PRIVATE RAVEN_WAYLAND_VIEWPORTER=1)
            endif()
            target_include_directories(raven_wayland PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
            target_link_libraries(raven_wayland PUBLIC PkgConfig::WAYLAND_CLIENT)
            target_compile_options(raven_wayland PRIVATE -Wall -Wextra -Wpedantic -Wconversion)
            target_link_libraries(raven-runtime PRIVATE raven_wayland)
            target_compile_definitions(raven-runtime PRIVATE RAVEN_WAYLAND=1)
            # A pointer that holds its button along a path, for the tests that draw on the isolated compositor.
            add_executable(raven_virtual_pointer desktop/virtual_pointer.cpp)
            target_link_libraries(raven_virtual_pointer PRIVATE PkgConfig::WAYLAND_CLIENT)
            target_compile_options(raven_virtual_pointer PRIVATE -Wall -Wextra -Wpedantic)
            # The presentation against a compositor inside the test, which hands the keyboard to popups the way GNOME's does.
            pkg_check_modules(WAYLAND_SERVER QUIET IMPORTED_TARGET wayland-server)
            if(WAYLAND_SERVER_FOUND)
                find_package(Threads REQUIRED)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-server-protocol.h
                    COMMAND ${WAYLAND_SCANNER} server-header ${XDG_PROTOCOL} ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-server-protocol.h
                    DEPENDS ${XDG_PROTOCOL} VERBATIM)
                set(PROTOCOL_XML ${WAYLAND_PROTOCOLS_DATA}/unstable/relative-pointer/relative-pointer-unstable-v1.xml)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/relative-pointer-unstable-v1-server-protocol.h
                    COMMAND ${WAYLAND_SCANNER} server-header ${PROTOCOL_XML} ${CMAKE_CURRENT_BINARY_DIR}/relative-pointer-unstable-v1-server-protocol.h
                    DEPENDS ${PROTOCOL_XML} VERBATIM)
                add_executable(wayland_presentation_test desktop/wayland_test.cpp ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-server-protocol.h
                    ${CMAKE_CURRENT_BINARY_DIR}/relative-pointer-unstable-v1-server-protocol.h)
                target_include_directories(wayland_presentation_test PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
                target_link_libraries(wayland_presentation_test PRIVATE raven_wayland PkgConfig::WAYLAND_SERVER Threads::Threads)
                add_test(NAME native_wayland_popup_focus COMMAND wayland_presentation_test)
                set_tests_properties(native_wayland_popup_focus PROPERTIES TIMEOUT 15)
            endif()
        endif()
    endif()
    target_compile_definitions(raven-runtime PRIVATE RAVEN_NATIVE_CPU=1)
    add_dependencies(raven-runtime raven-bootstrap)
    add_executable(native_cpu_test cpu/native_cpu_test.cpp)
    target_link_libraries(native_cpu_test PRIVATE raven_cpu)
    add_dependencies(native_cpu_test raven-bootstrap)
    add_test(NAME native_cpu_contracts COMMAND native_cpu_test $<TARGET_FILE:raven-bootstrap>)
    add_test(NAME native_memory_contracts COMMAND native_cpu_test $<TARGET_FILE:raven-bootstrap> --memory)
    add_test(NAME native_parallel_memory_contracts COMMAND native_cpu_test $<TARGET_FILE:raven-bootstrap> --memory)
    set_tests_properties(native_memory_contracts native_parallel_memory_contracts PROPERTIES TIMEOUT 15)
    # The contracts of a guest in its usual mode too: a host thread for each guest thread (RAVEN_PARALLEL, as main.cpp sets it).
    add_test(NAME native_cpu_contracts_threaded COMMAND native_cpu_test $<TARGET_FILE:raven-bootstrap>)
    add_test(NAME native_memory_contracts_threaded COMMAND native_cpu_test $<TARGET_FILE:raven-bootstrap> --memory)
    set_tests_properties(native_cpu_contracts_threaded native_memory_contracts_threaded PROPERTIES TIMEOUT 30 ENVIRONMENT RAVEN_PARALLEL=1)
    set_tests_properties(native_parallel_memory_contracts PROPERTIES ENVIRONMENT "RAVEN_PARALLEL=1;RAVEN_COROUTINE_HOST=1")
    # The same contracts with the guest's tasks kept traced (RAVEN_PTRACE), alone and with a host thread per guest thread.
    # And with the guest's task out of ptrace, its stops coming over the agent.
    add_test(NAME native_cpu_contracts_ptrace COMMAND native_cpu_test $<TARGET_FILE:raven-bootstrap>)
    add_test(NAME native_memory_contracts_ptrace COMMAND native_cpu_test $<TARGET_FILE:raven-bootstrap> --memory)
    set_tests_properties(native_cpu_contracts_ptrace native_memory_contracts_ptrace PROPERTIES TIMEOUT 30 ENVIRONMENT RAVEN_PTRACE=1)
    add_test(NAME native_cpu_contracts_ptrace_threaded COMMAND native_cpu_test $<TARGET_FILE:raven-bootstrap>)
    add_test(NAME native_memory_contracts_ptrace_threaded COMMAND native_cpu_test $<TARGET_FILE:raven-bootstrap> --memory)
    set_tests_properties(native_cpu_contracts_ptrace_threaded native_memory_contracts_ptrace_threaded PROPERTIES TIMEOUT 30
        ENVIRONMENT "RAVEN_PTRACE=1;RAVEN_PARALLEL=1")
    add_test(NAME native_parallel_stop_contract COMMAND native_cpu_test $<TARGET_FILE:raven-bootstrap> --parallel-stops)
    set_tests_properties(native_parallel_stop_contract PROPERTIES TIMEOUT 15 ENVIRONMENT "RAVEN_PARALLEL=1;RAVEN_COROUTINE_HOST=1")
    # Each host thread keeps the guest thread state it loaded, whatever another host thread loads.
    add_test(NAME native_host_thread_states COMMAND native_cpu_test $<TARGET_FILE:raven-bootstrap> --thread-states)
    set_tests_properties(native_host_thread_states PROPERTIES TIMEOUT 15 ENVIRONMENT RAVEN_PARALLEL=1)
    add_executable(native_x86_test cpu/native_x86_test.cpp)
    target_link_libraries(native_x86_test PRIVATE raven_cpu)
    add_dependencies(native_x86_test raven-bootstrap)
    add_test(NAME native_x86_contracts COMMAND native_x86_test $<TARGET_FILE:raven-bootstrap>)
    set_tests_properties(native_x86_contracts PROPERTIES TIMEOUT 30)
    add_test(NAME native_x86_contracts_threaded COMMAND native_x86_test $<TARGET_FILE:raven-bootstrap>)
    set_tests_properties(native_x86_contracts_threaded PROPERTIES TIMEOUT 30 ENVIRONMENT RAVEN_PARALLEL=1)
    add_test(NAME native_x86_contracts_ptrace COMMAND native_x86_test $<TARGET_FILE:raven-bootstrap>)
    add_test(NAME native_x86_contracts_ptrace_threaded COMMAND native_x86_test $<TARGET_FILE:raven-bootstrap>)
    set_tests_properties(native_x86_contracts_ptrace PROPERTIES TIMEOUT 30 ENVIRONMENT RAVEN_PTRACE=1)
    set_tests_properties(native_x86_contracts_ptrace_threaded PROPERTIES TIMEOUT 30 ENVIRONMENT "RAVEN_PTRACE=1;RAVEN_PARALLEL=1")
    set_tests_properties(native_cpu_contracts PROPERTIES TIMEOUT 15)
    # The agent without ptrace: a breakpoint and a call Syscall User Dispatch turns away reach the runtime over the thread's block.
    find_package(Threads REQUIRED)
    add_executable(agent_test cpu/agent_test.cpp cpu/agent.S cpu/agent_tasks.cpp)
    target_link_libraries(agent_test PRIVATE Threads::Threads)
    add_test(NAME native_agent_contract COMMAND agent_test)
    set_tests_properties(native_agent_contract PROPERTIES TIMEOUT 30)
    # The table of tasks the agent holds, waited on by one thread while another forgets the group (the Models job runs it under ASan).
    add_executable(agent_tasks_test cpu/agent_tasks_test.cpp cpu/agent.S cpu/agent_tasks.cpp)
    target_link_libraries(agent_tasks_test PRIVATE Threads::Threads)
    add_test(NAME native_agent_tasks COMMAND agent_tasks_test)
    set_tests_properties(native_agent_tasks PROPERTIES TIMEOUT 30)
    # The guest with the host's C library, where Linux libraries such as the Vulkan loader live beside the Windows code.
    add_executable(raven-bootstrap-linux cpu/bootstrap_linux.c cpu/bootstrap_gate.S)
    target_include_directories(raven-bootstrap-linux PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_options(raven-bootstrap-linux PRIVATE -fno-sanitize=all -fno-stack-protector -mfsgsbase)
    # Bound at load: Windows code, with FS at 0, calls in, and the dynamic linker's lazy resolution reads the thread block.
    target_link_options(raven-bootstrap-linux PRIVATE -fno-sanitize=all -pthread -Wl,-z,now)
    target_link_libraries(raven-bootstrap-linux PRIVATE ${CMAKE_DL_LIBS})
    # The Vulkan commands that run in the guest's own process, for a guest born with the host's C library.
    if(Vulkan_FOUND AND RAVEN_VULKAN_CORE_HEADER AND Python3_Interpreter_FOUND)
        add_custom_command(OUTPUT ${VULKAN_GENERATED_DIR}/vulkan_inprocess.inc
            COMMAND ${CMAKE_COMMAND} -E make_directory ${VULKAN_GENERATED_DIR}
            COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/generate-vulkan-inprocess.py ${RAVEN_VULKAN_CORE_HEADER}
                ${VULKAN_GENERATED_DIR}/vulkan_inprocess.inc
            DEPENDS ${PROJECT_SOURCE_DIR}/scripts/generate-vulkan-inprocess.py ${RAVEN_VULKAN_CORE_HEADER} VERBATIM)
        add_library(raven-vulkan-linux MODULE graphics/vulkan_inprocess.c graphics/vulkan_inprocess_extensions.c graphics/vulkan_inprocess_surface.c graphics/vulkan_inprocess_queue.c
            graphics/vulkan_inprocess_swapchain.c
            ${VULKAN_GENERATED_DIR}/vulkan_inprocess.inc)
        set_target_properties(raven-vulkan-linux PROPERTIES PREFIX "" C_VISIBILITY_PRESET hidden)
        target_include_directories(raven-vulkan-linux PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${VULKAN_GENERATED_DIR} ${Vulkan_INCLUDE_DIRS})
        target_compile_options(raven-vulkan-linux PRIVATE -fno-sanitize=all -fno-stack-protector)
        target_link_options(raven-vulkan-linux PRIVATE -fno-sanitize=all -Wl,-z,now)
        target_link_libraries(raven-vulkan-linux PRIVATE ${CMAKE_DL_LIBS})
    endif()
    add_executable(linux_side_test cpu/linux_side_test.cpp)
    target_link_libraries(linux_side_test PRIVATE raven_cpu)
    add_dependencies(linux_side_test raven-bootstrap raven-bootstrap-linux)
    add_library(linux-side-thread MODULE cpu/linux_side_thread.c)
    set_target_properties(linux-side-thread PROPERTIES PREFIX "" C_VISIBILITY_PRESET hidden)
    target_compile_options(linux-side-thread PRIVATE -fno-sanitize=all)
    target_link_options(linux-side-thread PRIVATE -fno-sanitize=all -pthread)
    add_dependencies(linux_side_test linux-side-thread)
    add_test(NAME native_linux_side COMMAND linux_side_test $<TARGET_FILE:raven-bootstrap> $<TARGET_FILE:raven-bootstrap-linux>
        $<TARGET_FILE:linux-side-thread>)
    set_tests_properties(native_linux_side PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Linux side in the guest")
    add_executable(agent_process_test cpu/agent_process_test.cpp)
    target_link_libraries(agent_process_test PRIVATE raven_cpu)
    add_dependencies(agent_process_test raven-bootstrap)
    add_test(NAME native_agent_process COMMAND agent_process_test $<TARGET_FILE:raven-bootstrap>)
    set_tests_properties(native_agent_process PROPERTIES TIMEOUT 30)
    add_executable(shared_mapping_test cpu/shared_mapping_test.cpp)
    target_link_libraries(shared_mapping_test PRIVATE raven_cpu)
    add_dependencies(shared_mapping_test raven-bootstrap)
    add_test(NAME native_shared_mapping_contract COMMAND shared_mapping_test $<TARGET_FILE:raven-bootstrap>)
    add_test(NAME native_shared_mapping_ptrace COMMAND shared_mapping_test $<TARGET_FILE:raven-bootstrap>)
    set_tests_properties(native_shared_mapping_ptrace PROPERTIES ENVIRONMENT RAVEN_PTRACE=1)
    set_tests_properties(native_shared_mapping_contract PROPERTIES TIMEOUT 15)
    if(Vulkan_FOUND)
        add_executable(shared_gpu_memory_test graphics/shared_gpu_memory_test.cpp)
        target_link_libraries(shared_gpu_memory_test PRIVATE raven_cpu)
        add_dependencies(shared_gpu_memory_test raven-bootstrap)
        add_test(NAME native_shared_gpu_memory_contract COMMAND shared_gpu_memory_test $<TARGET_FILE:raven-bootstrap>)
        set_tests_properties(native_shared_gpu_memory_contract PROPERTIES TIMEOUT 20 FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-")
        if(RAVEN_LAVAPIPE_ICD)
            add_test(NAME native_shared_gpu_memory_software COMMAND shared_gpu_memory_test $<TARGET_FILE:raven-bootstrap>)
            set_tests_properties(native_shared_gpu_memory_software PROPERTIES TIMEOUT 20 FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-"
                ENVIRONMENT "VK_DRIVER_FILES=${RAVEN_LAVAPIPE_ICD};LP_NUM_THREADS=2;RAVEN_REQUIRE_GPU_MAPPING=1")
        endif()
    endif()
    add_executable(providers_test nt/providers_test.cpp)
    target_link_libraries(providers_test PRIVATE raven_cpu)
    add_dependencies(providers_test raven-bootstrap)
    add_test(NAME native_provider_contract COMMAND providers_test $<TARGET_FILE:raven-bootstrap>)
    set_tests_properties(native_provider_contract PROPERTIES TIMEOUT 15)
    add_test(NAME native_provider_contract_threaded COMMAND providers_test $<TARGET_FILE:raven-bootstrap>)
    add_test(NAME native_provider_contract_ptrace COMMAND providers_test $<TARGET_FILE:raven-bootstrap>)
    set_tests_properties(native_provider_contract_ptrace PROPERTIES TIMEOUT 30 ENVIRONMENT "RAVEN_PTRACE=1;RAVEN_PARALLEL=1")
    set_tests_properties(native_provider_contract_threaded PROPERTIES TIMEOUT 30 ENVIRONMENT RAVEN_PARALLEL=1)
    add_test(NAME native_parallel_served_contract COMMAND providers_test $<TARGET_FILE:raven-bootstrap> --parallel-served)
    set_tests_properties(native_parallel_served_contract PROPERTIES TIMEOUT 15 ENVIRONMENT "RAVEN_PARALLEL=1;RAVEN_COROUTINE_HOST=1")
    add_executable(shapes_test desktop/shapes_test.cpp)
    add_test(NAME native_shapes_outline COMMAND shapes_test)
    set_tests_properties(native_shapes_outline PROPERTIES TIMEOUT 15)
    add_executable(font_test desktop/font_test.cpp)
    target_link_libraries(font_test PRIVATE raven_cpu)
    add_test(NAME native_font_ownership COMMAND font_test)
    set_tests_properties(native_font_ownership PROPERTIES TIMEOUT 15)
    add_executable(foreign_surface_test desktop/foreign_surface_test.cpp)
    target_link_libraries(foreign_surface_test PRIVATE raven_cpu)
    add_test(NAME native_foreign_surface_resize COMMAND foreign_surface_test)
    set_tests_properties(native_foreign_surface_resize PROPERTIES TIMEOUT 15)
    add_executable(foreign_stamp_test desktop/foreign_stamp_test.cpp)
    target_link_libraries(foreign_stamp_test PRIVATE raven_cpu)
    add_test(NAME native_foreign_stamp_own_windows COMMAND foreign_stamp_test)
    set_tests_properties(native_foreign_stamp_own_windows PROPERTIES TIMEOUT 15)
    add_executable(compatible_bitmap_test desktop/compatible_bitmap_test.cpp)
    target_link_libraries(compatible_bitmap_test PRIVATE raven_cpu)
    add_dependencies(compatible_bitmap_test raven-bootstrap)
    add_test(NAME native_compatible_bitmap_contract COMMAND compatible_bitmap_test $<TARGET_FILE:raven-bootstrap>)
    set_tests_properties(native_compatible_bitmap_contract PROPERTIES TIMEOUT 15)
    add_executable(bitblt_test desktop/bitblt_test.cpp)
    target_link_libraries(bitblt_test PRIVATE raven_cpu)
    add_dependencies(bitblt_test raven-bootstrap)
    add_test(NAME native_bitblt_contract COMMAND bitblt_test $<TARGET_FILE:raven-bootstrap>)
    set_tests_properties(native_bitblt_contract PROPERTIES TIMEOUT 15)
    add_executable(brush_test desktop/brush_test.cpp)
    add_executable(window_data_test desktop/window_data_test.cpp)
    add_executable(class_info_test desktop/class_info_test.cpp)
    target_link_libraries(class_info_test PRIVATE raven_cpu)
    add_test(NAME native_class_info_ownership COMMAND class_info_test)
    set_tests_properties(native_class_info_ownership PROPERTIES TIMEOUT 15)
    target_link_libraries(window_data_test PRIVATE raven_cpu)
    add_test(NAME native_window_data_ownership COMMAND window_data_test)
    set_tests_properties(native_window_data_ownership PROPERTIES TIMEOUT 15)
    target_link_libraries(brush_test PRIVATE raven_cpu)
    add_test(NAME native_brush_ownership COMMAND brush_test)
    set_tests_properties(native_brush_ownership PROPERTIES TIMEOUT 15)
    add_executable(exceptions_test nt/exceptions_test.cpp)
    target_link_libraries(exceptions_test PRIVATE raven_cpu)
    add_dependencies(exceptions_test raven-bootstrap)
    add_test(NAME native_exception_contract COMMAND exceptions_test $<TARGET_FILE:raven-bootstrap>)
    set_tests_properties(native_exception_contract PROPERTIES TIMEOUT 15)
    add_test(NAME native_exception_contract_threaded COMMAND exceptions_test $<TARGET_FILE:raven-bootstrap>)
    add_test(NAME native_exception_contract_ptrace COMMAND exceptions_test $<TARGET_FILE:raven-bootstrap>)
    set_tests_properties(native_exception_contract_ptrace PROPERTIES TIMEOUT 30 ENVIRONMENT "RAVEN_PTRACE=1;RAVEN_PARALLEL=1")
    set_tests_properties(native_exception_contract_threaded PROPERTIES TIMEOUT 30 ENVIRONMENT RAVEN_PARALLEL=1)
    add_executable(memory_test nt/memory_test.cpp)
    add_executable(firmware_test nt/firmware_test.cpp)
    target_link_libraries(firmware_test PRIVATE raven_cpu)
    add_test(NAME native_firmware_memory COMMAND firmware_test)
    add_executable(sandbox_test nt/sandbox_test.cpp)
    target_link_libraries(sandbox_test PRIVATE raven_cpu)
    add_test(NAME native_sandbox_grants COMMAND sandbox_test)
    add_executable(paths_status_test nt/paths_status_test.cpp)
    target_link_libraries(paths_status_test PRIVATE raven_cpu)
    add_test(NAME native_paths_status COMMAND paths_status_test)
    add_executable(confine_test nt/confine_test.cpp)
    target_link_libraries(confine_test PRIVATE raven_cpu)
    if(RAVEN_FONT_DIRECTORY)
        target_compile_definitions(confine_test PRIVATE RAVEN_FONT_DIRECTORY="${RAVEN_FONT_DIRECTORY}")
    endif()
    add_test(NAME native_confine COMMAND confine_test)
    set_tests_properties(native_confine PROPERTIES TIMEOUT 30)
    add_executable(interfaces_test nt/interfaces_test.cpp)
    target_link_libraries(interfaces_test PRIVATE raven_cpu)
    add_test(NAME native_interface_table_contract COMMAND interfaces_test)
    set_tests_properties(native_interface_table_contract PROPERTIES TIMEOUT 15)
    target_link_libraries(memory_test PRIVATE raven_cpu)
    add_dependencies(memory_test raven-bootstrap)
    add_test(NAME native_memory_contract COMMAND memory_test $<TARGET_FILE:raven-bootstrap>)
    set_tests_properties(native_memory_contract PROPERTIES TIMEOUT 15)
    add_executable(objects_test nt/objects_test.cpp)
    target_link_libraries(objects_test PRIVATE raven_cpu)
    add_dependencies(objects_test raven-bootstrap)
    add_test(NAME native_object_contract COMMAND objects_test $<TARGET_FILE:raven-bootstrap>)
    set_tests_properties(native_object_contract PROPERTIES TIMEOUT 15)
    # The table of events the guest works itself: offers, handles closed meanwhile, the wait for a guest among a slot's users.
    add_executable(guest_events_test nt/guest_events_test.cpp)
    target_link_libraries(guest_events_test PRIVATE raven_cpu)
    add_test(NAME native_guest_events_contract COMMAND guest_events_test)
    add_executable(handle_channel_test nt/handle_channel_test.cpp)
    target_link_libraries(handle_channel_test PRIVATE raven_cpu)
    add_test(NAME native_handle_channel_contract COMMAND handle_channel_test)
    set_tests_properties(native_handle_channel_contract PROPERTIES TIMEOUT 10)

    find_program(RAVEN_MINGW64 x86_64-w64-mingw32-gcc)
    find_program(RAVEN_WINDRES x86_64-w64-mingw32-windres)
    if(RAVEN_MINGW64)
        # These PE fixtures have no C runtime to supply compiler-generated memory operations.
        list(APPEND RAVEN_MINGW64 -minline-all-stringops)
        set(MULTIBYTE_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/multibyte-client.exe)
        set(MULTIBYTE_BOUNDARY ${CMAKE_CURRENT_BINARY_DIR}/multibyte-boundary.exe)
        add_custom_command(OUTPUT ${MULTIBYTE_CLIENT} ${MULTIBYTE_BOUNDARY}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -fno-builtin
                -Wl,--entry,raven_entry,--image-base,0x1c6000000,--no-insert-timestamp
                -o ${MULTIBYTE_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/multibyte_client.c -lkernel32
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -fno-builtin -DCONVERSION_BOUNDARY
                -Wl,--entry,raven_entry,--image-base,0x1c6000000,--no-insert-timestamp
                -o ${MULTIBYTE_BOUNDARY} ${PROJECT_SOURCE_DIR}/testdata/native_loader/multibyte_client.c -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/multibyte_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/multibyte_reference.h VERBATIM)
        add_custom_target(multibyte_pe_fixtures ALL DEPENDS ${MULTIBYTE_CLIENT} ${MULTIBYTE_BOUNDARY})
        add_executable(multibyte_test nt/multibyte_test.cpp)
        target_link_libraries(multibyte_test PRIVATE raven_cpu)
        add_dependencies(multibyte_test multibyte_pe_fixtures raven-bootstrap)
        add_test(NAME native_multibyte_contract COMMAND multibyte_test $<TARGET_FILE:raven-bootstrap> ${MULTIBYTE_CLIENT})
        add_test(NAME native_multibyte_cli COMMAND raven --run-process --execution=native ${MULTIBYTE_CLIENT})
        add_test(NAME native_multibyte_boundary COMMAND raven --run-process --execution=native ${MULTIBYTE_BOUNDARY})
        set_tests_properties(native_multibyte_contract PROPERTIES TIMEOUT 30)
        set_tests_properties(native_multibyte_cli native_multibyte_boundary PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(INTERFACE_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/interface-client.exe)
        add_custom_command(OUTPUT ${INTERFACE_CLIENT}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -fno-builtin
                -Wl,--entry,raven_entry,--image-base,0x1d7000000,--no-insert-timestamp
                -o ${INTERFACE_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/interface_client.c -liphlpapi -ldnsapi -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/interface_client.c VERBATIM)
        add_custom_target(interface_pe_fixture ALL DEPENDS ${INTERFACE_CLIENT})
        add_test(NAME native_interface_table_client COMMAND raven --run-process --execution=native --timeout-ms=30000 ${INTERFACE_CLIENT})
        set_tests_properties(native_interface_table_client PROPERTIES TIMEOUT 40 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        # The records carry no pointer, so a 32-bit program reads the same rows; the fixture is built twice to check that it can.
        find_program(RAVEN_MINGW32_INTERFACES i686-w64-mingw32-gcc)
        if(RAVEN_MINGW32_INTERFACES)
            set(INTERFACE_CLIENT32 ${CMAKE_CURRENT_BINARY_DIR}/interface-client32.exe)
            add_custom_command(OUTPUT ${INTERFACE_CLIENT32}
                COMMAND ${RAVEN_MINGW32_INTERFACES} -O2 -nostdlib -fno-stack-protector -fno-builtin
                    -Wl,--entry,_raven_entry,--image-base,0x1d7000000,--no-insert-timestamp
                    -o ${INTERFACE_CLIENT32} ${PROJECT_SOURCE_DIR}/testdata/native_loader/interface_client.c -liphlpapi -ldnsapi -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/interface_client.c VERBATIM)
            add_custom_target(interface_pe_fixture32 ALL DEPENDS ${INTERFACE_CLIENT32})
            add_test(NAME native_interface_table_client_x32 COMMAND raven --run-process --execution=native --timeout-ms=30000 ${INTERFACE_CLIENT32})
            set_tests_properties(native_interface_table_client_x32 PROPERTIES TIMEOUT 40 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        endif()
        set(PROTOCOL_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/protocol-client.exe)
        find_program(RAVEN_MINGW32_PROTOCOLS i686-w64-mingw32-gcc)
        add_custom_command(OUTPUT ${PROTOCOL_CLIENT}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -fno-builtin
                -Wl,--entry,raven_entry,--image-base,0x1d8000000,--no-insert-timestamp
                -o ${PROTOCOL_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/protocol_client.c -lws2_32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/protocol_client.c VERBATIM)
        add_custom_target(protocol_pe_fixture ALL DEPENDS ${PROTOCOL_CLIENT})
        add_test(NAME native_protocol_database_client COMMAND raven --run-process --execution=native --timeout-ms=30000 ${PROTOCOL_CLIENT})
        set_tests_properties(native_protocol_database_client PROPERTIES TIMEOUT 40 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        # The PROTOENT record keeps its pointers, so a 32-bit program reads it in the 32-bit layout; the fixture is built twice to check it.
        if(RAVEN_MINGW32_PROTOCOLS)
            set(PROTOCOL_CLIENT32 ${CMAKE_CURRENT_BINARY_DIR}/protocol-client32.exe)
            add_custom_command(OUTPUT ${PROTOCOL_CLIENT32}
                COMMAND ${RAVEN_MINGW32_PROTOCOLS} -O2 -nostdlib -fno-stack-protector -fno-builtin
                    -Wl,--entry,_raven_entry,--image-base,0x1d8000000,--no-insert-timestamp
                    -o ${PROTOCOL_CLIENT32} ${PROJECT_SOURCE_DIR}/testdata/native_loader/protocol_client.c -lws2_32 -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/protocol_client.c VERBATIM)
            add_custom_target(protocol_pe_fixture32 ALL DEPENDS ${PROTOCOL_CLIENT32})
            add_test(NAME native_protocol_database_client_x32 COMMAND raven --run-process --execution=native --timeout-ms=30000 ${PROTOCOL_CLIENT32})
            set_tests_properties(native_protocol_database_client_x32 PROPERTIES TIMEOUT 40 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        endif()
    endif()
    if(RAVEN_MINGW64 AND PIXMAN_FOUND)
        set(PEN_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/pen-client.exe)
        add_custom_command(OUTPUT ${PEN_CLIENT}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -fno-builtin
                -Wl,--entry,raven_entry,--image-base,0x1d5000000,--no-insert-timestamp
                -o ${PEN_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/pen_client.c -luser32 -lgdi32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/pen_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/pen_reference.h VERBATIM)
        add_custom_target(pen_pe_fixture ALL DEPENDS ${PEN_CLIENT})
        add_executable(drawing_test desktop/drawing_test.cpp)
        target_link_libraries(drawing_test PRIVATE raven_cpu)
        add_dependencies(drawing_test pen_pe_fixture raven-bootstrap)
        add_test(NAME native_pen_drawing COMMAND drawing_test $<TARGET_FILE:raven-bootstrap> ${PEN_CLIENT} --pen)
        add_test(NAME native_pen_drawing_cli COMMAND raven --run-process --execution=native --timeout-ms=30000 ${PEN_CLIENT})
        set_tests_properties(native_pen_drawing native_pen_drawing_cli PROPERTIES TIMEOUT 40)
        set_tests_properties(native_pen_drawing_cli PROPERTIES PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        if(TARGET raven_text)
            set(TEXT_OUTPUT_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/text-output-client.exe)
            add_custom_command(OUTPUT ${TEXT_OUTPUT_CLIENT}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -fno-builtin
                    -Wl,--entry,raven_entry,--image-base,0x1d6000000,--no-insert-timestamp
                    -o ${TEXT_OUTPUT_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/text_output_client.c -luser32 -lgdi32 -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/text_output_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/text_output_reference.h VERBATIM)
            add_custom_target(text_output_pe_fixture ALL DEPENDS ${TEXT_OUTPUT_CLIENT})
            add_dependencies(drawing_test text_output_pe_fixture)
            add_test(NAME native_text_output COMMAND drawing_test $<TARGET_FILE:raven-bootstrap> ${TEXT_OUTPUT_CLIENT} --text)
            add_test(NAME native_text_output_cli COMMAND raven --run-process --execution=native --timeout-ms=30000 ${TEXT_OUTPUT_CLIENT})
            set_tests_properties(native_text_output native_text_output_cli PROPERTIES TIMEOUT 40)
            set_tests_properties(native_text_output_cli PROPERTIES PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        endif()
        set(CLIP_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/clip-client.exe)
        set(CLIP_PAINT_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/clip-paint-client.exe)
        add_custom_command(OUTPUT ${CLIP_PAINT_CLIENT}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -fno-builtin
                -Wl,--entry,raven_entry,--image-base,0x1d1000000,--no-insert-timestamp
                -o ${CLIP_PAINT_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/clip_paint_client.c -luser32 -lgdi32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/clip_paint_client.c VERBATIM)
        add_custom_command(OUTPUT ${CLIP_CLIENT}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -fno-builtin
                -Wl,--entry,raven_entry,--image-base,0x1d0000000,--no-insert-timestamp
                -o ${CLIP_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/clip_client.c -luser32 -lgdi32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/clip_client.c VERBATIM)
        # A window that resizes itself while it paints ends that paint and paints again.
        set(PAINT_RESIZE_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/paint-resize-client.exe)
        add_custom_command(OUTPUT ${PAINT_RESIZE_CLIENT}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -fno-builtin
                -Wl,--entry,raven_entry,--image-base,0x1d0000000,--no-insert-timestamp
                -o ${PAINT_RESIZE_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/paint_resize_client.c -luser32 -lgdi32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/paint_resize_client.c VERBATIM)
        add_custom_target(clip_pe_fixtures ALL DEPENDS ${CLIP_CLIENT} ${CLIP_PAINT_CLIENT} ${PAINT_RESIZE_CLIENT})
        add_test(NAME native_paint_resize COMMAND raven --run-process --execution=native --timeout-ms=30000 ${PAINT_RESIZE_CLIENT})
        set_tests_properties(native_paint_resize PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        # The thread that reads the user's input is not slowed by threads that only compute.
        set(INPUT_PRIORITY_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/input-priority-client.exe)
        add_custom_command(OUTPUT ${INPUT_PRIORITY_CLIENT}
            COMMAND ${RAVEN_MINGW64} -O1 -nostdlib -fno-stack-protector -fno-builtin
                -Wl,--entry,raven_entry,--image-base,0x1d0000000,--no-insert-timestamp
                -o ${INPUT_PRIORITY_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/input_priority_client.c -luser32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/input_priority_client.c VERBATIM)
        add_custom_target(input_priority_fixture ALL DEPENDS ${INPUT_PRIORITY_CLIENT})
        add_test(NAME native_input_priority COMMAND raven --run-process --execution=native --timeout-ms=30000 ${INPUT_PRIORITY_CLIENT})
        set_tests_properties(native_input_priority PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        add_executable(clip_test desktop/clip_test.cpp)
        target_link_libraries(clip_test PRIVATE raven_cpu)
        add_dependencies(clip_test clip_pe_fixtures raven-bootstrap)
        add_test(NAME native_clipping COMMAND clip_test $<TARGET_FILE:raven-bootstrap> ${CLIP_CLIENT})
        add_test(NAME native_clipping_cli COMMAND raven --run-process --execution=native ${CLIP_CLIENT})
        add_test(NAME native_control_clip_paint COMMAND clip_test $<TARGET_FILE:raven-bootstrap> ${CLIP_PAINT_CLIENT} --paint)
        set_tests_properties(native_clipping native_clipping_cli native_control_clip_paint PROPERTIES TIMEOUT 30)
        set_tests_properties(native_clipping_cli PROPERTIES PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
    endif()
    if(RAVEN_MINGW64)
        set(WINDOW_TEXT_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/window-text-client.exe)
        add_custom_command(OUTPUT ${WINDOW_TEXT_CLIENT}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -fno-builtin
                -Wl,--entry,raven_entry,--image-base,0x1cf000000,--no-insert-timestamp
                -o ${WINDOW_TEXT_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/window_text_client.c -luser32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/window_text_client.c VERBATIM)
        add_custom_target(window_text_pe_fixtures ALL DEPENDS ${WINDOW_TEXT_CLIENT})
        add_executable(window_text_test desktop/window_text_test.cpp)
        target_link_libraries(window_text_test PRIVATE raven_cpu)
        add_dependencies(window_text_test window_text_pe_fixtures raven-bootstrap)
        add_test(NAME native_window_text COMMAND window_text_test $<TARGET_FILE:raven-bootstrap> ${WINDOW_TEXT_CLIENT})
        add_test(NAME native_window_text_cli COMMAND raven --run-process --execution=native ${WINDOW_TEXT_CLIENT})
        set_tests_properties(native_window_text native_window_text_cli PROPERTIES TIMEOUT 30)
        set_tests_properties(native_window_text_cli PROPERTIES PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(COLOR_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/color-client.exe)
        add_custom_command(OUTPUT ${COLOR_CLIENT}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -fno-builtin
                -Wl,--entry,raven_entry,--image-base,0x1cc000000,--no-insert-timestamp
                -o ${COLOR_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/color_client.c -luser32 -lgdi32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/color_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/color_reference.h VERBATIM)
        add_custom_target(color_pe_fixtures ALL DEPENDS ${COLOR_CLIENT})
        add_executable(colors_test desktop/colors_test.cpp)
        target_link_libraries(colors_test PRIVATE raven_cpu)
        add_dependencies(colors_test color_pe_fixtures raven-bootstrap)
        add_test(NAME native_system_colors COMMAND colors_test $<TARGET_FILE:raven-bootstrap> ${COLOR_CLIENT})
        add_test(NAME native_system_colors_cli COMMAND raven --run-process --execution=native ${COLOR_CLIENT})
        set_tests_properties(native_system_colors native_system_colors_cli PROPERTIES TIMEOUT 30)
        set_tests_properties(native_system_colors_cli PROPERTIES PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
    endif()
    if(RAVEN_MINGW64 AND TARGET raven_text)
        set(CHILD_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/child-client.exe)
        set(CHILD_INPUT ${CMAKE_CURRENT_BINARY_DIR}/child-input.exe)
        add_custom_command(OUTPUT ${CHILD_CLIENT} ${CHILD_INPUT}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -fno-builtin
                -Wl,--entry,raven_entry,--image-base,0x1ca000000,--no-insert-timestamp
                -o ${CHILD_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/child_client.c -luser32 -lgdi32 -lkernel32
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -fno-builtin -DCHILD_INPUT
                -Wl,--entry,raven_entry,--image-base,0x1ca000000,--no-insert-timestamp
                -o ${CHILD_INPUT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/child_client.c -luser32 -lgdi32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/child_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/child_reference.h VERBATIM)
        set(CHILD_REJECT ${CMAKE_CURRENT_BINARY_DIR}/child-reject.exe)
        add_custom_command(OUTPUT ${CHILD_REJECT}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -fno-builtin
                -Wl,--entry,raven_entry,--image-base,0x1cb000000,--no-insert-timestamp
                -o ${CHILD_REJECT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/child_reject.c -luser32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/child_reject.c VERBATIM)
        add_custom_target(child_pe_fixtures ALL DEPENDS ${CHILD_CLIENT} ${CHILD_INPUT} ${CHILD_REJECT})
        add_executable(child_test desktop/child_test.cpp)
        target_link_libraries(child_test PRIVATE raven_cpu)
        add_dependencies(child_test child_pe_fixtures raven-bootstrap)
        add_test(NAME native_child_windows COMMAND child_test $<TARGET_FILE:raven-bootstrap> ${CHILD_CLIENT})
        add_test(NAME native_child_input COMMAND child_test $<TARGET_FILE:raven-bootstrap> ${CHILD_INPUT} --input)
        add_test(NAME native_child_rejection COMMAND child_test $<TARGET_FILE:raven-bootstrap> ${CHILD_REJECT} --reject)
        set_tests_properties(native_child_windows native_child_input native_child_rejection PROPERTIES TIMEOUT 30)
    endif()
    if(RAVEN_MINGW64 AND RAVEN_WINDRES AND PNG_FOUND)
        set(EXTRACT_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/extract-fixtures)
        file(MAKE_DIRECTORY ${EXTRACT_FIXTURES})
        file(WRITE ${EXTRACT_FIXTURES}/empty.bin "")
        file(WRITE ${EXTRACT_FIXTURES}/not-icon.txt "Not an icon file.\n")
        add_custom_command(OUTPUT ${EXTRACT_FIXTURES}/client.exe ${EXTRACT_FIXTURES}/icons.ico
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -fno-builtin
                -Wl,--entry,raven_entry,--image-base,0x1c7000000,--no-insert-timestamp
                -o ${EXTRACT_FIXTURES}/client.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/extract_client.c -luser32 -lgdi32 -lkernel32
            COMMAND ${CMAKE_COMMAND} -E copy ${RAVEN_TESTDATA_DIR}/native_loader/icon_resources.ico ${EXTRACT_FIXTURES}/icons.ico
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/extract_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/extract_reference.h ${RAVEN_TESTDATA_DIR}/native_loader/icon_resources.ico VERBATIM)
        add_custom_target(extract_pe_fixtures ALL DEPENDS ${EXTRACT_FIXTURES}/client.exe ${EXTRACT_FIXTURES}/icons.ico)
        add_executable(extract_test desktop/extract_test.cpp)
        target_link_libraries(extract_test PRIVATE raven_cpu)
        add_dependencies(extract_test extract_pe_fixtures desktop_pe_fixtures raven-bootstrap)
        add_test(NAME native_extract_icons_contract COMMAND extract_test $<TARGET_FILE:raven-bootstrap>
            ${EXTRACT_FIXTURES}/client.exe ${CMAKE_CURRENT_BINARY_DIR}/desktop-fixtures/icons.dll ${EXTRACT_FIXTURES}/icons.ico)
        set_tests_properties(native_extract_icons_contract PROPERTIES TIMEOUT 30)
    endif()
    if(RAVEN_MINGW64 AND RAVEN_WINDRES)
        set(MENU_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/menu-fixtures)
        add_custom_command(OUTPUT ${MENU_FIXTURES}/client.exe ${MENU_FIXTURES}/boundary.exe ${MENU_FIXTURES}/menus.dll
            COMMAND ${CMAKE_COMMAND} -E make_directory ${MENU_FIXTURES}
            COMMAND ${RAVEN_WINDRES} ${PROJECT_SOURCE_DIR}/testdata/native_loader/menu_resources.rc ${MENU_FIXTURES}/resources.o
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -shared -fno-stack-protector
                -Wl,--entry,0,--image-base,0x1c2000000,--no-insert-timestamp
                -o ${MENU_FIXTURES}/menus.dll ${MENU_FIXTURES}/resources.o
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x1c3000000,--no-insert-timestamp
                -o ${MENU_FIXTURES}/client.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/menu_client.c -lkernel32 -luser32
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -DMENU_BOUNDARY
                -Wl,--entry,raven_entry,--image-base,0x1c3000000,--no-insert-timestamp
                -o ${MENU_FIXTURES}/boundary.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/menu_client.c -lkernel32 -luser32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/menu_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/menu_resources.rc VERBATIM)
        add_custom_target(menu_pe_fixtures ALL DEPENDS ${MENU_FIXTURES}/client.exe ${MENU_FIXTURES}/boundary.exe ${MENU_FIXTURES}/menus.dll)
        add_executable(menu_test desktop/menu_test.cpp)
        target_link_libraries(menu_test PRIVATE raven_cpu)
        add_dependencies(menu_test menu_pe_fixtures)
        add_test(NAME native_menu_ownership COMMAND menu_test ${MENU_FIXTURES}/menus.dll)
        add_test(NAME native_menu_cli COMMAND raven --run-process --execution=native ${MENU_FIXTURES}/client.exe)
        add_test(NAME native_menu_boundary COMMAND raven --run-process --execution=native ${MENU_FIXTURES}/boundary.exe)
        set_tests_properties(native_menu_ownership PROPERTIES TIMEOUT 15)
        set_tests_properties(native_menu_cli native_menu_boundary PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
    endif()
    if(RAVEN_MINGW64 AND OPENSSL_FOUND)
        add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/bcrypt-client.exe
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-builtin -fno-stack-protector -Wl,--entry,raven_entry,--no-insert-timestamp
                -o ${CMAKE_CURRENT_BINARY_DIR}/bcrypt-client.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/bcrypt_client.c -lbcrypt -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/bcrypt_client.c VERBATIM)
        add_custom_target(bcrypt_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/bcrypt-client.exe)
        add_test(NAME native_bcrypt COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/bcrypt-client.exe)
        set_tests_properties(native_bcrypt PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/capi-session-client.exe
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-builtin -fno-stack-protector -Wl,--entry,raven_entry,--no-insert-timestamp
                -o ${CMAKE_CURRENT_BINARY_DIR}/capi-session-client.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/capi_session_client.c -ladvapi32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/capi_session_client.c VERBATIM)
        add_custom_target(capi_session_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/capi-session-client.exe)
        add_test(NAME native_capi_session_keys COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/capi-session-client.exe)
        set_tests_properties(native_capi_session_keys PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/capi-signature-client.exe
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-builtin -fno-stack-protector -Wl,--entry,raven_entry,--no-insert-timestamp
                -o ${CMAKE_CURRENT_BINARY_DIR}/capi-signature-client.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/capi_signature_client.c -ladvapi32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/capi_signature_client.c VERBATIM)
        add_custom_target(capi_signature_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/capi-signature-client.exe)
        add_test(NAME native_capi_signatures COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/capi-signature-client.exe)
        set_tests_properties(native_capi_signatures PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/checksum-client.exe
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-builtin -fno-stack-protector -Wl,--entry,raven_entry,--no-insert-timestamp
                -o ${CMAKE_CURRENT_BINARY_DIR}/checksum-client.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/checksum_client.c -limagehlp -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/checksum_client.c VERBATIM)
        add_custom_target(checksum_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/checksum-client.exe)
        add_test(NAME native_image_checksum COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/checksum-client.exe)
        set_tests_properties(native_image_checksum PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
    endif()
    # The Linux half of the VST 3 bridge, built when RAVEN_VST3_SDK_DIRECTORY names the output of scripts/provision-vst3.py: raven-vst.so,
    # the plugin a Linux host loads, which runs the Windows plugin under Raven; raven --add-vst makes one for a Windows plugin.
    # A host loads it into its own process, so a release builds it with the portable host binaries.
    set(RAVEN_VST3_SDK_DIRECTORY "" CACHE PATH "Directory holding the VST 3 interface headers provisioned by scripts/provision-vst3.py")
    if(RAVEN_VST3_SDK_DIRECTORY)
        if(NOT EXISTS "${RAVEN_VST3_SDK_DIRECTORY}/pluginterfaces/base/funknown.h")
            message(FATAL_ERROR "RAVEN_VST3_SDK_DIRECTORY must be the output of scripts/provision-vst3.py")
        endif()
        set(vst_source ${PROJECT_SOURCE_DIR}/native/guest/raven-vsthost)
        set(vst_interfaces ${RAVEN_VST3_SDK_DIRECTORY}/pluginterfaces/base/funknown.cpp ${RAVEN_VST3_SDK_DIRECTORY}/pluginterfaces/base/coreiids.cpp)
        add_library(raven_vst MODULE vst/plugin.cpp ${vst_source}/interfaces.cpp ${vst_interfaces})
        target_include_directories(raven_vst PRIVATE ${RAVEN_VST3_SDK_DIRECTORY} ${CMAKE_CURRENT_SOURCE_DIR})
        set_target_properties(raven_vst PROPERTIES PREFIX "" OUTPUT_NAME raven-vst CXX_VISIBILITY_PRESET hidden)
        target_compile_options(raven_vst PRIVATE -Wno-format)
        target_link_libraries(raven_vst PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
        # A Wayland host's editors show through the plugin's own compositor for the runtime (vst/wayland_relay.h).
        if(TARGET raven_wayland AND WAYLAND_SERVER_FOUND)
            target_sources(raven_vst PRIVATE vst/wayland_relay.cpp ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-protocol.c
                ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-server-protocol.h)
            target_include_directories(raven_vst PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
            target_compile_definitions(raven_vst PRIVATE RAVEN_VST_WAYLAND)
            target_link_libraries(raven_vst PRIVATE PkgConfig::WAYLAND_CLIENT PkgConfig::WAYLAND_SERVER)
        endif()
        set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/raven-vst.so)
    endif()
    if(RAVEN_MINGW64)
        set(NCCREATE_CHILD ${CMAKE_CURRENT_BINARY_DIR}/nccreate-child.exe)
        add_custom_command(OUTPUT ${NCCREATE_CHILD}
            COMMAND ${RAVEN_MINGW64} -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--no-insert-timestamp
                -o ${NCCREATE_CHILD} ${PROJECT_SOURCE_DIR}/testdata/native_loader/nccreate_child_client.c -lkernel32 -luser32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/nccreate_child_client.c VERBATIM)
        add_custom_target(nccreate_child_fixture ALL DEPENDS ${NCCREATE_CHILD})
        add_test(NAME native_nccreate_child COMMAND raven --run-process --execution=native ${NCCREATE_CHILD})
        set_tests_properties(native_nccreate_child PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(CLASS_MODULE ${CMAKE_CURRENT_BINARY_DIR}/class-module.dll)
        add_custom_command(OUTPUT ${CLASS_MODULE}
            COMMAND ${RAVEN_MINGW64} -shared -nostdlib -fno-stack-protector
                -Wl,--entry,DllMain,--image-base,0x1be000000,--no-insert-timestamp
                -o ${CLASS_MODULE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/class_module.c -lkernel32 -luser32 -lgdi32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/class_module.c VERBATIM)
        add_custom_target(class_module_fixture ALL DEPENDS ${CLASS_MODULE})
        foreach(CLASS_INFO_VARIANT IN ITEMS positive boundary)
            set(CLASS_INFO ${CMAKE_CURRENT_BINARY_DIR}/class-info-${CLASS_INFO_VARIANT}.exe)
            set(CLASS_INFO_OPTIONS)
            if(CLASS_INFO_VARIANT STREQUAL boundary)
                set(CLASS_INFO_OPTIONS -DRAVEN_CLASS_INFO_BOUNDARY)
            endif()
            add_custom_command(OUTPUT ${CLASS_INFO}
                COMMAND ${RAVEN_MINGW64} -nostdlib -fno-stack-protector ${CLASS_INFO_OPTIONS}
                    -Wl,--entry,raven_entry,--image-base,0x1bc000000,--no-insert-timestamp
                    -o ${CLASS_INFO} ${PROJECT_SOURCE_DIR}/testdata/native_loader/class_info_client.c -lkernel32 -luser32 -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/class_info_client.c VERBATIM)
            add_custom_target(class_info_${CLASS_INFO_VARIANT} ALL DEPENDS ${CLASS_INFO} ${CLASS_MODULE})
            add_test(NAME native_class_info_${CLASS_INFO_VARIANT} COMMAND raven --run-process --execution=native ${CLASS_INFO})
            set_tests_properties(native_class_info_${CLASS_INFO_VARIANT} PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        endforeach()
        set(CLASS_NAME ${CMAKE_CURRENT_BINARY_DIR}/class-name.exe)
        add_custom_command(OUTPUT ${CLASS_NAME}
            COMMAND ${RAVEN_MINGW64} -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--no-insert-timestamp
                -o ${CLASS_NAME} ${PROJECT_SOURCE_DIR}/testdata/native_loader/class_name_client.c -lkernel32 -luser32 -lgdi32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/class_name_client.c VERBATIM)
        add_custom_target(class_name_fixture ALL DEPENDS ${CLASS_NAME})
        add_test(NAME native_class_name_unicode COMMAND raven --run-process --execution=native ${CLASS_NAME})
        set_tests_properties(native_class_name_unicode PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
            ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/class-name-prefix)
        foreach(WINDOW_DATA_VARIANT IN ITEMS positive boundary)
            set(WINDOW_DATA ${CMAKE_CURRENT_BINARY_DIR}/window-data-${WINDOW_DATA_VARIANT}.exe)
            set(WINDOW_DATA_OPTIONS)
            if(WINDOW_DATA_VARIANT STREQUAL boundary)
                set(WINDOW_DATA_OPTIONS -DRAVEN_WINDOW_DATA_BOUNDARY)
            endif()
            add_custom_command(OUTPUT ${WINDOW_DATA}
                COMMAND ${RAVEN_MINGW64} -nostdlib -fno-stack-protector ${WINDOW_DATA_OPTIONS}
                    -Wl,--entry,raven_entry,--image-base,0x1ba000000,--no-insert-timestamp
                    -o ${WINDOW_DATA} ${PROJECT_SOURCE_DIR}/testdata/native_loader/window_data_client.c -lkernel32 -luser32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/window_data_client.c VERBATIM)
            add_custom_target(window_data_${WINDOW_DATA_VARIANT} ALL DEPENDS ${WINDOW_DATA})
            add_test(NAME native_window_data_${WINDOW_DATA_VARIANT} COMMAND raven --run-process --execution=native ${WINDOW_DATA})
            set_tests_properties(native_window_data_${WINDOW_DATA_VARIANT} PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        endforeach()
        set(CLASS_BACKGROUND ${CMAKE_CURRENT_BINARY_DIR}/class-background.exe)
        add_custom_command(OUTPUT ${CLASS_BACKGROUND}
            COMMAND ${RAVEN_MINGW64} -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x1b8000000,--no-insert-timestamp
                -o ${CLASS_BACKGROUND} ${PROJECT_SOURCE_DIR}/testdata/native_loader/class_background_client.c -lkernel32 -luser32 -lgdi32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/class_background_client.c VERBATIM)
        add_custom_target(class_background_fixture ALL DEPENDS ${CLASS_BACKGROUND})
        add_executable(class_background_test desktop/class_background_test.cpp)
        target_link_libraries(class_background_test PRIVATE raven_cpu)
        add_dependencies(class_background_test class_background_fixture raven-bootstrap)
        add_test(NAME native_class_background COMMAND class_background_test $<TARGET_FILE:raven-bootstrap> ${CLASS_BACKGROUND} ${CMAKE_CURRENT_BINARY_DIR}/class-background.bgra)
        set_tests_properties(native_class_background PROPERTIES TIMEOUT 20)
        set(SCROLLBAR_CLIP ${CMAKE_CURRENT_BINARY_DIR}/scrollbar-clip.exe)
        add_custom_command(OUTPUT ${SCROLLBAR_CLIP}
            COMMAND ${RAVEN_MINGW64} -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x1b8000000,--no-insert-timestamp
                -o ${SCROLLBAR_CLIP} ${PROJECT_SOURCE_DIR}/testdata/native_loader/scrollbar_clip_client.c -lkernel32 -luser32 -lgdi32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/scrollbar_clip_client.c VERBATIM)
        add_custom_target(scrollbar_clip_fixture ALL DEPENDS ${SCROLLBAR_CLIP})
        add_executable(scrollbar_clip_test desktop/scrollbar_clip_test.cpp)
        target_link_libraries(scrollbar_clip_test PRIVATE raven_cpu)
        add_dependencies(scrollbar_clip_test scrollbar_clip_fixture raven-bootstrap)
        add_test(NAME native_scrollbar_clip COMMAND scrollbar_clip_test $<TARGET_FILE:raven-bootstrap> ${SCROLLBAR_CLIP})
        set_tests_properties(native_scrollbar_clip PROPERTIES TIMEOUT 20)
        set(CLASS_BACKGROUND_BOUNDARY ${CMAKE_CURRENT_BINARY_DIR}/class-background-boundary.exe)
        add_custom_command(OUTPUT ${CLASS_BACKGROUND_BOUNDARY}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -DRAVEN_CLASS_BACKGROUND_BOUNDARY
                -Wl,--entry,raven_entry,--image-base,0x1b8000000,--no-insert-timestamp
                -o ${CLASS_BACKGROUND_BOUNDARY} ${PROJECT_SOURCE_DIR}/testdata/native_loader/class_background_client.c -lkernel32 -luser32 -lgdi32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/class_background_client.c VERBATIM)
        add_custom_target(class_background_boundary ALL DEPENDS ${CLASS_BACKGROUND_BOUNDARY})
        add_test(NAME native_class_background_boundary COMMAND raven --run-process --execution=native ${CLASS_BACKGROUND_BOUNDARY})
        set_tests_properties(native_class_background_boundary PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(RESIZE_FRAME ${CMAKE_CURRENT_BINARY_DIR}/resize-frame.exe)
        add_custom_command(OUTPUT ${RESIZE_FRAME}
            COMMAND ${RAVEN_MINGW64} -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x1b8000000,--no-insert-timestamp
                -o ${RESIZE_FRAME} ${PROJECT_SOURCE_DIR}/testdata/native_loader/resize_frame_client.c -lkernel32 -luser32 -lgdi32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/resize_frame_client.c VERBATIM)
        add_custom_target(resize_frame_fixture ALL DEPENDS ${RESIZE_FRAME})
        add_executable(resize_frame_test desktop/resize_frame_test.cpp)
        target_link_libraries(resize_frame_test PRIVATE raven_cpu)
        add_dependencies(resize_frame_test resize_frame_fixture raven-bootstrap)
        add_test(NAME native_resize_frame COMMAND resize_frame_test $<TARGET_FILE:raven-bootstrap> ${RESIZE_FRAME})
        set_tests_properties(native_resize_frame PROPERTIES TIMEOUT 20)
        set(EXIT_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/exit-fixtures)
        file(MAKE_DIRECTORY ${EXIT_FIXTURES})
        set(EXIT_OUTPUTS "")
        foreach(EXIT_DLL_CASE basic attach tls repeat fault)
            set(EXIT_DLL_DEFINE "")
            if(NOT EXIT_DLL_CASE STREQUAL "basic")
                string(TOUPPER "${EXIT_DLL_CASE}" EXIT_DLL_MODE)
                set(EXIT_DLL_DEFINE -DRAVEN_EXIT_${EXIT_DLL_MODE})
            endif()
            add_custom_command(OUTPUT ${EXIT_FIXTURES}/exit-${EXIT_DLL_CASE}.dll
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -shared -fno-stack-protector ${EXIT_DLL_DEFINE}
                    -Wl,--entry,DllMain,--image-base,0x1cf000000,--no-insert-timestamp
                    -o ${EXIT_FIXTURES}/exit-${EXIT_DLL_CASE}.dll ${PROJECT_SOURCE_DIR}/testdata/native_loader/exit_module.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/exit_module.c VERBATIM)
            list(APPEND EXIT_OUTPUTS ${EXIT_FIXTURES}/exit-${EXIT_DLL_CASE}.dll)
        endforeach()
        foreach(EXIT_MODE RANGE 0 8)
            add_custom_command(OUTPUT ${EXIT_FIXTURES}/exit-${EXIT_MODE}.exe
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -DRAVEN_EXIT_MODE=${EXIT_MODE}
                    -Wl,--entry,raven_entry,--image-base,0x1ce000000,--no-insert-timestamp
                    -o ${EXIT_FIXTURES}/exit-${EXIT_MODE}.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/exit_client.c -lkernel32 -luser32 -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/exit_client.c VERBATIM)
            list(APPEND EXIT_OUTPUTS ${EXIT_FIXTURES}/exit-${EXIT_MODE}.exe)
        endforeach()
        add_custom_target(exit_fixtures ALL DEPENDS ${EXIT_OUTPUTS})
        add_executable(exit_test nt/exit_test.cpp)
        target_link_libraries(exit_test PRIVATE raven_cpu)
        add_dependencies(exit_test exit_fixtures raven-bootstrap)
        add_test(NAME native_process_exit COMMAND exit_test $<TARGET_FILE:raven-bootstrap> ${EXIT_FIXTURES})
        set_tests_properties(native_process_exit PROPERTIES TIMEOUT 30)
        add_test(NAME native_process_exit_threaded COMMAND exit_test $<TARGET_FILE:raven-bootstrap> ${EXIT_FIXTURES})
        add_test(NAME native_process_exit_ptrace COMMAND exit_test $<TARGET_FILE:raven-bootstrap> ${EXIT_FIXTURES})
        set_tests_properties(native_process_exit_ptrace PROPERTIES TIMEOUT 30 ENVIRONMENT "RAVEN_PTRACE=1;RAVEN_PARALLEL=1")
        set_tests_properties(native_process_exit_threaded PROPERTIES TIMEOUT 30 ENVIRONMENT RAVEN_PARALLEL=1)
        set(TLS_ORDER_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/tls-order-fixtures)
        file(MAKE_DIRECTORY ${TLS_ORDER_FIXTURES})
        add_custom_command(OUTPUT ${TLS_ORDER_FIXTURES}/tls-order.dll
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -shared -fno-stack-protector
                -Wl,--entry,DllMain,--image-base,0x1bd000000,--no-insert-timestamp
                -o ${TLS_ORDER_FIXTURES}/tls-order.dll ${PROJECT_SOURCE_DIR}/testdata/native_loader/tls_order_module.c -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/tls_order_module.c VERBATIM)
        foreach(TLS_ORDER_CASE unload shutdown)
            set(TLS_ORDER_DEFINE "")
            if(TLS_ORDER_CASE STREQUAL "shutdown")
                set(TLS_ORDER_DEFINE -DRAVEN_TLS_ORDER_SHUTDOWN)
            endif()
            add_custom_command(OUTPUT ${TLS_ORDER_FIXTURES}/${TLS_ORDER_CASE}.exe
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector ${TLS_ORDER_DEFINE}
                    -Wl,--entry,raven_entry,--image-base,0x1bc000000,--no-insert-timestamp
                    -o ${TLS_ORDER_FIXTURES}/${TLS_ORDER_CASE}.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/tls_order_client.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/tls_order_client.c VERBATIM)
        endforeach()
        add_custom_target(tls_order_fixtures ALL DEPENDS ${TLS_ORDER_FIXTURES}/tls-order.dll ${TLS_ORDER_FIXTURES}/unload.exe ${TLS_ORDER_FIXTURES}/shutdown.exe)
        add_executable(tls_order_test nt/tls_order_test.cpp)
        target_link_libraries(tls_order_test PRIVATE raven_cpu)
        add_dependencies(tls_order_test tls_order_fixtures raven-bootstrap)
        add_test(NAME native_tls_detach_order COMMAND tls_order_test $<TARGET_FILE:raven-bootstrap> ${TLS_ORDER_FIXTURES})
        set_tests_properties(native_tls_detach_order PROPERTIES TIMEOUT 15)
        set(COMPATIBLE_BITMAP_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/compatible-bitmap.exe)
        add_custom_command(OUTPUT ${COMPATIBLE_BITMAP_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x1ba000000,--no-insert-timestamp
                -o ${COMPATIBLE_BITMAP_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/compatible_bitmap_client.c -lgdi32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/compatible_bitmap_client.c VERBATIM)
        add_custom_target(compatible_bitmap_fixture ALL DEPENDS ${COMPATIBLE_BITMAP_FIXTURE})
        add_test(NAME native_compatible_bitmap_cli COMMAND raven --run-process --execution=native ${COMPATIBLE_BITMAP_FIXTURE})
        set_tests_properties(native_compatible_bitmap_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(BITBLT_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/bitblt-fixture.exe)
        add_custom_command(OUTPUT ${BITBLT_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x1b8000000,--no-insert-timestamp
                -o ${BITBLT_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/bitblt_client.c -lgdi32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/bitblt_client.c VERBATIM)
        add_custom_target(bitblt_pe_fixture ALL DEPENDS ${BITBLT_FIXTURE})
        add_test(NAME native_bitblt_cli COMMAND raven --run-process --execution=native ${BITBLT_FIXTURE})
        set_tests_properties(native_bitblt_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(BRUSH_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/brush-fixture.exe)
        add_custom_command(OUTPUT ${BRUSH_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x1b6000000,--no-insert-timestamp
                -o ${BRUSH_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/brush_client.c -lgdi32 -luser32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/brush_client.c VERBATIM)
        add_custom_target(brush_pe_fixture ALL DEPENDS ${BRUSH_FIXTURE})
        add_test(NAME native_brush_cli COMMAND raven --run-process --execution=native ${BRUSH_FIXTURE})
        set_tests_properties(native_brush_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        if(TARGET raven_text)
            set(TEXT_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/text-fixture.exe)
            add_custom_command(OUTPUT ${TEXT_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1b0000000,--no-insert-timestamp
                    -o ${TEXT_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/text_client.c -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/text_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/text_reference.h VERBATIM)
            add_custom_target(text_pe_fixture ALL DEPENDS ${TEXT_FIXTURE})
            set(TEXT_BOUNDARY ${CMAKE_CURRENT_BINARY_DIR}/text-boundary.exe)
            add_custom_command(OUTPUT ${TEXT_BOUNDARY}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -DRAVEN_TEXT_BOUNDARY
                    -Wl,--entry,raven_entry,--image-base,0x1b0000000,--no-insert-timestamp
                    -o ${TEXT_BOUNDARY} ${PROJECT_SOURCE_DIR}/testdata/native_loader/text_client.c -lgdi32 -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/text_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/text_reference.h VERBATIM)
            add_custom_target(text_boundary_fixture ALL DEPENDS ${TEXT_BOUNDARY})
            add_test(NAME native_text_boundary COMMAND raven --run-process --execution=native --timeout-ms=30000 ${TEXT_BOUNDARY})
            set_tests_properties(native_text_boundary PROPERTIES TIMEOUT 40 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            # The fallback faces are optional host fonts, so the test only exists where both are installed.
            if(EXISTS /usr/share/fonts/truetype/dejavu/DejaVuSans.ttf AND EXISTS /usr/local/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc)
                set(TEXT_FALLBACK ${CMAKE_CURRENT_BINARY_DIR}/text-fallback.exe)
                add_custom_command(OUTPUT ${TEXT_FALLBACK}
                    COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                        -Wl,--entry,raven_entry,--image-base,0x1db000000,--no-insert-timestamp
                        -o ${TEXT_FALLBACK} ${PROJECT_SOURCE_DIR}/testdata/native_loader/text_fallback_client.c -lgdi32 -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/text_fallback_client.c VERBATIM)
                add_custom_target(text_fallback_fixture ALL DEPENDS ${TEXT_FALLBACK})
                add_test(NAME native_text_fallback COMMAND raven --run-process --execution=native --timeout-ms=30000 ${TEXT_FALLBACK})
                set_tests_properties(native_text_fallback PROPERTIES TIMEOUT 40 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            endif()
            add_test(NAME native_text_cli COMMAND raven --run-process --execution=native --timeout-ms=30000 ${TEXT_FIXTURE})
            set_tests_properties(native_text_cli PROPERTIES TIMEOUT 40 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            add_executable(text_client_test desktop/text_client_test.cpp)
            target_link_libraries(text_client_test PRIVATE raven_cpu)
            add_dependencies(text_client_test text_pe_fixture raven-bootstrap)
            add_test(NAME native_text_pixels COMMAND text_client_test $<TARGET_FILE:raven-bootstrap> ${TEXT_FIXTURE} ${CMAKE_CURRENT_BINARY_DIR}/text-output)
            set_tests_properties(native_text_pixels PROPERTIES TIMEOUT 40)
            set(ATOM_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/atom-client.exe)
            add_custom_command(OUTPUT ${ATOM_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O1 -o ${ATOM_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/atom_client.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/atom_client.c VERBATIM)
            add_custom_target(atom_fixture ALL DEPENDS ${ATOM_FIXTURE})
            add_test(NAME native_atoms COMMAND raven --run-process --execution=native ${ATOM_FIXTURE})
            set_tests_properties(native_atoms PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native process exited with status 0")
            set(LOCAL_REUSE_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/local-reuse-client.exe)
            add_custom_command(OUTPUT ${LOCAL_REUSE_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O1 -o ${LOCAL_REUSE_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/local_reuse_client.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/local_reuse_client.c VERBATIM)
            add_custom_target(local_reuse_fixture ALL DEPENDS ${LOCAL_REUSE_FIXTURE})
            add_test(NAME native_local_reuse COMMAND raven --run-process --execution=native ${LOCAL_REUSE_FIXTURE})
            set_tests_properties(native_local_reuse PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native process exited with status 0")
            set(SLOT_REUSE_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/slot-reuse-client.exe)
            add_custom_command(OUTPUT ${SLOT_REUSE_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O1 -o ${SLOT_REUSE_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/slot_reuse_client.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/slot_reuse_client.c VERBATIM)
            add_custom_target(slot_reuse_fixture ALL DEPENDS ${SLOT_REUSE_FIXTURE})
            add_test(NAME native_slot_reuse COMMAND raven --run-process --execution=native ${SLOT_REUSE_FIXTURE})
            set_tests_properties(native_slot_reuse PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native process exited with status 0")
            set(ZONE_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/zone-client.exe)
            add_custom_command(OUTPUT ${ZONE_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O1 -o ${ZONE_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/zone_client.c -lurlmon -lole32 -luuid
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/zone_client.c VERBATIM)
            add_custom_target(zone_fixture ALL DEPENDS ${ZONE_FIXTURE})
            add_test(NAME native_zones COMMAND raven --run-process --execution=native ${ZONE_FIXTURE})
            set_tests_properties(native_zones PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native process exited with status 0")
            set(TEXT_PAINT ${CMAKE_CURRENT_BINARY_DIR}/text-paint.exe)
            add_custom_command(OUTPUT ${TEXT_PAINT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1b4000000,--no-insert-timestamp
                    -o ${TEXT_PAINT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/text_paint_client.c -lkernel32 -luser32 -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/text_paint_client.c VERBATIM)
            add_custom_target(text_paint_fixture ALL DEPENDS ${TEXT_PAINT})
            add_executable(text_paint_test desktop/text_paint_test.cpp)
            target_link_libraries(text_paint_test PRIVATE raven_cpu)
            add_dependencies(text_paint_test text_paint_fixture raven-bootstrap)
            add_test(NAME native_text_paint COMMAND text_paint_test $<TARGET_FILE:raven-bootstrap> ${TEXT_PAINT} ${CMAKE_CURRENT_BINARY_DIR}/text-paint.bgra)
            set_tests_properties(native_text_paint PROPERTIES TIMEOUT 20)
        endif()
        set(FONT_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/font-fixture.exe)
        add_custom_command(OUTPUT ${FONT_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x1ab000000,--no-insert-timestamp
                -o ${FONT_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/font_client.c -lgdi32 -luser32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/font_client.c VERBATIM)
        add_custom_target(font_pe_fixture ALL DEPENDS ${FONT_FIXTURE})
        add_test(NAME native_font_cli COMMAND raven --run-process --execution=native ${FONT_FIXTURE})
        set_tests_properties(native_font_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(FONT_BOUNDARY ${CMAKE_CURRENT_BINARY_DIR}/font-boundary.exe)
        add_custom_command(OUTPUT ${FONT_BOUNDARY}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -DRAVEN_FONT_BOUNDARY
                -Wl,--entry,raven_entry,--image-base,0x1ab000000,--no-insert-timestamp
                -o ${FONT_BOUNDARY} ${PROJECT_SOURCE_DIR}/testdata/native_loader/font_client.c -lgdi32 -luser32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/font_client.c VERBATIM)
        add_custom_target(font_boundary_fixture ALL DEPENDS ${FONT_BOUNDARY})
        add_test(NAME native_font_boundary COMMAND raven --run-process --execution=native ${FONT_BOUNDARY})
        set_tests_properties(native_font_boundary PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(MEMORY_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/memory-fixture.exe)
        add_custom_command(OUTPUT ${MEMORY_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x196000000
                -o ${MEMORY_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/memory_client.c -lkernel32 -lntdll
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/memory_client.c VERBATIM)
        add_custom_target(memory_pe_fixture ALL DEPENDS ${MEMORY_FIXTURE})
        add_test(NAME native_memory_cli COMMAND raven --run-process --execution=native ${MEMORY_FIXTURE})
        set_tests_properties(native_memory_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(STRING_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/string-fixture.exe)
        add_custom_command(OUTPUT ${STRING_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x197000000
                -o ${STRING_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/string_client.c -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/string_client.c VERBATIM)
        add_custom_target(string_pe_fixture ALL DEPENDS ${STRING_FIXTURE})
        add_test(NAME native_string_cli COMMAND raven --run-process --execution=native ${STRING_FIXTURE})
        set_tests_properties(native_string_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(CLOCK_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/clock-fixture.exe)
        add_custom_command(OUTPUT ${CLOCK_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x197100000
                -o ${CLOCK_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/clock_client.c -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/clock_client.c VERBATIM)
        add_custom_target(clock_pe_fixture ALL DEPENDS ${CLOCK_FIXTURE})
        add_test(NAME native_clock_cli COMMAND raven --run-process --execution=native ${CLOCK_FIXTURE})
        set_tests_properties(native_clock_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        add_test(NAME native_parallel_clock_cli COMMAND raven --run-process --execution=native ${CLOCK_FIXTURE})
        set_tests_properties(native_parallel_clock_cli PROPERTIES TIMEOUT 15 ENVIRONMENT RAVEN_PARALLEL=1 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(SCREEN_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/screen-fixture.exe)
        add_custom_command(OUTPUT ${SCREEN_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x197200000
                -o ${SCREEN_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/screen_client.c -lgdi32 -luser32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/screen_client.c VERBATIM)
        add_custom_target(screen_pe_fixture ALL DEPENDS ${SCREEN_FIXTURE})
        add_test(NAME native_screen_dc_cli COMMAND raven --run-process --execution=native ${SCREEN_FIXTURE})
        set_tests_properties(native_screen_dc_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(WINDOW_STATE_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/window-state-fixture.exe)
        add_custom_command(OUTPUT ${WINDOW_STATE_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x197300000
                -o ${WINDOW_STATE_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/window_state_client.c -luser32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/window_state_client.c VERBATIM)
        add_custom_target(window_state_pe_fixture ALL DEPENDS ${WINDOW_STATE_FIXTURE})
        add_test(NAME native_window_state_cli COMMAND raven --run-process --execution=native ${WINDOW_STATE_FIXTURE})
        set_tests_properties(native_window_state_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(LOCALE_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/locale-fixture.exe)
        add_custom_command(OUTPUT ${LOCALE_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x197400000
                -o ${LOCALE_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/locale_client.c -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/locale_client.c VERBATIM)
        add_custom_target(locale_pe_fixture ALL DEPENDS ${LOCALE_FIXTURE})
        add_test(NAME native_locale_cli COMMAND raven --run-process --execution=native ${LOCALE_FIXTURE})
        set_tests_properties(native_locale_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(MENU_POSITION_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/menu-position-fixture.exe)
        add_custom_command(OUTPUT ${MENU_POSITION_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x197500000
                -o ${MENU_POSITION_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/menu_position_client.c -luser32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/menu_position_client.c VERBATIM)
        add_custom_target(menu_position_pe_fixture ALL DEPENDS ${MENU_POSITION_FIXTURE})
        add_test(NAME native_menu_position_cli COMMAND raven --run-process --execution=native ${MENU_POSITION_FIXTURE})
        set_tests_properties(native_menu_position_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(BITMAP_OBJECT_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/bitmap-object-fixture.exe)
        add_custom_command(OUTPUT ${BITMAP_OBJECT_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x197600000
                -o ${BITMAP_OBJECT_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/bitmap_object_client.c -lgdi32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/bitmap_object_client.c VERBATIM)
        add_custom_target(bitmap_object_pe_fixture ALL DEPENDS ${BITMAP_OBJECT_FIXTURE})
        add_test(NAME native_bitmap_object_cli COMMAND raven --run-process --execution=native ${BITMAP_OBJECT_FIXTURE})
        set_tests_properties(native_bitmap_object_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(PURE_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/pure-fixture.exe)
        add_custom_command(OUTPUT ${PURE_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x197700000
                -o ${PURE_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/pure_client.c -luxtheme -lshlwapi -lgdi32 -luser32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/pure_client.c VERBATIM)
        add_custom_target(pure_pe_fixture ALL DEPENDS ${PURE_FIXTURE})
        add_test(NAME native_pure_cli COMMAND raven --run-process --execution=native ${PURE_FIXTURE})
        set_tests_properties(native_pure_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(THEME_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/theme-fixture.exe)
        add_custom_command(OUTPUT ${THEME_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -Wl,--entry,raven_entry,--no-insert-timestamp
                -o ${THEME_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/theme_client.c -luxtheme -lgdi32 -luser32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/theme_client.c VERBATIM)
        add_custom_target(theme_pe_fixture ALL DEPENDS ${THEME_FIXTURE})
        add_test(NAME native_theme_dark_cli COMMAND raven --run-process --execution=native ${THEME_FIXTURE})
        set_tests_properties(native_theme_dark_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(DC_ATTRIBUTE_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/dc-attribute-fixture.exe)
        add_custom_command(OUTPUT ${DC_ATTRIBUTE_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x197800000
                -o ${DC_ATTRIBUTE_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/dc_attribute_client.c -lgdi32 -luser32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/dc_attribute_client.c VERBATIM)
        add_custom_target(dc_attribute_pe_fixture ALL DEPENDS ${DC_ATTRIBUTE_FIXTURE})
        add_test(NAME native_dc_attribute_cli COMMAND raven --run-process --execution=native ${DC_ATTRIBUTE_FIXTURE})
        set_tests_properties(native_dc_attribute_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(TRANSPARENT_CHILD_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/transparent-child-fixture.exe)
        add_custom_command(OUTPUT ${TRANSPARENT_CHILD_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -Wl,--entry,raven_entry,--no-insert-timestamp
                -o ${TRANSPARENT_CHILD_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/transparent_child_client.c -lgdi32 -luser32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/transparent_child_client.c VERBATIM)
        add_custom_target(transparent_child_pe_fixture ALL DEPENDS ${TRANSPARENT_CHILD_FIXTURE})
        add_test(NAME native_transparent_child_cli COMMAND raven --run-process --execution=native ${TRANSPARENT_CHILD_FIXTURE})
        set_tests_properties(native_transparent_child_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(RELEASE_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/release-fixture.exe)
        add_custom_command(OUTPUT ${RELEASE_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x197900000
                -o ${RELEASE_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/release_client.c -lgdi32 -luser32 -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/release_client.c VERBATIM)
        add_custom_target(release_pe_fixture ALL DEPENDS ${RELEASE_FIXTURE})
        add_test(NAME native_release_cli COMMAND raven --run-process --execution=native ${RELEASE_FIXTURE})
        set_tests_properties(native_release_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(SYSTEM_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/system-fixture.exe)
        add_custom_command(OUTPUT ${SYSTEM_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x198000000
                -o ${SYSTEM_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/system_client.c -lkernel32 -lntdll
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/system_client.c VERBATIM)
        add_custom_target(system_pe_fixture ALL DEPENDS ${SYSTEM_FIXTURE})
        add_test(NAME native_system_cli COMMAND raven --run-process --execution=native ${SYSTEM_FIXTURE})
        set_tests_properties(native_system_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        # An installer carries its payload after the image: a program grown past 1 GiB by data after its sections still runs. The copy is
        # a sparse file, so it takes no room on disk.
        add_test(NAME native_large_program COMMAND sh -c "cp \"$1\" \"$2\" && truncate -s 1300M \"$2\" && \"$0\" --run-process --execution=native \"$2\"; status=$?; rm -f \"$2\"; exit $status"
            $<TARGET_FILE:raven> ${SYSTEM_FIXTURE} ${CMAKE_CURRENT_BINARY_DIR}/large-program.exe)
        set_tests_properties(native_large_program PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(EVENT_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/event-fixture.exe)
        add_custom_command(OUTPUT ${EVENT_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x199000000
                -o ${EVENT_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/event_client.c -lkernel32 -lntdll
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/event_client.c VERBATIM)
        add_custom_target(event_pe_fixture ALL DEPENDS ${EVENT_FIXTURE})
        add_test(NAME native_event_cli COMMAND raven --run-process --execution=native ${EVENT_FIXTURE})
        set_tests_properties(native_event_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(WINDOW_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/window-fixture.exe)
        add_custom_command(OUTPUT ${WINDOW_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -nostdlib
                -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                -o ${WINDOW_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/window_client.c -lkernel32 -luser32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/window_client.c VERBATIM)
        add_custom_target(window_pe_fixture ALL DEPENDS ${WINDOW_FIXTURE})
        set(OUTER_SURFACE_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/outer-surface.exe)
        add_custom_command(OUTPUT ${OUTER_SURFACE_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x1a4000000
                -o ${OUTER_SURFACE_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/outer_surface_client.c -lkernel32 -luser32 -lgdi32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/outer_surface_client.c VERBATIM)
        add_custom_target(outer_surface_pe_fixture ALL DEPENDS ${OUTER_SURFACE_FIXTURE})
        add_test(NAME native_outer_surface_cli COMMAND raven --run-process --execution=native ${OUTER_SURFACE_FIXTURE})
        set_tests_properties(native_outer_surface_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(NONCLIENT_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/nonclient-metrics.exe)
        set(NONCLIENT_BOUNDARY ${CMAKE_CURRENT_BINARY_DIR}/nonclient-metrics-boundary.exe)
        add_custom_command(OUTPUT ${NONCLIENT_FIXTURE} ${NONCLIENT_BOUNDARY}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                -o ${NONCLIENT_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/nonclient_client.c -lkernel32 -luser32
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -DRAVEN_NONCLIENT_BOUNDARY
                -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                -o ${NONCLIENT_BOUNDARY} ${PROJECT_SOURCE_DIR}/testdata/native_loader/nonclient_client.c -lkernel32 -luser32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/nonclient_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/nonclient_reference.h VERBATIM)
        add_custom_target(nonclient_pe_fixture ALL DEPENDS ${NONCLIENT_FIXTURE} ${NONCLIENT_BOUNDARY})
        add_executable(nonclient_test desktop/nonclient_test.cpp)
        target_link_libraries(nonclient_test PRIVATE raven_cpu)
        add_dependencies(nonclient_test nonclient_pe_fixture raven-bootstrap)
        add_test(NAME native_nonclient_contract COMMAND nonclient_test $<TARGET_FILE:raven-bootstrap> ${NONCLIENT_FIXTURE})
        add_test(NAME native_nonclient_cli COMMAND raven --run-process --execution=native ${NONCLIENT_FIXTURE})
        add_test(NAME native_nonclient_boundary COMMAND raven --run-process --execution=native ${NONCLIENT_BOUNDARY})
        set_tests_properties(native_nonclient_contract PROPERTIES TIMEOUT 15)
        set_tests_properties(native_nonclient_cli native_nonclient_boundary PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(CREATION_DC_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/creation-dc.exe)
        add_custom_command(OUTPUT ${CREATION_DC_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                -o ${CREATION_DC_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/creation_dc_client.c -lkernel32 -luser32 -lgdi32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/creation_dc_client.c VERBATIM)
        add_custom_target(creation_dc_fixture ALL DEPENDS ${CREATION_DC_FIXTURE})
        add_executable(creation_dc_test desktop/creation_dc_test.cpp)
        target_link_libraries(creation_dc_test PRIVATE raven_cpu)
        add_dependencies(creation_dc_test creation_dc_fixture raven-bootstrap)
        add_test(NAME native_creation_dc COMMAND creation_dc_test $<TARGET_FILE:raven-bootstrap> ${CREATION_DC_FIXTURE})
        set_tests_properties(native_creation_dc PROPERTIES TIMEOUT 15)
        set(CREATION_DC_BOUNDARY ${CMAKE_CURRENT_BINARY_DIR}/creation-dc-boundary.exe)
        add_custom_command(OUTPUT ${CREATION_DC_BOUNDARY}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -DRAVEN_DC_BOUNDARY
                -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                -o ${CREATION_DC_BOUNDARY} ${PROJECT_SOURCE_DIR}/testdata/native_loader/creation_dc_client.c -lkernel32 -luser32 -lgdi32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/creation_dc_client.c VERBATIM)
        add_custom_target(creation_dc_boundary_fixture ALL DEPENDS ${CREATION_DC_BOUNDARY})
        add_dependencies(creation_dc_test creation_dc_boundary_fixture)
        add_test(NAME native_creation_dc_boundary COMMAND creation_dc_test $<TARGET_FILE:raven-bootstrap> ${CREATION_DC_BOUNDARY} boundary)
        set_tests_properties(native_creation_dc_boundary PROPERTIES TIMEOUT 15)
        if(TARGET raven_text)
            set(OUTER_SURFACE_VISIBLE ${CMAKE_CURRENT_BINARY_DIR}/outer-surface-visible.exe)
            add_custom_command(OUTPUT ${OUTER_SURFACE_VISIBLE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -DVISIBLE_SURFACE
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${OUTER_SURFACE_VISIBLE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/outer_surface_client.c -lkernel32 -luser32 -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/outer_surface_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/icon_data.h VERBATIM)
            add_custom_target(outer_surface_visible_fixture ALL DEPENDS ${OUTER_SURFACE_VISIBLE})
            set(DIALOG_FRAME_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/dialog-frame.exe)
            add_custom_command(OUTPUT ${DIALOG_FRAME_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${DIALOG_FRAME_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/dialog_frame_client.c -lkernel32 -luser32 -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/dialog_frame_client.c VERBATIM)
            add_custom_target(dialog_frame_fixture ALL DEPENDS ${DIALOG_FRAME_FIXTURE})
            add_executable(dialog_frame_test desktop/dialog_frame_test.cpp)
            target_link_libraries(dialog_frame_test PRIVATE raven_cpu)
            add_dependencies(dialog_frame_test dialog_frame_fixture raven-bootstrap)
            add_test(NAME native_dialog_frame COMMAND dialog_frame_test $<TARGET_FILE:raven-bootstrap> ${DIALOG_FRAME_FIXTURE})
            set_tests_properties(native_dialog_frame PROPERTIES TIMEOUT 15)
            set(DESTROYED_FRAME_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/destroyed-frame.exe)
            add_custom_command(OUTPUT ${DESTROYED_FRAME_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -DDESTROYED_FRAME
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${DESTROYED_FRAME_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/dialog_frame_client.c -lkernel32 -luser32 -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/dialog_frame_client.c VERBATIM)
            add_custom_target(destroyed_frame_fixture ALL DEPENDS ${DESTROYED_FRAME_FIXTURE})
            add_dependencies(dialog_frame_test destroyed_frame_fixture)
            add_test(NAME native_destroyed_child_frame COMMAND dialog_frame_test $<TARGET_FILE:raven-bootstrap> ${DESTROYED_FRAME_FIXTURE} destroyed)
            set_tests_properties(native_destroyed_child_frame PROPERTIES TIMEOUT 15)
            set(CLIPPED_FRAME_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/clipped-frame.exe)
            add_custom_command(OUTPUT ${CLIPPED_FRAME_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -DCLIPPED_FRAME
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${CLIPPED_FRAME_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/dialog_frame_client.c -lkernel32 -luser32 -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/dialog_frame_client.c VERBATIM)
            add_custom_target(clipped_frame_fixture ALL DEPENDS ${CLIPPED_FRAME_FIXTURE})
            add_dependencies(dialog_frame_test clipped_frame_fixture)
            add_test(NAME native_clipped_child_frame COMMAND dialog_frame_test $<TARGET_FILE:raven-bootstrap> ${CLIPPED_FRAME_FIXTURE} clipped)
            set_tests_properties(native_clipped_child_frame PROPERTIES TIMEOUT 15)
            set(BUTTON_CORNER_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/button-corner.exe)
            add_custom_command(OUTPUT ${BUTTON_CORNER_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${BUTTON_CORNER_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/button_corner_client.c -lkernel32 -luser32 -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/button_corner_client.c VERBATIM)
            add_custom_target(button_corner_fixture ALL DEPENDS ${BUTTON_CORNER_FIXTURE})
            add_test(NAME native_button_parent_corners COMMAND raven --run-process --execution=native ${BUTTON_CORNER_FIXTURE})
            set_tests_properties(native_button_parent_corners PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            set(ITALIC_FACE_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/italic-face.exe)
            add_custom_command(OUTPUT ${ITALIC_FACE_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${ITALIC_FACE_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/italic_face_client.c -lkernel32 -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/italic_face_client.c VERBATIM)
            add_custom_target(italic_face_fixture ALL DEPENDS ${ITALIC_FACE_FIXTURE})
            add_test(NAME native_italic_face_enumeration COMMAND raven --run-process --execution=native ${ITALIC_FACE_FIXTURE})
            set_tests_properties(native_italic_face_enumeration PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            set(TOKEN_MEMBERSHIP_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/token-membership.exe)
            add_custom_command(OUTPUT ${TOKEN_MEMBERSHIP_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${TOKEN_MEMBERSHIP_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/token_membership_client.c -lkernel32 -ladvapi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/token_membership_client.c VERBATIM)
            add_custom_target(token_membership_fixture ALL DEPENDS ${TOKEN_MEMBERSHIP_FIXTURE})
            add_test(NAME native_token_membership COMMAND raven --run-process --execution=native ${TOKEN_MEMBERSHIP_FIXTURE})
            set_tests_properties(native_token_membership PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            set(SECTION_VIEWS_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/section-views.exe)
            add_custom_command(OUTPUT ${SECTION_VIEWS_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${SECTION_VIEWS_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/section_views_client.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/section_views_client.c VERBATIM)
            add_custom_target(section_views_fixture ALL DEPENDS ${SECTION_VIEWS_FIXTURE})
            add_test(NAME native_section_views_share_pages COMMAND raven --run-process --execution=native ${SECTION_VIEWS_FIXTURE})
            set_tests_properties(native_section_views_share_pages PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            set(POSITION_CHANGED_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/position-changed.exe)
            add_custom_command(OUTPUT ${POSITION_CHANGED_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${POSITION_CHANGED_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/position_changed_client.c -lkernel32 -luser32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/position_changed_client.c VERBATIM)
            add_custom_target(position_changed_fixture ALL DEPENDS ${POSITION_CHANGED_FIXTURE})
            add_test(NAME native_position_changed_messages COMMAND raven --run-process --execution=native ${POSITION_CHANGED_FIXTURE})
            set_tests_properties(native_position_changed_messages PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            set(STRETCH_WORLD_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/stretch-world.exe)
            add_custom_command(OUTPUT ${STRETCH_WORLD_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${STRETCH_WORLD_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/stretch_world_client.c -lkernel32 -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/stretch_world_client.c VERBATIM)
            add_custom_target(stretch_world_fixture ALL DEPENDS ${STRETCH_WORLD_FIXTURE})
            add_test(NAME native_stretch_dibits_world COMMAND raven --run-process --execution=native ${STRETCH_WORLD_FIXTURE})
            set_tests_properties(native_stretch_dibits_world PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            set(MAXIMIZED_EDGES_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/maximized-edges.exe)
            add_custom_command(OUTPUT ${MAXIMIZED_EDGES_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${MAXIMIZED_EDGES_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/maximized_edges_client.c -lkernel32 -luser32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/maximized_edges_client.c VERBATIM)
            add_custom_target(maximized_edges_fixture ALL DEPENDS ${MAXIMIZED_EDGES_FIXTURE})
            add_test(NAME native_maximized_edges COMMAND raven --run-process --execution=native ${MAXIMIZED_EDGES_FIXTURE})
            set_tests_properties(native_maximized_edges PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            set(UNCOVERED_SIBLING_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/uncovered-sibling.exe)
            add_custom_command(OUTPUT ${UNCOVERED_SIBLING_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${UNCOVERED_SIBLING_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/uncovered_sibling_client.c -lkernel32 -luser32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/uncovered_sibling_client.c VERBATIM)
            add_custom_target(uncovered_sibling_fixture ALL DEPENDS ${UNCOVERED_SIBLING_FIXTURE})
            add_test(NAME native_uncovered_sibling_repaint COMMAND raven --run-process --execution=native ${UNCOVERED_SIBLING_FIXTURE})
            set_tests_properties(native_uncovered_sibling_repaint PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            set(OWNER_ACTIVATION_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/owner-activation.exe)
            add_custom_command(OUTPUT ${OWNER_ACTIVATION_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${OWNER_ACTIVATION_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/owner_activation_client.c -lkernel32 -luser32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/owner_activation_client.c VERBATIM)
            add_custom_target(owner_activation_fixture ALL DEPENDS ${OWNER_ACTIVATION_FIXTURE})
            add_test(NAME native_owner_activation COMMAND raven --run-process --execution=native ${OWNER_ACTIVATION_FIXTURE})
            set_tests_properties(native_owner_activation PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            set(SEND_CALLBACK_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/send-callback.exe)
            add_custom_command(OUTPUT ${SEND_CALLBACK_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${SEND_CALLBACK_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/send_callback_client.c -lkernel32 -luser32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/send_callback_client.c VERBATIM)
            add_custom_target(send_callback_fixture ALL DEPENDS ${SEND_CALLBACK_FIXTURE})
            add_test(NAME native_send_message_callback COMMAND raven --run-process --execution=native ${SEND_CALLBACK_FIXTURE})
            set_tests_properties(native_send_message_callback PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            set(IMM_DISABLE_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/imm-disable.exe)
            add_custom_command(OUTPUT ${IMM_DISABLE_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -Wl,--entry,raven_entry,--no-insert-timestamp
                    -o ${IMM_DISABLE_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/imm_disable_client.c -lkernel32 -limm32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/imm_disable_client.c VERBATIM)
            add_custom_target(imm_disable_fixture ALL DEPENDS ${IMM_DISABLE_FIXTURE})
            add_test(NAME native_imm_disable COMMAND raven --run-process --execution=native ${IMM_DISABLE_FIXTURE})
            set_tests_properties(native_imm_disable PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            set(THREAD_BACKGROUND_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/thread-background.exe)
            add_custom_command(OUTPUT ${THREAD_BACKGROUND_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${THREAD_BACKGROUND_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/thread_background_client.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/thread_background_client.c VERBATIM)
            add_custom_target(thread_background_fixture ALL DEPENDS ${THREAD_BACKGROUND_FIXTURE})
            add_test(NAME native_thread_background_mode COMMAND raven --run-process --execution=native ${THREAD_BACKGROUND_FIXTURE})
            set_tests_properties(native_thread_background_mode PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            set(INHERIT_LIST_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/inherit-list.exe)
            add_custom_command(OUTPUT ${INHERIT_LIST_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${INHERIT_LIST_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/inherit_list_client.c -luser32 -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/inherit_list_client.c VERBATIM)
            add_custom_target(inherit_list_fixture ALL DEPENDS ${INHERIT_LIST_FIXTURE})
            add_test(NAME native_inherit_list COMMAND raven --run-process --execution=native ${INHERIT_LIST_FIXTURE})
            set_tests_properties(native_inherit_list PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            set(MENU_TRACK_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/menu-track.exe)
            add_custom_command(OUTPUT ${MENU_TRACK_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${MENU_TRACK_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/menu_track_client.c -lkernel32 -luser32 -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/menu_track_client.c VERBATIM)
            add_custom_target(menu_track_fixture ALL DEPENDS ${MENU_TRACK_FIXTURE})
            add_executable(menu_track_test desktop/menu_track_test.cpp)
            target_link_libraries(menu_track_test PRIVATE raven_cpu)
            add_dependencies(menu_track_test menu_track_fixture raven-bootstrap)
            add_test(NAME native_menu_submenu_click COMMAND menu_track_test $<TARGET_FILE:raven-bootstrap> ${MENU_TRACK_FIXTURE})
            set_tests_properties(native_menu_submenu_click PROPERTIES TIMEOUT 15)
            set(MENU_END_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/menu-end.exe)
            add_custom_command(OUTPUT ${MENU_END_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${MENU_END_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/menu_end_client.c -lkernel32 -luser32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/menu_end_client.c VERBATIM)
            add_custom_target(menu_end_fixture ALL DEPENDS ${MENU_END_FIXTURE})
            add_executable(menu_end_test desktop/menu_end_test.cpp)
            target_link_libraries(menu_end_test PRIVATE raven_cpu)
            add_dependencies(menu_end_test menu_end_fixture raven-bootstrap)
            add_test(NAME native_menu_end_from_thread COMMAND menu_end_test $<TARGET_FILE:raven-bootstrap> ${MENU_END_FIXTURE})
            set_tests_properties(native_menu_end_from_thread PROPERTIES TIMEOUT 30)
            add_executable(outer_surface_test desktop/outer_surface_test.cpp)
            target_link_libraries(outer_surface_test PRIVATE raven_cpu)
            add_dependencies(outer_surface_test outer_surface_visible_fixture raven-bootstrap)
            add_test(NAME native_outer_surface_visible COMMAND outer_surface_test $<TARGET_FILE:raven-bootstrap> ${OUTER_SURFACE_VISIBLE})
            set_tests_properties(native_outer_surface_visible PROPERTIES TIMEOUT 15)
            set(OUTER_SURFACE_INPUT ${CMAKE_CURRENT_BINARY_DIR}/outer-surface-input.exe)
            add_custom_command(OUTPUT ${OUTER_SURFACE_INPUT}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -DVISIBLE_SURFACE -DINPUT_SURFACE
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${OUTER_SURFACE_INPUT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/outer_surface_client.c -lkernel32 -luser32 -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/outer_surface_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/icon_data.h VERBATIM)
            add_custom_target(outer_surface_input_fixture ALL DEPENDS ${OUTER_SURFACE_INPUT})
            add_dependencies(outer_surface_test outer_surface_input_fixture)
            add_test(NAME native_outer_surface_input COMMAND outer_surface_test $<TARGET_FILE:raven-bootstrap> ${OUTER_SURFACE_INPUT} input)
            set_tests_properties(native_outer_surface_input PROPERTIES TIMEOUT 15)
            set(OUTER_SURFACE_PAINT ${CMAKE_CURRENT_BINARY_DIR}/outer-surface-paint.exe)
            add_custom_command(OUTPUT ${OUTER_SURFACE_PAINT}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -DVISIBLE_SURFACE -DPAINT_SURFACE
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${OUTER_SURFACE_PAINT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/outer_surface_client.c -lkernel32 -luser32 -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/outer_surface_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/icon_data.h VERBATIM)
            add_custom_target(outer_surface_paint_fixture ALL DEPENDS ${OUTER_SURFACE_PAINT})
            add_dependencies(outer_surface_test outer_surface_paint_fixture)
            add_test(NAME native_outer_surface_paint COMMAND outer_surface_test $<TARGET_FILE:raven-bootstrap> ${OUTER_SURFACE_PAINT} capture ${CMAKE_CURRENT_BINARY_DIR}/outer-surface-paint.bgra)
            set_tests_properties(native_outer_surface_paint PROPERTIES TIMEOUT 15)
            set(FRAME_HOVER_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/frame-hover.exe)
            add_custom_command(OUTPUT ${FRAME_HOVER_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${FRAME_HOVER_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/frame_hover_client.c -lkernel32 -luser32 -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/frame_hover_client.c VERBATIM)
            add_custom_target(frame_hover_fixture ALL DEPENDS ${FRAME_HOVER_FIXTURE})
            add_executable(frame_hover_test desktop/frame_hover_test.cpp)
            target_link_libraries(frame_hover_test PRIVATE raven_cpu)
            add_dependencies(frame_hover_test frame_hover_fixture raven-bootstrap)
            add_test(NAME native_frame_hover COMMAND frame_hover_test $<TARGET_FILE:raven-bootstrap> ${FRAME_HOVER_FIXTURE})
            set_tests_properties(native_frame_hover PROPERTIES TIMEOUT 15)
            set(FRAME_RESTORE_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/frame-restore.exe)
            add_custom_command(OUTPUT ${FRAME_RESTORE_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${FRAME_RESTORE_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/frame_restore_client.c -lkernel32 -luser32 -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/frame_restore_client.c VERBATIM)
            add_custom_target(frame_restore_fixture ALL DEPENDS ${FRAME_RESTORE_FIXTURE})
            set(FULL_SCREEN_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/full-screen.exe)
            add_custom_command(OUTPUT ${FULL_SCREEN_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4800000,--no-insert-timestamp
                    -o ${FULL_SCREEN_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/full_screen_client.c -lkernel32 -luser32 -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/full_screen_client.c VERBATIM)
            add_custom_target(full_screen_fixture ALL DEPENDS ${FULL_SCREEN_FIXTURE})
            add_executable(full_screen_test desktop/full_screen_test.cpp)
            target_link_libraries(full_screen_test PRIVATE raven_cpu)
            add_dependencies(full_screen_test full_screen_fixture raven-bootstrap)
            add_test(NAME native_full_screen COMMAND full_screen_test $<TARGET_FILE:raven-bootstrap> ${FULL_SCREEN_FIXTURE})
            set_tests_properties(native_full_screen PROPERTIES TIMEOUT 30)
            set(MAXIMIZED_BORDER_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/maximized-border.exe)
            add_custom_command(OUTPUT ${MAXIMIZED_BORDER_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--no-insert-timestamp
                    -o ${MAXIMIZED_BORDER_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/maximized_border_client.c -lkernel32 -luser32 -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/maximized_border_client.c VERBATIM)
            add_custom_target(maximized_border_fixture ALL DEPENDS ${MAXIMIZED_BORDER_FIXTURE})
            if(RAVEN_MINGW32)
                set(MAXIMIZED_BORDER32_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/maximized-border32.exe)
                add_custom_command(OUTPUT ${MAXIMIZED_BORDER32_FIXTURE}
                    COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector
                        -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${MAXIMIZED_BORDER32_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/maximized_border_client.c -lkernel32 -luser32 -lgdi32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/maximized_border_client.c VERBATIM)
                add_custom_target(maximized_border32_fixture ALL DEPENDS ${MAXIMIZED_BORDER32_FIXTURE})
            endif()
            set(PICKER_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/picker-client.exe)
            add_custom_command(OUTPUT ${PICKER_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,raven_entry,--no-insert-timestamp
                    -o ${PICKER_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/picker_client.c -lcomdlg32 -lole32 -lruntimeobject -luuid -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/picker_client.c VERBATIM)
            add_custom_target(picker_fixture ALL DEPENDS ${PICKER_FIXTURE})
            add_executable(frame_restore_test desktop/frame_restore_test.cpp)
            target_link_libraries(frame_restore_test PRIVATE raven_cpu)
            add_dependencies(frame_restore_test frame_restore_fixture raven-bootstrap)
            add_test(NAME native_frame_restore COMMAND frame_restore_test $<TARGET_FILE:raven-bootstrap> ${FRAME_RESTORE_FIXTURE})
            set_tests_properties(native_frame_restore PROPERTIES TIMEOUT 30)
            set(OWNED_PLACE_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/owned-place.exe)
            add_custom_command(OUTPUT ${OWNED_PLACE_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${OWNED_PLACE_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/owned_place_client.c -lkernel32 -luser32 -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/owned_place_client.c VERBATIM)
            add_custom_target(owned_place_fixture ALL DEPENDS ${OWNED_PLACE_FIXTURE})
            add_executable(owned_place_test desktop/owned_place_test.cpp)
            target_link_libraries(owned_place_test PRIVATE raven_cpu)
            add_dependencies(owned_place_test owned_place_fixture raven-bootstrap)
            add_test(NAME native_owned_place COMMAND owned_place_test $<TARGET_FILE:raven-bootstrap> ${OWNED_PLACE_FIXTURE})
            set_tests_properties(native_owned_place PROPERTIES TIMEOUT 30)
            set(HOST_RESIZE_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/host-resize.exe)
            add_custom_command(OUTPUT ${HOST_RESIZE_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${HOST_RESIZE_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/host_resize_client.c -lkernel32 -luser32 -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/host_resize_client.c VERBATIM)
            add_custom_target(host_resize_fixture ALL DEPENDS ${HOST_RESIZE_FIXTURE})
            add_executable(host_resize_test desktop/host_resize_test.cpp)
            target_link_libraries(host_resize_test PRIVATE raven_cpu)
            add_dependencies(host_resize_test host_resize_fixture raven-bootstrap)
            add_test(NAME native_host_resize COMMAND host_resize_test $<TARGET_FILE:raven-bootstrap> ${HOST_RESIZE_FIXTURE})
            set_tests_properties(native_host_resize PROPERTIES TIMEOUT 40)
        endif()
        set(INITIAL_MESSAGE_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/initial-message-fixtures)
        add_custom_command(OUTPUT ${INITIAL_MESSAGE_FIXTURES}/client.exe ${INITIAL_MESSAGE_FIXTURES}/exit.exe
            COMMAND ${CMAKE_COMMAND} -E make_directory ${INITIAL_MESSAGE_FIXTURES}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x1a4000000
                -o ${INITIAL_MESSAGE_FIXTURES}/client.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/initial_messages_client.c -lkernel32 -luser32
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -DEXIT_DURING_SIZE
                -Wl,--entry,raven_entry,--image-base,0x1a4000000
                -o ${INITIAL_MESSAGE_FIXTURES}/exit.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/initial_messages_client.c -lkernel32 -luser32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/initial_messages_client.c VERBATIM)
        add_custom_target(initial_message_pe_fixtures ALL DEPENDS ${INITIAL_MESSAGE_FIXTURES}/client.exe ${INITIAL_MESSAGE_FIXTURES}/exit.exe)
        add_executable(initial_messages_test desktop/initial_messages_test.cpp)
        target_link_libraries(initial_messages_test PRIVATE raven_cpu)
        add_dependencies(initial_messages_test initial_message_pe_fixtures raven-bootstrap)
        add_test(NAME native_initial_messages_contract COMMAND initial_messages_test $<TARGET_FILE:raven-bootstrap> ${INITIAL_MESSAGE_FIXTURES})
        set_tests_properties(native_initial_messages_contract PROPERTIES TIMEOUT 15)
        add_test(NAME native_initial_messages_cli COMMAND raven --run-process --execution=native ${INITIAL_MESSAGE_FIXTURES}/client.exe)
        set_tests_properties(native_initial_messages_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(COORDINATE_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/coordinate-fixture.exe)
        add_custom_command(OUTPUT ${COORDINATE_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x1a4000000
                -o ${COORDINATE_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/coordinate_client.c -lkernel32 -luser32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/coordinate_client.c VERBATIM)
        add_custom_target(coordinate_pe_fixture ALL DEPENDS ${COORDINATE_FIXTURE})
        add_executable(coordinates_test desktop/coordinates_test.cpp)
        target_link_libraries(coordinates_test PRIVATE raven_cpu)
        add_dependencies(coordinates_test coordinate_pe_fixture raven-bootstrap)
        add_test(NAME native_coordinate_contract COMMAND coordinates_test $<TARGET_FILE:raven-bootstrap> ${COORDINATE_FIXTURE})
        set_tests_properties(native_coordinate_contract PROPERTIES TIMEOUT 15)
        add_test(NAME native_coordinate_cli COMMAND raven --run-process --execution=native ${COORDINATE_FIXTURE})
        set_tests_properties(native_coordinate_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        add_test(NAME native_window_cli COMMAND raven --run-process --execution=native ${WINDOW_FIXTURE})
        set_tests_properties(native_window_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(PAINT_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/paint-fixture.exe)
        add_custom_command(OUTPUT ${PAINT_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -nostdlib
                -Wl,--entry,raven_entry,--image-base,0x1a5000000,--no-insert-timestamp
                -o ${PAINT_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/paint_client.c -lkernel32 -luser32 -lgdi32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/paint_client.c VERBATIM)
        add_custom_target(paint_pe_fixture ALL DEPENDS ${PAINT_FIXTURE})
        set(CLOSE_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/close-fixture.exe)
        add_custom_command(OUTPUT ${CLOSE_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -nostdlib -DRAVEN_CLOSE_LOOP
                -Wl,--entry,raven_entry,--image-base,0x1a5000000,--no-insert-timestamp
                -o ${CLOSE_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/paint_client.c -lkernel32 -luser32 -lgdi32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/paint_client.c VERBATIM)
        add_custom_target(close_pe_fixture ALL DEPENDS ${CLOSE_FIXTURE})
        set(POINTER_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/pointer-fixture.exe)
        add_custom_command(OUTPUT ${POINTER_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -nostdlib -DRAVEN_CLOSE_LOOP -DRAVEN_POINTER_LOOP
                -Wl,--entry,raven_entry,--image-base,0x1a5000000,--no-insert-timestamp
                -o ${POINTER_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/paint_client.c -lkernel32 -luser32 -lgdi32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/paint_client.c VERBATIM)
        add_custom_target(pointer_pe_fixture ALL DEPENDS ${POINTER_FIXTURE})
        set(KEYBOARD_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/keyboard-fixture.exe)
        add_custom_command(OUTPUT ${KEYBOARD_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -nostdlib -DRAVEN_CLOSE_LOOP -DRAVEN_KEYBOARD_LOOP
                -Wl,--entry,raven_entry,--image-base,0x1a5000000,--no-insert-timestamp
                -o ${KEYBOARD_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/paint_client.c -lkernel32 -luser32 -lgdi32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/paint_client.c VERBATIM)
        add_custom_target(keyboard_pe_fixture ALL DEPENDS ${KEYBOARD_FIXTURE})
        set(REPAINT_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/repaint-fixture.exe)
        add_custom_command(OUTPUT ${REPAINT_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -nostdlib -DRAVEN_CLOSE_LOOP -DRAVEN_REPAINT_LOOP
                -Wl,--entry,raven_entry,--image-base,0x1a5000000,--no-insert-timestamp
                -o ${REPAINT_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/paint_client.c -lkernel32 -luser32 -lgdi32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/paint_client.c VERBATIM)
        add_custom_target(repaint_pe_fixture ALL DEPENDS ${REPAINT_FIXTURE})
        if(PIXMAN_FOUND)
            add_executable(repaint_test desktop/repaint_test.cpp)
            target_link_libraries(repaint_test PRIVATE raven_cpu)
            add_dependencies(repaint_test repaint_pe_fixture raven-bootstrap)
            add_test(NAME native_repaint_client COMMAND repaint_test $<TARGET_FILE:raven-bootstrap> ${REPAINT_FIXTURE})
            set_tests_properties(native_repaint_client PROPERTIES TIMEOUT 15)
        endif()
        if(XKBCOMMON_FOUND)
            add_executable(keyboard_client_test desktop/keyboard_client_test.cpp)
            target_link_libraries(keyboard_client_test PRIVATE raven_cpu)
            set(FOCUS_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/keyboard-focus.exe)
            add_custom_command(OUTPUT ${FOCUS_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -nostdlib -DRAVEN_CLOSE_LOOP -DRAVEN_KEYBOARD_LOOP -DRAVEN_FOCUS_LOOP
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${FOCUS_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/paint_client.c -lkernel32 -luser32 -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/paint_client.c VERBATIM)
            add_custom_target(keyboard_focus_pe_fixture ALL DEPENDS ${FOCUS_FIXTURE})
            add_dependencies(keyboard_client_test keyboard_pe_fixture keyboard_focus_pe_fixture raven-bootstrap)
            foreach(FOCUS_CASE held duplicate outofrange nofocus)
                add_test(NAME native_keyboard_focus_${FOCUS_CASE} COMMAND keyboard_client_test $<TARGET_FILE:raven-bootstrap> ${FOCUS_FIXTURE} ${FOCUS_CASE})
                set_tests_properties(native_keyboard_focus_${FOCUS_CASE} PROPERTIES TIMEOUT 15)
            endforeach()
            add_test(NAME native_keyboard_client COMMAND keyboard_client_test $<TARGET_FILE:raven-bootstrap> ${KEYBOARD_FIXTURE})
            set_tests_properties(native_keyboard_client PROPERTIES TIMEOUT 15)
            add_test(NAME native_keyboard_remap COMMAND keyboard_client_test $<TARGET_FILE:raven-bootstrap> ${KEYBOARD_FIXTURE} remap)
            set_tests_properties(native_keyboard_remap PROPERTIES TIMEOUT 15)
            # A keyboard registered for raw input reads its keys from WM_INPUT, with no ordinary key messages under RIDEV_NOLEGACY.
            add_executable(raw_keyboard_test desktop/raw_keyboard_test.cpp)
            target_link_libraries(raw_keyboard_test PRIVATE raven_cpu)
            add_dependencies(raw_keyboard_test raven-bootstrap)
            foreach(RAW_KEYBOARD_ARCH IN ITEMS 64 32)
                if(RAW_KEYBOARD_ARCH EQUAL 64)
                    set(RAW_KEYBOARD_COMPILER ${RAVEN_MINGW64})
                    set(RAW_KEYBOARD_ENTRY raven_entry)
                else()
                    set(RAW_KEYBOARD_COMPILER ${RAVEN_MINGW32})
                    set(RAW_KEYBOARD_ENTRY _raven_entry)
                endif()
                if(RAW_KEYBOARD_COMPILER)
                    set(RAW_KEYBOARD_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/raw-keyboard-${RAW_KEYBOARD_ARCH}.exe)
                    add_custom_command(OUTPUT ${RAW_KEYBOARD_FIXTURE}
                        COMMAND ${RAW_KEYBOARD_COMPILER} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${RAW_KEYBOARD_ENTRY},--no-insert-timestamp
                            -o ${RAW_KEYBOARD_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/raw_keyboard_client.c -lkernel32 -luser32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/raw_keyboard_client.c VERBATIM)
                    add_custom_target(raw_keyboard_${RAW_KEYBOARD_ARCH}_fixture ALL DEPENDS ${RAW_KEYBOARD_FIXTURE})
                    add_dependencies(raw_keyboard_test raw_keyboard_${RAW_KEYBOARD_ARCH}_fixture)
                    add_test(NAME native_raw_keyboard_x${RAW_KEYBOARD_ARCH} COMMAND raw_keyboard_test $<TARGET_FILE:raven-bootstrap> ${RAW_KEYBOARD_FIXTURE})
                    set_tests_properties(native_raw_keyboard_x${RAW_KEYBOARD_ARCH} PROPERTIES TIMEOUT 15)
                endif()
            endforeach()
            # A program that polls GetAsyncKeyState and reads no message sees a key go down and up. In parallel mode the guest answers
            # the polls itself, from the key page the runtime publishes as input arrives: few of them reach the runtime.
            if(RAVEN_MINGW64)
                add_executable(async_keys_test desktop/async_keys_test.cpp)
                target_link_libraries(async_keys_test PRIVATE raven_cpu)
                add_dependencies(async_keys_test raven-bootstrap)
                set(ASYNC_KEYS_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/async-keys.exe)
                add_custom_command(OUTPUT ${ASYNC_KEYS_FIXTURE}
                    COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,raven_entry,--no-insert-timestamp
                        -o ${ASYNC_KEYS_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/async_keys_client.c -lkernel32 -luser32 -lgcc
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/async_keys_client.c VERBATIM)
                add_custom_target(async_keys_fixture ALL DEPENDS ${ASYNC_KEYS_FIXTURE})
                add_dependencies(async_keys_test async_keys_fixture)
                foreach(mode default parallel)
                    add_test(NAME native_async_keys_${mode} COMMAND async_keys_test $<TARGET_FILE:raven-bootstrap> ${ASYNC_KEYS_FIXTURE})
                    set_tests_properties(native_async_keys_${mode} PROPERTIES TIMEOUT 30)
                endforeach()
                set_property(TEST native_async_keys_parallel APPEND PROPERTY ENVIRONMENT RAVEN_PARALLEL=1 RAVEN_PROFILE=1)
                set_tests_properties(native_async_keys_parallel PROPERTIES
                    FAIL_REGULAR_EXPRESSION "profile: \\((call|stop)\\) GetAsyncKeyState calls=[0-9][0-9][0-9]")
            endif()
            add_executable(wheel_target_test desktop/wheel_target_test.cpp)
            target_link_libraries(wheel_target_test PRIVATE raven_cpu)
            set(WHEEL_TARGET_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/wheel-target.exe)
            add_custom_command(OUTPUT ${WHEEL_TARGET_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${WHEEL_TARGET_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/wheel_target_client.c -lkernel32 -luser32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/wheel_target_client.c VERBATIM)
            add_custom_target(wheel_target_fixture ALL DEPENDS ${WHEEL_TARGET_FIXTURE})
            add_dependencies(wheel_target_test wheel_target_fixture raven-bootstrap)
            add_test(NAME native_wheel_target COMMAND wheel_target_test $<TARGET_FILE:raven-bootstrap> ${WHEEL_TARGET_FIXTURE})
            set_tests_properties(native_wheel_target PROPERTIES TIMEOUT 15)
            add_executable(pointer_leave_test desktop/pointer_leave_test.cpp)
            target_link_libraries(pointer_leave_test PRIVATE raven_cpu)
            set(POINTER_LEAVE_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/pointer-leave.exe)
            add_custom_command(OUTPUT ${POINTER_LEAVE_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${POINTER_LEAVE_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/pointer_leave_client.c -lkernel32 -luser32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/pointer_leave_client.c VERBATIM)
            add_custom_target(pointer_leave_fixture ALL DEPENDS ${POINTER_LEAVE_FIXTURE})
            add_dependencies(pointer_leave_test pointer_leave_fixture raven-bootstrap)
            add_test(NAME native_pointer_leave COMMAND pointer_leave_test $<TARGET_FILE:raven-bootstrap> ${POINTER_LEAVE_FIXTURE})
            set_tests_properties(native_pointer_leave PROPERTIES TIMEOUT 20)
            add_executable(input_thread_test desktop/input_thread_test.cpp)
            target_link_libraries(input_thread_test PRIVATE raven_cpu)
            set(INPUT_THREAD_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/input-thread.exe)
            add_custom_command(OUTPUT ${INPUT_THREAD_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${INPUT_THREAD_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/input_thread_client.c -lkernel32 -luser32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/input_thread_client.c VERBATIM)
            add_custom_target(input_thread_fixture ALL DEPENDS ${INPUT_THREAD_FIXTURE})
            add_dependencies(input_thread_test input_thread_fixture raven-bootstrap)
            add_test(NAME native_input_thread COMMAND input_thread_test $<TARGET_FILE:raven-bootstrap> ${INPUT_THREAD_FIXTURE})
            set_tests_properties(native_input_thread PROPERTIES TIMEOUT 20)
            add_executable(input_owner_test desktop/input_owner_test.cpp)
            target_link_libraries(input_owner_test PRIVATE raven_cpu)
            set(INPUT_OWNER_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/input-owner.exe)
            add_custom_command(OUTPUT ${INPUT_OWNER_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${INPUT_OWNER_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/input_owner_client.c -lkernel32 -luser32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/input_owner_client.c VERBATIM)
            add_custom_target(input_owner_fixture ALL DEPENDS ${INPUT_OWNER_FIXTURE})
            add_dependencies(input_owner_test input_owner_fixture raven-bootstrap)
            add_test(NAME native_input_owner COMMAND input_owner_test $<TARGET_FILE:raven-bootstrap> ${INPUT_OWNER_FIXTURE})
            set_tests_properties(native_input_owner PROPERTIES TIMEOUT 20)
            add_executable(move_merge_test desktop/move_merge_test.cpp)
            target_link_libraries(move_merge_test PRIVATE raven_cpu)
            set(MOVE_MERGE_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/move-merge.exe)
            add_custom_command(OUTPUT ${MOVE_MERGE_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${MOVE_MERGE_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/move_merge_client.c -lkernel32 -luser32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/move_merge_client.c VERBATIM)
            add_custom_target(move_merge_fixture ALL DEPENDS ${MOVE_MERGE_FIXTURE})
            add_dependencies(move_merge_test move_merge_fixture raven-bootstrap)
            add_test(NAME native_move_merge COMMAND move_merge_test $<TARGET_FILE:raven-bootstrap> ${MOVE_MERGE_FIXTURE})
            set_tests_properties(native_move_merge PROPERTIES TIMEOUT 30)
            add_executable(modifier_keys_test desktop/modifier_keys_test.cpp)
            target_link_libraries(modifier_keys_test PRIVATE raven_cpu)
            set(MODIFIER_KEYS_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/modifier-keys.exe)
            add_custom_command(OUTPUT ${MODIFIER_KEYS_FIXTURE}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1a4000000,--no-insert-timestamp
                    -o ${MODIFIER_KEYS_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/modifier_keys_client.c -lkernel32 -luser32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/modifier_keys_client.c VERBATIM)
            add_custom_target(modifier_keys_fixture ALL DEPENDS ${MODIFIER_KEYS_FIXTURE})
            add_dependencies(modifier_keys_test modifier_keys_fixture raven-bootstrap)
            add_test(NAME native_modifier_keys COMMAND modifier_keys_test $<TARGET_FILE:raven-bootstrap> ${MODIFIER_KEYS_FIXTURE})
            set_tests_properties(native_modifier_keys PROPERTIES TIMEOUT 15)
        endif()
        set(BITBLT_PAINT ${CMAKE_CURRENT_BINARY_DIR}/bitblt-paint.exe)
        add_custom_command(OUTPUT ${BITBLT_PAINT}
            COMMAND ${RAVEN_MINGW64} -nostdlib -DRAVEN_BITBLT_PAINT
                -Wl,--entry,raven_entry,--image-base,0x1b9000000,--no-insert-timestamp
                -o ${BITBLT_PAINT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/paint_client.c -lkernel32 -luser32 -lgdi32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/paint_client.c VERBATIM)
        add_custom_target(bitblt_paint_fixture ALL DEPENDS ${BITBLT_PAINT})
        set(COMPATIBLE_PAINT ${CMAKE_CURRENT_BINARY_DIR}/compatible-bitmap-paint.exe)
        add_custom_command(OUTPUT ${COMPATIBLE_PAINT}
            COMMAND ${RAVEN_MINGW64} -nostdlib -DRAVEN_BITBLT_PAINT -DRAVEN_COMPATIBLE_PAINT
                -Wl,--entry,raven_entry,--image-base,0x1bb000000,--no-insert-timestamp
                -o ${COMPATIBLE_PAINT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/paint_client.c -lkernel32 -luser32 -lgdi32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/paint_client.c VERBATIM)
        add_custom_target(compatible_bitmap_paint_fixture ALL DEPENDS ${COMPATIBLE_PAINT})
        add_executable(paint_test desktop/paint_test.cpp)
        target_link_libraries(paint_test PRIVATE raven_cpu)
        add_dependencies(paint_test compatible_bitmap_paint_fixture bitblt_paint_fixture paint_pe_fixture close_pe_fixture pointer_pe_fixture raven-bootstrap)
        add_test(NAME native_compatible_bitmap_paint COMMAND paint_test $<TARGET_FILE:raven-bootstrap> ${COMPATIBLE_PAINT} ${CLOSE_FIXTURE} ${POINTER_FIXTURE})
        set_tests_properties(native_compatible_bitmap_paint PROPERTIES TIMEOUT 15)
        add_test(NAME native_bitblt_paint COMMAND paint_test $<TARGET_FILE:raven-bootstrap> ${BITBLT_PAINT} ${CLOSE_FIXTURE} ${POINTER_FIXTURE})
        set_tests_properties(native_bitblt_paint PROPERTIES TIMEOUT 15)
        add_test(NAME native_paint COMMAND paint_test $<TARGET_FILE:raven-bootstrap> ${PAINT_FIXTURE} ${CLOSE_FIXTURE} ${POINTER_FIXTURE})
        set_tests_properties(native_paint PROPERTIES TIMEOUT 15)
        set(MESSAGE_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/message-fixture.exe)
        add_custom_command(OUTPUT ${MESSAGE_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -nostdlib
                -Wl,--entry,raven_entry,--image-base,0x1a6000000,--no-insert-timestamp
                -o ${MESSAGE_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/message_client.c -lkernel32 -luser32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/message_client.c VERBATIM)
        add_custom_target(message_pe_fixture ALL DEPENDS ${MESSAGE_FIXTURE})
        add_test(NAME native_message_cli COMMAND raven --run-process --execution=native ${MESSAGE_FIXTURE})
        set_tests_properties(native_message_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        find_program(RAVEN_MINGW32 i686-w64-mingw32-gcc)
        if(RAVEN_MINGW32)
            list(APPEND RAVEN_MINGW32 -minline-all-stringops)
        endif()
        add_executable(queue_test desktop/queue_test.cpp)
        target_link_libraries(queue_test PRIVATE raven_cpu)
        add_dependencies(queue_test raven-bootstrap)
        add_executable(wait_present_test desktop/wait_present_test.cpp)
        target_link_libraries(wait_present_test PRIVATE raven_cpu)
        add_dependencies(wait_present_test raven-bootstrap)
        add_executable(raw_buffer_test desktop/raw_buffer_test.cpp)
        target_link_libraries(raw_buffer_test PRIVATE raven_cpu)
        add_dependencies(raw_buffer_test raven-bootstrap)
        foreach(QUEUE_ARCH IN ITEMS 64 32)
            set(QUEUE_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/queue-${QUEUE_ARCH}.exe)
            if(QUEUE_ARCH EQUAL 64)
                set(QUEUE_COMPILER ${RAVEN_MINGW64})
                set(QUEUE_ENTRY raven_entry)
            else()
                set(QUEUE_COMPILER ${RAVEN_MINGW32})
                set(QUEUE_ENTRY _raven_entry)
            endif()
            if(QUEUE_COMPILER)
                set(INSTALLER_NAME_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/installer-name-${QUEUE_ARCH}.exe)
                add_custom_command(OUTPUT ${INSTALLER_NAME_FIXTURE}
                    COMMAND ${QUEUE_COMPILER} -O2 -nostdlib -fno-stack-protector -fno-builtin
                        -Wl,--entry,${QUEUE_ENTRY},--no-insert-timestamp
                        -o ${INSTALLER_NAME_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/installer_name_client.c
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/installer_name_client.c VERBATIM)
                add_custom_target(installer_name_fixture_${QUEUE_ARCH} ALL DEPENDS ${INSTALLER_NAME_FIXTURE})
                add_test(NAME native_installer_name_x${QUEUE_ARCH} COMMAND installer_name_test ${INSTALLER_NAME_FIXTURE})
                set_tests_properties(native_installer_name_x${QUEUE_ARCH} PROPERTIES TIMEOUT 15)
                set(SERVICE_ENUM_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/service-enum-${QUEUE_ARCH}.exe)
                add_custom_command(OUTPUT ${SERVICE_ENUM_FIXTURE}
                    COMMAND ${QUEUE_COMPILER} -O2 -nostdlib -fno-stack-protector -fno-builtin
                        -Wl,--entry,${QUEUE_ENTRY},--no-insert-timestamp
                        -o ${SERVICE_ENUM_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/service_enum_client.c -ladvapi32 -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/service_enum_client.c VERBATIM)
                add_custom_target(service_enum_${QUEUE_ARCH}_fixture ALL DEPENDS ${SERVICE_ENUM_FIXTURE})
                add_test(NAME native_service_enum_x${QUEUE_ARCH} COMMAND raven --run-process --execution=native --timeout-ms=60000
                    ${SERVICE_ENUM_FIXTURE})
                set_tests_properties(native_service_enum_x${QUEUE_ARCH} PROPERTIES TIMEOUT 120
                    PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/service-enum-prefix-x${QUEUE_ARCH})
                add_custom_command(OUTPUT ${QUEUE_FIXTURE}
                    COMMAND ${QUEUE_COMPILER} -nostdlib -Wl,--entry,${QUEUE_ENTRY},--no-insert-timestamp
                        -o ${QUEUE_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/queue_client.c -lkernel32 -luser32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/queue_client.c VERBATIM)
                add_custom_target(queue_${QUEUE_ARCH}_fixture ALL DEPENDS ${QUEUE_FIXTURE})
                add_dependencies(queue_test queue_${QUEUE_ARCH}_fixture)
                add_test(NAME native_queue_x${QUEUE_ARCH} COMMAND queue_test $<TARGET_FILE:raven-bootstrap> ${QUEUE_FIXTURE})
                set_tests_properties(native_queue_x${QUEUE_ARCH} PROPERTIES TIMEOUT 15)
                add_test(NAME native_queue_x${QUEUE_ARCH}_parallel COMMAND queue_test $<TARGET_FILE:raven-bootstrap> ${QUEUE_FIXTURE})
                set_tests_properties(native_queue_x${QUEUE_ARCH}_parallel PROPERTIES TIMEOUT 15 ENVIRONMENT RAVEN_PARALLEL=1)
                set(WAIT_PRESENT_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/wait-present-${QUEUE_ARCH}.exe)
                add_custom_command(OUTPUT ${WAIT_PRESENT_FIXTURE}
                    COMMAND ${QUEUE_COMPILER} -nostdlib -Wl,--entry,${QUEUE_ENTRY},--no-insert-timestamp
                        -o ${WAIT_PRESENT_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/wait_present_client.c -lkernel32 -luser32 -lgdi32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/wait_present_client.c VERBATIM)
                add_custom_target(wait_present_${QUEUE_ARCH}_fixture ALL DEPENDS ${WAIT_PRESENT_FIXTURE})
                add_dependencies(wait_present_test wait_present_${QUEUE_ARCH}_fixture)
                add_test(NAME native_wait_present_x${QUEUE_ARCH} COMMAND wait_present_test $<TARGET_FILE:raven-bootstrap> ${WAIT_PRESENT_FIXTURE})
                set_tests_properties(native_wait_present_x${QUEUE_ARCH} PROPERTIES TIMEOUT 15)
                add_test(NAME native_wait_present_x${QUEUE_ARCH}_parallel COMMAND wait_present_test $<TARGET_FILE:raven-bootstrap> ${WAIT_PRESENT_FIXTURE})
                set_tests_properties(native_wait_present_x${QUEUE_ARCH}_parallel PROPERTIES TIMEOUT 15 ENVIRONMENT RAVEN_PARALLEL=1)
                set(RAW_BUFFER_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/raw-buffer-${QUEUE_ARCH}.exe)
                add_custom_command(OUTPUT ${RAW_BUFFER_FIXTURE}
                    COMMAND ${QUEUE_COMPILER} -nostdlib -O1 -fno-builtin -fno-stack-protector
                        -Wl,--entry,${QUEUE_ENTRY},--no-insert-timestamp
                        -o ${RAW_BUFFER_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/raw_buffer_client.c -lkernel32 -luser32 -lgcc
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/raw_buffer_client.c VERBATIM)
                add_custom_target(raw_buffer_${QUEUE_ARCH}_fixture ALL DEPENDS ${RAW_BUFFER_FIXTURE})
                add_dependencies(raw_buffer_test raw_buffer_${QUEUE_ARCH}_fixture)
                add_test(NAME native_raw_buffer_x${QUEUE_ARCH} COMMAND raw_buffer_test $<TARGET_FILE:raven-bootstrap> ${RAW_BUFFER_FIXTURE})
                set_tests_properties(native_raw_buffer_x${QUEUE_ARCH} PROPERTIES TIMEOUT 15)
            endif()
        endforeach()
        # SPI_GETHIGHCONTRAST answers both pointer widths without writing past the structure.
        foreach(CONTRAST_ARCH IN ITEMS 64 32)
            set(CONTRAST_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/high-contrast-${CONTRAST_ARCH}.exe)
            if(CONTRAST_ARCH EQUAL 64)
                set(CONTRAST_COMPILER ${RAVEN_MINGW64})
                set(CONTRAST_ENTRY raven_entry)
            else()
                set(CONTRAST_COMPILER ${RAVEN_MINGW32})
                set(CONTRAST_ENTRY _raven_entry)
            endif()
            if(CONTRAST_COMPILER)
                add_custom_command(OUTPUT ${CONTRAST_FIXTURE}
                    COMMAND ${CONTRAST_COMPILER} -nostdlib -O1 -fno-builtin -fno-stack-protector
                        -Wl,--entry,${CONTRAST_ENTRY},--no-insert-timestamp
                        -o ${CONTRAST_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/high_contrast_client.c -luser32 -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/high_contrast_client.c VERBATIM)
                add_custom_target(high_contrast_${CONTRAST_ARCH}_fixture ALL DEPENDS ${CONTRAST_FIXTURE})
                add_test(NAME native_high_contrast_x${CONTRAST_ARCH} COMMAND raven --run-process --execution=native ${CONTRAST_FIXTURE})
                set_tests_properties(native_high_contrast_x${CONTRAST_ARCH} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            endif()
        endforeach()
        set(DEFAULT_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/default-fixture.exe)
        add_custom_command(OUTPUT ${DEFAULT_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -nostdlib
                -Wl,--entry,raven_entry,--image-base,0x1a8000000,--no-insert-timestamp
                -o ${DEFAULT_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/default_client.c -lkernel32 -luser32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/default_client.c VERBATIM)
        add_custom_target(default_pe_fixture ALL DEPENDS ${DEFAULT_FIXTURE})
        add_test(NAME native_default_cli COMMAND raven --run-process --execution=native ${DEFAULT_FIXTURE})
        set_tests_properties(native_default_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(FOCUS_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/focus-fixture.exe)
        add_custom_command(OUTPUT ${FOCUS_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -nostdlib
                -Wl,--entry,raven_entry,--image-base,0x1a9000000,--no-insert-timestamp
                -o ${FOCUS_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/focus_client.c -lkernel32 -luser32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/focus_client.c VERBATIM)
        add_custom_target(focus_pe_fixture ALL DEPENDS ${FOCUS_FIXTURE})
        add_test(NAME native_focus_cli COMMAND raven --run-process --execution=native ${FOCUS_FIXTURE})
        set_tests_properties(native_focus_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(FOREGROUND_RESIZE_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/foreground-resize.exe)
        add_custom_command(OUTPUT ${FOREGROUND_RESIZE_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -nostdlib
                -Wl,--entry,raven_entry,--image-base,0x1a9000000,--no-insert-timestamp
                -o ${FOREGROUND_RESIZE_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/foreground_resize_client.c -lkernel32 -luser32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/foreground_resize_client.c VERBATIM)
        add_custom_target(foreground_resize_pe_fixture ALL DEPENDS ${FOREGROUND_RESIZE_FIXTURE})
        add_test(NAME native_foreground_resize_cli COMMAND raven --run-process --execution=native ${FOREGROUND_RESIZE_FIXTURE})
        set_tests_properties(native_foreground_resize_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(WINDOW_INFO_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/window-info.exe)
        add_custom_command(OUTPUT ${WINDOW_INFO_FIXTURE}
            COMMAND ${RAVEN_MINGW64} -nostdlib
                -Wl,--entry,raven_entry,--image-base,0x1a9000000,--no-insert-timestamp
                -o ${WINDOW_INFO_FIXTURE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/window_info_client.c -lkernel32 -luser32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/window_info_client.c VERBATIM)
        add_custom_target(window_info_pe_fixture ALL DEPENDS ${WINDOW_INFO_FIXTURE})
        add_test(NAME native_window_info_cli COMMAND raven --run-process --execution=native ${WINDOW_INFO_FIXTURE})
        set_tests_properties(native_window_info_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(GEOMETRY_NEGATIVE ${CMAKE_CURRENT_BINARY_DIR}/geometry-negative.exe)
        add_custom_command(OUTPUT ${GEOMETRY_NEGATIVE}
            COMMAND ${RAVEN_MINGW64} -nostdlib
                -Wl,--entry,raven_entry,--image-base,0x1aa000000,--no-insert-timestamp
                -o ${GEOMETRY_NEGATIVE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/geometry_negative.c -lkernel32 -luser32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/geometry_negative.c VERBATIM)
        add_custom_target(geometry_negative_fixture ALL DEPENDS ${GEOMETRY_NEGATIVE})
        add_test(NAME native_geometry_boundary COMMAND raven --run-process --execution=native ${GEOMETRY_NEGATIVE})
        set_tests_properties(native_geometry_boundary PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        # The code signing roots Windows trusts (scripts/provision-roots.py), beside the runtime in roots/ for the tests, which then
        # need no network. A release does not ship them: the runtime downloads them the first time it checks a signature.
        set(RAVEN_ROOT_CERTIFICATE_DIRECTORY "" CACHE PATH "Directory holding the root certificates downloaded by scripts/provision-roots.py")
        if(RAVEN_ROOT_CERTIFICATE_DIRECTORY)
            file(GLOB root_certificates ${RAVEN_ROOT_CERTIFICATE_DIRECTORY}/*.crt)
            set(root_copies)
            foreach(certificate ${root_certificates})
                get_filename_component(certificate_name ${certificate} NAME)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/roots/${certificate_name}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/roots
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${certificate} ${CMAKE_CURRENT_BINARY_DIR}/roots/${certificate_name}
                    DEPENDS ${certificate} VERBATIM)
                list(APPEND root_copies ${CMAKE_CURRENT_BINARY_DIR}/roots/${certificate_name})
            endforeach()
            add_custom_target(root_certificates ALL DEPENDS ${root_copies})
            # Code signing and timestamping CAs whose roots Windows carries and host bundles dropped (VeriSign Class 3 G5 and VeriSign
            # Universal, above many game signatures and their timestamps) are anchored by the roots beside the runtime alone: no
            # download, no cache.
            if(OPENSSL_FOUND)
                add_test(NAME native_code_signing_roots COMMAND authenticode_test --anchored
                    ${PROJECT_SOURCE_DIR}/testdata/authenticode/symantec-class3-sha256-code-signing-ca.pem
                    ${PROJECT_SOURCE_DIR}/testdata/authenticode/symantec-sha256-timestamping-ca.pem)
                set_tests_properties(native_code_signing_roots PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "PASS: certificates anchored"
                    ENVIRONMENT "RAVEN_NO_ROOT_DOWNLOAD=1;XDG_CACHE_HOME=${CMAKE_CURRENT_BINARY_DIR}/code-signing-roots-cache")
            endif()
        endif()
        # The Windows Installer components (scripts/provision-installer.py): msi, cabinet, sxs and structured storage, for each program width.
        set(RAVEN_INSTALLER_COMPONENT_DIR "" CACHE PATH "Directory holding the installer components built by scripts/provision-installer.py")
        set(RAVEN_INSTALLER32_COMPONENT_DIR "" CACHE PATH "Directory holding the 32-bit installer components built by scripts/provision-installer.py --arch x86")
        find_program(RAVEN_WIXL wixl)
        find_program(RAVEN_MSIBUILD msibuild)
        find_program(RAVEN_MINGW32_INSTALLER i686-w64-mingw32-gcc)
        if(RAVEN_MINGW32_INSTALLER)
            list(APPEND RAVEN_MINGW32_INSTALLER -minline-all-stringops)
        endif()
        set(MSI_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/msi-fixtures)
        foreach(width 64 32)
            if(width STREQUAL 64)
                set(installer_dir ${RAVEN_INSTALLER_COMPONENT_DIR})
                set(installer_compiler ${RAVEN_MINGW64})
                set(installer_entry raven_entry)
                set(installer_arch x64)
            else()
                set(installer_dir ${RAVEN_INSTALLER32_COMPONENT_DIR})
                set(installer_compiler ${RAVEN_MINGW32_INSTALLER})
                set(installer_entry _raven_entry)
                set(installer_arch x86)
            endif()
            if(NOT installer_dir)
                continue()
            endif()
            # The components are copied whenever they change, whether or not the runtime itself was rebuilt.
            set(installer_copies)
            foreach(component msi.dll cabinet.dll sxs.dll rpcrt4.dll raven-storage.dll msiexec.exe msxml3.dll atl100.dll oleaut32.dll
                libjpeg.dll libtiff.dll propsys.dll mlang.dll windowscodecs.dll gdiplus.dll urlmon.dll riched20.dll msftedit.dll msvfw32.dll advpack.dll raven-setupapi.dll xmllite.dll
                raven-appx.dll mspatcha.dll vbscript.dll scrrun.dll wshom.ocx jscript.dll)
                if(NOT EXISTS "${installer_dir}/${component}")
                    message(FATAL_ERROR "Configured installer component does not exist: ${installer_dir}/${component}")
                endif()
                if(width STREQUAL 64)
                    set(copy ${CMAKE_CURRENT_BINARY_DIR}/${component})
                else()
                    set(copy ${CMAKE_CURRENT_BINARY_DIR}/x86/${component})
                endif()
                get_filename_component(copy_directory ${copy} DIRECTORY)
                add_custom_command(OUTPUT ${copy}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${copy_directory}
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${installer_dir}/${component} ${copy}
                    DEPENDS ${installer_dir}/${component} VERBATIM)
                list(APPEND installer_copies ${copy})
            endforeach()
            add_custom_target(installer_components_${width} ALL DEPENDS ${installer_copies})
            # The packaging API on packages appx_fixtures.py writes: the manifest, payload files and block map of a package, its ZIP64 form,
            # a package and a bundle told apart, a part the block map leaves out, and content that differs from the block map.
            find_package(Python3 COMPONENTS Interpreter QUIET)
            if(Python3_Interpreter_FOUND AND installer_compiler)
                set(appx_fixture ${CMAKE_CURRENT_BINARY_DIR}/appx-fixtures/${installer_arch})
                add_custom_command(OUTPUT ${appx_fixture}/appx-client.exe ${appx_fixture}/appx-good.msix
                    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/appx_fixtures.py ${appx_fixture}
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -I${PROJECT_SOURCE_DIR}/native/guest/raven-appx
                        -Wl,--entry,${installer_entry},--no-insert-timestamp -o ${appx_fixture}/appx-client.exe
                        ${PROJECT_SOURCE_DIR}/testdata/native_loader/appx_client.c -lole32 -lshlwapi -lkernel32 -luuid
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/appx_fixtures.py ${PROJECT_SOURCE_DIR}/testdata/native_loader/appx_client.c
                        ${PROJECT_SOURCE_DIR}/native/guest/raven-appx/appxpackaging.h VERBATIM)
                add_custom_target(appx_fixture_${installer_arch} ALL DEPENDS ${appx_fixture}/appx-client.exe ${appx_fixture}/appx-good.msix)
                add_test(NAME native_appx_packaging_${installer_arch} COMMAND raven --run-process --execution=native ${appx_fixture}/appx-client.exe)
                set_tests_properties(native_appx_packaging_${installer_arch} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # A servicing package dism.exe adds to the running Windows, as the .NET Framework 4.8.1 setup has it do, in a fresh prefix.
                if(installer_arch STREQUAL x64)
                    add_custom_command(OUTPUT ${appx_fixture}/cbs/cbs-client.exe ${appx_fixture}/cbs/KB1234567-x64.cab
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${appx_fixture}/cbs
                        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/testdata/native_loader/cbs_fixtures.py ${appx_fixture}/cbs/KB1234567-x64.cab
                        COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                            -o ${appx_fixture}/cbs/cbs-client.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/cbs_client.c -ladvapi32 -luser32 -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/cbs_fixtures.py ${PROJECT_SOURCE_DIR}/testdata/native_loader/cbs_client.c VERBATIM)
                    add_custom_target(cbs_fixture ALL DEPENDS ${appx_fixture}/cbs/cbs-client.exe ${appx_fixture}/cbs/KB1234567-x64.cab)
                    add_test(NAME native_dism_add_package_reset COMMAND ${CMAKE_COMMAND} -E rm -rf ${appx_fixture}/cbs-prefix)
                    add_test(NAME native_dism_add_package COMMAND raven --run-process --execution=native --timeout-ms=60000 ${appx_fixture}/cbs/cbs-client.exe)
                    set_tests_properties(native_dism_add_package_reset PROPERTIES FIXTURES_SETUP dism_add_package)
                    set_tests_properties(native_dism_add_package PROPERTIES TIMEOUT 120 FIXTURES_REQUIRED dism_add_package
                        PASS_REGULAR_EXPRESSION "Native entry returned 0 " ENVIRONMENT RAVEN_PREFIX=${appx_fixture}/cbs-prefix)
                endif()
                add_custom_command(OUTPUT ${appx_fixture}/msix-deployment-client.exe
                    COMMAND ${installer_compiler} -O1 -nostdlib -fno-stack-protector -fno-builtin
                        -Wl,--entry,${installer_entry},--no-insert-timestamp -o ${appx_fixture}/msix-deployment-client.exe
                        ${PROJECT_SOURCE_DIR}/testdata/native_loader/msix_deployment_client.c -lruntimeobject -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/msix_deployment_client.c VERBATIM)
                add_custom_target(msix_deployment_fixture_${installer_arch} ALL DEPENDS ${appx_fixture}/msix-deployment-client.exe)
                add_dependencies(msix_deployment_fixture_${installer_arch} appx_fixture_${installer_arch})
                add_test(NAME native_msix_deployment_${installer_arch} COMMAND raven --run-process --execution=native
                    ${appx_fixture}/msix-deployment-client.exe)
                set_tests_properties(native_msix_deployment_${installer_arch} PROPERTIES TIMEOUT 60
                    PASS_REGULAR_EXPRESSION "Native entry returned 0 " ENVIRONMENT RAVEN_PREFIX=${appx_fixture}/deployment-prefix)
                find_program(MSIX_OPENSSL_TOOL openssl)
                if(MSIX_OPENSSL_TOOL AND OPENSSL_FOUND)
                    set(msix_fixture ${appx_fixture}/signed)
                    set(msix_sources ${PROJECT_SOURCE_DIR}/testdata/native_loader)
                    add_custom_command(OUTPUT ${msix_fixture}/app.msix ${msix_fixture}/app-tampered.msix ${msix_fixture}/app-expired.msix
                        ${msix_fixture}/framework.msix ${msix_fixture}/framework-spoiled.msix
                        ${msix_fixture}/signer.cer ${msix_fixture}/client.exe ${msix_fixture}/view.exe
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${msix_fixture}
                        COMMAND ${installer_compiler} -O1 -nostdlib -fno-stack-protector -fno-builtin
                            -Wl,--entry,${installer_entry},--no-insert-timestamp -o ${msix_fixture}/app.exe
                            ${msix_sources}/msix_application.c -lkernel32
                        COMMAND ${installer_compiler} -O1 -shared -nostdlib -nostartfiles -fno-stack-protector -fno-builtin
                            -Wl,--kill-at,--no-insert-timestamp -o ${msix_fixture}/raven-framework.dll ${msix_sources}/msix_framework_library.c -lmsvcrt
                        COMMAND ${installer_compiler} -O1 -nostdlib -fno-stack-protector -fno-builtin -DMSIX_FULL_TRUST
                            -Wl,--entry,${installer_entry},--no-insert-timestamp -o ${msix_fixture}/client.exe
                            ${msix_sources}/msix_deployment_client.c -lruntimeobject -lshell32 -lkernel32
                        COMMAND ${installer_compiler} -O1 -nostdlib -fno-stack-protector -fno-builtin -DMSIX_VIEW
                            -Wl,--entry,${installer_entry},--no-insert-timestamp -o ${msix_fixture}/view.exe
                            ${msix_sources}/core_window_client.c -lruntimeobject -luser32 -lkernel32 -lgcc
                        COMMAND ${Python3_EXECUTABLE} -B ${msix_sources}/msix_fixtures.py ${msix_fixture}/app.exe ${msix_fixture}/view.exe
                            ${installer_arch} ${msix_fixture} ${MSIX_OPENSSL_TOOL} ${msix_fixture}/raven-framework.dll
                        DEPENDS ${msix_sources}/msix_application.c ${msix_sources}/msix_framework_library.c ${msix_sources}/msix_deployment_client.c ${msix_sources}/core_window_client.c
                            ${msix_sources}/msix_fixtures.py ${msix_sources}/appx_fixtures.py VERBATIM)
                    add_custom_target(msix_full_trust_fixture_${installer_arch} ALL
                        DEPENDS ${msix_fixture}/app.msix ${msix_fixture}/app-tampered.msix ${msix_fixture}/signer.cer ${msix_fixture}/client.exe)
                    add_test(NAME native_msix_full_trust_${installer_arch} COMMAND ${Python3_EXECUTABLE} -B ${msix_sources}/msix_fixtures.py
                        --run $<TARGET_FILE:raven> ${msix_fixture}/client.exe ${msix_fixture})
                    set_tests_properties(native_msix_full_trust_${installer_arch} PROPERTIES TIMEOUT 100)
                endif()
                # Delta patches mspatcha_fixtures.py writes, applied through the mspatcha exports by name, handle and buffer.
                set(mspatcha_fixture ${CMAKE_CURRENT_BINARY_DIR}/mspatcha-fixtures/${installer_arch})
                add_custom_command(OUTPUT ${mspatcha_fixture}/mspatcha-client.exe ${mspatcha_fixture}/delta.pa19
                    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/mspatcha_fixtures.py ${mspatcha_fixture}
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin
                        -Wl,--entry,${installer_entry},--no-insert-timestamp -o ${mspatcha_fixture}/mspatcha-client.exe
                        ${PROJECT_SOURCE_DIR}/testdata/native_loader/mspatcha_client.c -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/mspatcha_fixtures.py ${PROJECT_SOURCE_DIR}/testdata/native_loader/mspatcha_client.c
                    VERBATIM)
                add_custom_target(mspatcha_fixture_${installer_arch} ALL DEPENDS ${mspatcha_fixture}/mspatcha-client.exe ${mspatcha_fixture}/delta.pa19)
                add_test(NAME native_mspatcha_${installer_arch} COMMAND raven --run-process --execution=native ${mspatcha_fixture}/mspatcha-client.exe)
                set_tests_properties(native_mspatcha_${installer_arch} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # The VBScript engine as a script host drives it: vbscript_tests.vbs through a site with a named item, then an expression, the
                # script's globals through IDispatch and the errors the site is told of.
                set(vbscript_fixture ${CMAKE_CURRENT_BINARY_DIR}/vbscript-fixtures/${installer_arch})
                add_custom_command(OUTPUT ${vbscript_fixture}/vbscript-client.exe ${vbscript_fixture}/vbscript_tests.vbs
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${vbscript_fixture}
                    COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/testdata/native_loader/vbscript_tests.vbs ${vbscript_fixture}/vbscript_tests.vbs
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin
                        -Wl,--entry,${installer_entry},--no-insert-timestamp -o ${vbscript_fixture}/vbscript-client.exe
                        ${PROJECT_SOURCE_DIR}/testdata/native_loader/vbscript_client.c -lole32 -loleaut32 -luuid -luser32 -lmsvcrt -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/vbscript_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/vbscript_tests.vbs
                    VERBATIM)
                add_custom_target(vbscript_fixture_${installer_arch} ALL DEPENDS ${vbscript_fixture}/vbscript-client.exe ${vbscript_fixture}/vbscript_tests.vbs)
                add_test(NAME native_vbscript_${installer_arch} COMMAND raven --run-process --execution=native ${vbscript_fixture}/vbscript-client.exe)
                set_tests_properties(native_vbscript_${installer_arch} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # The script host runs scrrun_tests.vbs: the WScript object, the Dictionary and the file system through the scripting runtime;
                # then wshom_tests.vbs: the shell and network objects. Each prints how many checks passed, or which failed.
                if(installer_arch STREQUAL "x86")
                    set(script_host ${CMAKE_CURRENT_BINARY_DIR}/x86/cscript.exe)
                else()
                    set(script_host ${CMAKE_CURRENT_BINARY_DIR}/cscript.exe)
                endif()
                add_custom_command(OUTPUT ${vbscript_fixture}/scrrun_tests.vbs
                    COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/testdata/native_loader/scrrun_tests.vbs ${vbscript_fixture}/scrrun_tests.vbs
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/scrrun_tests.vbs VERBATIM)
                add_custom_target(scrrun_fixture_${installer_arch} ALL DEPENDS ${vbscript_fixture}/scrrun_tests.vbs)
                add_test(NAME native_cscript_${installer_arch} COMMAND raven --run-process --execution=native --stdio=inherit ${script_host} --
                    //nologo Z:${vbscript_fixture}/scrrun_tests.vbs first /named:value "two words")
                set_tests_properties(native_cscript_${installer_arch} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "out line\r?\necho 1 True\r?\n[0-9]+ checks passed" FAIL_REGULAR_EXPRESSION "FAIL|failed")
                add_custom_command(OUTPUT ${vbscript_fixture}/wshom_tests.vbs
                    COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/testdata/native_loader/wshom_tests.vbs ${vbscript_fixture}/wshom_tests.vbs
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/wshom_tests.vbs VERBATIM)
                add_custom_target(wshom_fixture_${installer_arch} ALL DEPENDS ${vbscript_fixture}/wshom_tests.vbs)
                add_test(NAME native_wshom_${installer_arch} COMMAND raven --run-process --execution=native --stdio=inherit ${script_host} --
                    //nologo Z:${vbscript_fixture}/wshom_tests.vbs)
                set_tests_properties(native_wshom_${installer_arch} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "[0-9]+ checks passed" FAIL_REGULAR_EXPRESSION "FAIL|failed")
                # The JScript engine under the same host: the language, its built-in objects and the host's objects.
                add_custom_command(OUTPUT ${vbscript_fixture}/jscript_tests.js
                    COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/testdata/native_loader/jscript_tests.js ${vbscript_fixture}/jscript_tests.js
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/jscript_tests.js VERBATIM)
                add_custom_target(jscript_fixture_${installer_arch} ALL DEPENDS ${vbscript_fixture}/jscript_tests.js)
                add_test(NAME native_jscript_${installer_arch} COMMAND raven --run-process --execution=native --stdio=inherit ${script_host} --
                    //nologo Z:${vbscript_fixture}/jscript_tests.js)
                set_tests_properties(native_jscript_${installer_arch} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "[0-9]+ checks passed" FAIL_REGULAR_EXPRESSION "FAIL|failed")
            endif()
            # A package made by wixl, read back as a database: tables, SQL views and the summary information stream; then installed.
            if(RAVEN_WIXL AND installer_compiler)
                set(fixture ${MSI_FIXTURES}/${installer_arch})
                add_custom_command(OUTPUT ${fixture}/basic.msi ${fixture}/msi-database.exe ${fixture}/com-marshal.exe ${fixture}/local-server.exe ${fixture}/typelib-marshal.exe ${fixture}/typelib-read.exe ${fixture}/msi-install.exe ${fixture}/msi-patch.exe ${fixture}/msiexec-client.exe
                    ${fixture}/clicktorun/msi-clicktorun.exe ${fixture}/msi-ui.exe ${fixture}/msi-service.exe
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${fixture}
                    COMMAND ${RAVEN_WIXL} -a ${installer_arch} -o ${fixture}/basic.msi msi_basic.wxs
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/msi-database.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_database_client.c -lmsi -lole32 -lkernel32
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/com-marshal.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/com_marshal_client.c -lole32 -luuid -luser32 -lkernel32
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/local-server.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/local_server_client.c -lole32 -luuid -luser32 -ladvapi32 -lkernel32
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/typelib-marshal.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/typelib_marshal_client.c -loleaut32 -lole32 -luuid -luser32 -ladvapi32 -lkernel32
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/typelib-read.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/typelib_read_client.c -loleaut32 -lole32 -lkernel32
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/msi-install.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_install_client.c -lmsi -ladvapi32 -lkernel32
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -mno-stack-arg-probe -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/msi-patch.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_patch_client.c -lmsi -lole32 -ladvapi32 -lkernel32
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/msiexec-client.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/msiexec_client.c -lmsi -lkernel32
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/msi-service.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_service_client.c -ladvapi32 -lkernel32
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/msi-ui.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_ui_client.c -lmsi -luser32 -ladvapi32 -lkernel32
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${fixture}/clicktorun
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/clicktorun/msi-clicktorun.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_clicktorun_client.c -lmsi -ladvapi32 -lkernel32
                    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/testdata/native_loader
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/com_marshal_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/local_server_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/typelib_marshal_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/typelib_read_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_basic.wxs ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_payload.txt ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_database_client.c
                        ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_install_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_patch_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/msiexec_client.c
                        ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_clicktorun_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_ui_client.c
                        ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_service_client.c VERBATIM)
                add_custom_target(msi_database_fixture_${installer_arch} ALL DEPENDS ${fixture}/basic.msi ${fixture}/msi-database.exe ${fixture}/local-server.exe ${fixture}/typelib-marshal.exe ${fixture}/typelib-read.exe ${fixture}/msi-install.exe ${fixture}/msi-patch.exe
                    ${fixture}/msiexec-client.exe ${fixture}/clicktorun/msi-clicktorun.exe ${fixture}/msi-ui.exe ${fixture}/msi-service.exe)
                # A Click-to-Run product known only from its package manifest: a component's product and the files it publishes by qualifier.
                add_test(NAME native_msi_clicktorun_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000
                    ${fixture}/clicktorun/msi-clicktorun.exe)
                set_tests_properties(native_msi_clicktorun_${installer_arch} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/clicktorun-prefix)
                add_test(NAME native_msi_database_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000 ${fixture}/msi-database.exe)
                set_tests_properties(native_msi_database_${installer_arch} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/prefix)
                # The same package installed without a user interface and removed again: files, registry, product registration.
                add_test(NAME native_com_marshal_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000 ${fixture}/com-marshal.exe)
                set_tests_properties(native_com_marshal_${installer_arch} PROPERTIES TIMEOUT 90 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # A class served by another program, started from its LocalServer32 command and reached through its registered class object.
                add_test(NAME native_com_local_server_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000 ${fixture}/local-server.exe)
                set_tests_properties(native_com_local_server_${installer_arch} PROPERTIES TIMEOUT 90 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # An interface only a type library describes, called across processes with strings, variants, arrays and a callback.
                add_test(NAME native_com_typelib_marshal_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000 ${fixture}/typelib-marshal.exe)
                set_tests_properties(native_com_typelib_marshal_${installer_arch} PROPERTIES TIMEOUT 90 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # A library file whose pointer type was changed to point at itself still loads and describes its method.
                add_test(NAME native_typelib_read_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000 ${fixture}/typelib-read.exe)
                set_tests_properties(native_typelib_read_${installer_arch} PROPERTIES TIMEOUT 90 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # Maintenance: a patch built on the spot, applied, kept and removed; searches, features, source lists, an administrative image.
                add_test(NAME native_msi_patch_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=120000 ${fixture}/msi-patch.exe)
                set_tests_properties(native_msi_patch_${installer_arch} PROPERTIES TIMEOUT 150 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/patch-prefix)
                add_test(NAME native_msi_install_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000 ${fixture}/msi-install.exe)
                set_tests_properties(native_msi_install_${installer_arch} PROPERTIES TIMEOUT 120 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/install-prefix)
                # A prefix where a 32-bit setup's products were recorded under Wow6432Node has them in the 64-bit view from the next
                # program on.
                if(installer_arch STREQUAL x64)
                    add_custom_command(OUTPUT ${fixture}/installer-view.exe
                        COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                            -o ${fixture}/installer-view.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/installer_view_client.c -ladvapi32 -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/installer_view_client.c VERBATIM)
                    add_custom_target(installer_view_fixture ALL DEPENDS ${fixture}/installer-view.exe)
                    add_test(NAME native_installer_view COMMAND raven --run-process --execution=native --timeout-ms=60000 ${fixture}/installer-view.exe)
                    set_tests_properties(native_installer_view PROPERTIES TIMEOUT 120 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${fixture}/installer-view-prefix)
                endif()
                # The same package with its own dialogs at the full user interface level: another thread cancels the wizard once, then
                # goes through it, and what it chose is what the package installs.
                add_test(NAME native_msi_ui_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000 ${fixture}/msi-ui.exe)
                set_tests_properties(native_msi_ui_${installer_arch} PROPERTIES TIMEOUT 90 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/ui-prefix)
                # DLL custom actions run in the custom action server of the package's width: an immediate one records a property, a deferred
                # one fails on request and the installer rolls the installation back.
                if(installer_arch STREQUAL x86)
                    set(action_link -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp)
                else()
                    set(action_link -Wl,--entry,DllMain,--no-insert-timestamp)
                endif()
                file(MAKE_DIRECTORY ${fixture}/custom)
                add_custom_command(OUTPUT ${fixture}/custom/custom.msi ${fixture}/custom/msi-custom.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -shared -fno-stack-protector ${action_link}
                        -o ${fixture}/custom/msi_action.dll ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_action.c -lmsi -ladvapi32 -lkernel32
                    COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_payload.txt ${fixture}/custom/msi_payload.txt
                    COMMAND ${RAVEN_WIXL} -a ${installer_arch} -o ${fixture}/custom/custom.msi ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_custom.wxs
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/custom/msi-custom.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_custom_client.c -lmsi -ladvapi32 -lkernel32
                    WORKING_DIRECTORY ${fixture}/custom
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_action.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_custom.wxs
                        ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_custom_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_payload.txt VERBATIM)
                add_custom_target(msi_custom_fixture_${installer_arch} ALL DEPENDS ${fixture}/custom/custom.msi ${fixture}/custom/msi-custom.exe)
                add_test(NAME native_msi_custom_actions_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=120000
                    ${fixture}/custom/msi-custom.exe)
                set_tests_properties(native_msi_custom_actions_${installer_arch} PROPERTIES TIMEOUT 300 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/custom-prefix)
                # The same actions once process ids take six hex digits, as on a desktop that has run for a while: the custom action server
                # finds the pipe the installer names after its process id. Skipped where no process id namespace of our own is allowed.
                add_test(NAME native_msi_custom_actions_large_pid_${installer_arch} COMMAND ${Python3_EXECUTABLE}
                    ${PROJECT_SOURCE_DIR}/scripts/native-msi-large-pid.py $<TARGET_FILE:raven> ${fixture}/custom/msi-custom.exe)
                set_tests_properties(native_msi_custom_actions_large_pid_${installer_arch} PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77
                    PASS_REGULAR_EXPRESSION "PASS: " ENVIRONMENT RAVEN_PREFIX=${fixture}/large-pid-prefix)
                # A 64-bit package whose action library is 32-bit, as many real ones are: the action runs in the 32-bit custom action server.
                if(installer_arch STREQUAL x64 AND RAVEN_MINGW32_INSTALLER AND RAVEN_INSTALLER32_COMPONENT_DIR)
                    file(MAKE_DIRECTORY ${fixture}/wow64)
                    add_custom_command(OUTPUT ${fixture}/wow64/custom.msi ${fixture}/wow64/msi-custom.exe
                        COMMAND ${RAVEN_MINGW32_INSTALLER} -O2 -nostdlib -shared -fno-stack-protector -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp
                            -o ${fixture}/wow64/msi_action.dll ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_action.c -lmsi -ladvapi32 -lkernel32
                        COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_payload.txt ${fixture}/wow64/msi_payload.txt
                        COMMAND ${RAVEN_WIXL} -a x64 -o ${fixture}/wow64/custom.msi ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_custom.wxs
                        COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -DACTION_VIEW=KEY_WOW64_32KEY
                            -Wl,--entry,${installer_entry},--no-insert-timestamp -o ${fixture}/wow64/msi-custom.exe
                            ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_custom_client.c -lmsi -ladvapi32 -lkernel32
                        WORKING_DIRECTORY ${fixture}/wow64
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_action.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_custom.wxs
                            ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_custom_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_payload.txt VERBATIM)
                    add_custom_target(msi_wow64_custom_fixture ALL DEPENDS ${fixture}/wow64/custom.msi ${fixture}/wow64/msi-custom.exe)
                    add_test(NAME native_msi_wow64_custom_actions COMMAND raven --run-process --execution=native --timeout-ms=120000
                        ${fixture}/wow64/msi-custom.exe)
                    set_tests_properties(native_msi_wow64_custom_actions PROPERTIES TIMEOUT 300 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${fixture}/wow64-prefix)
                endif()
                # VBScript and JScript custom actions. wixl writes no script actions, so msibuild turns its library actions into ones that run a
                # function of the script in the Binary table (6, deferred without impersonation 3078; 5 for JScript) and into ones whose target
                # holds the script itself (38, and 37 for JScript).
                if(RAVEN_MSIBUILD)
                    file(MAKE_DIRECTORY ${fixture}/script)
                    add_custom_command(OUTPUT ${fixture}/script/script.msi ${fixture}/script/msi-script.exe
                        COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_payload.txt ${fixture}/script/msi_payload.txt
                        COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_script.vbs ${fixture}/script/msi_script.vbs
                        COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_script.js ${fixture}/script/msi_script.js
                        COMMAND ${RAVEN_WIXL} -a ${installer_arch} -o ${fixture}/script/script.msi ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_script.wxs
                        COMMAND ${RAVEN_MSIBUILD} ${fixture}/script/script.msi -q [=[UPDATE `CustomAction` SET `Type` = 6 WHERE `Type` = 1]=]
                        COMMAND ${RAVEN_MSIBUILD} ${fixture}/script/script.msi -q [=[UPDATE `CustomAction` SET `Type` = 3078 WHERE `Type` = 3073]=]
                        COMMAND ${RAVEN_MSIBUILD} ${fixture}/script/script.msi -q
                            [=[UPDATE `CustomAction` SET `Type` = 38, `Source` = '', `Target` = 'Session.Property("INLINE_RESULT") = "inline " & (6 * 7)' WHERE `Action` = 'Inline']=]
                        COMMAND ${RAVEN_MSIBUILD} ${fixture}/script/script.msi -q [=[UPDATE `CustomAction` SET `Type` = 5 WHERE `Action` = 'JMain']=]
                        COMMAND ${RAVEN_MSIBUILD} ${fixture}/script/script.msi -q
                            [=[UPDATE `CustomAction` SET `Type` = 37, `Source` = '', `Target` = 'Session.Property("JINLINE_RESULT") = "inline " + (6 * 7)' WHERE `Action` = 'JInline']=]
                        COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                            -o ${fixture}/script/msi-script.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_script_client.c -lmsi -ladvapi32 -lkernel32
                        WORKING_DIRECTORY ${fixture}/script
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_script.wxs ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_script.vbs
                            ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_script.js ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_script_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/msi_payload.txt VERBATIM)
                    add_custom_target(msi_script_fixture_${installer_arch} ALL DEPENDS ${fixture}/script/script.msi ${fixture}/script/msi-script.exe)
                    add_test(NAME native_msi_script_actions_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=120000
                        ${fixture}/script/msi-script.exe)
                    set_tests_properties(native_msi_script_actions_${installer_arch} PROPERTIES TIMEOUT 300 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${fixture}/script-prefix)
                endif()
                # The XML document object through COM: the prefix registers the component's classes, the program finds and makes one.
                add_custom_command(OUTPUT ${fixture}/msxml.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/msxml.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/msxml_client.c -lole32 -loleaut32 -luuid -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/msxml_client.c VERBATIM)
                add_custom_target(msxml_fixture_${installer_arch} ALL DEPENDS ${fixture}/msxml.exe)
                add_test(NAME native_msxml_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000 ${fixture}/msxml.exe)
                set_tests_properties(native_msxml_${installer_arch} PROPERTIES TIMEOUT 300 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/msxml-prefix)
                # Pictures through the imaging component and GDI+, as bootstrappers load their themes: decoded, converted and made a bitmap.
                add_custom_command(OUTPUT ${fixture}/imaging.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/imaging.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/imaging_client.c -lwindowscodecs -lgdiplus -lole32 -luuid -lgdi32
                        -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/imaging_client.c VERBATIM)
                add_custom_target(imaging_fixture_${installer_arch} ALL DEPENDS ${fixture}/imaging.exe)
                add_test(NAME native_imaging_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000 ${fixture}/imaging.exe)
                set_tests_properties(native_imaging_${installer_arch} PROPERTIES TIMEOUT 300 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/imaging-prefix)
                # PNG files of every kind the format allows keep their pixel format, palette and pixels; a 32-bit program gets an error
                # for a picture larger than its address space (png_formats_client.c).
                add_custom_command(OUTPUT ${fixture}/png-formats.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/png-formats.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/png_formats_client.c -lwindowscodecs -lole32 -luuid
                        -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/png_formats_client.c VERBATIM)
                add_custom_target(png_formats_fixture_${installer_arch} ALL DEPENDS ${fixture}/png-formats.exe)
                add_test(NAME native_png_formats_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000
                    ${fixture}/png-formats.exe)
                set_tests_properties(native_png_formats_${installer_arch} PROPERTIES TIMEOUT 120 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/png-formats-prefix)
                # BMP files whose pixel offset or rows run past their end are refused, also where the offset would wrap round a 32-bit
                # address space (bmp_offsets_client.c).
                add_custom_command(OUTPUT ${fixture}/bmp-offsets.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/bmp-offsets.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/bmp_offsets_client.c -lwindowscodecs -lole32 -luuid
                        -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/bmp_offsets_client.c VERBATIM)
                add_custom_target(bmp_offsets_fixture_${installer_arch} ALL DEPENDS ${fixture}/bmp-offsets.exe)
                add_test(NAME native_bmp_offsets_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000
                    ${fixture}/bmp-offsets.exe)
                set_tests_properties(native_bmp_offsets_${installer_arch} PROPERTIES TIMEOUT 120 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/bmp-offsets-prefix)
                # Icon entries: the core header's depth and mask, an offset and size that wrap a 32-bit address, and more colors than the
                # entry holds (icon_entries_client.c).
                add_custom_command(OUTPUT ${fixture}/icon-entries.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/icon-entries.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/icon_entries_client.c -lwindowscodecs -lole32 -luuid
                        -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/icon_entries_client.c VERBATIM)
                add_custom_target(icon_entries_fixture_${installer_arch} ALL DEPENDS ${fixture}/icon-entries.exe)
                add_test(NAME native_icon_entries_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000
                    ${fixture}/icon-entries.exe)
                set_tests_properties(native_icon_entries_${installer_arch} PROPERTIES TIMEOUT 120 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/icon-entries-prefix)
                # GIF frames found by their blocks' lengths after codes that break off inside a block (gif_frames_client.c).
                add_custom_command(OUTPUT ${fixture}/gif-frames.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/gif-frames.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/gif_frames_client.c -lwindowscodecs -lole32 -luuid
                        -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/gif_frames_client.c VERBATIM)
                add_custom_target(gif_frames_fixture_${installer_arch} ALL DEPENDS ${fixture}/gif-frames.exe)
                add_test(NAME native_gif_frames_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000
                    ${fixture}/gif-frames.exe)
                set_tests_properties(native_gif_frames_${installer_arch} PROPERTIES TIMEOUT 120 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/gif-frames-prefix)
                # Rich edit labels made transparent paint only their text over the parent, and ordinary ones their own background.
                add_custom_command(OUTPUT ${fixture}/richedit.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/richedit.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/richedit_client.c -luser32 -lgdi32 -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/richedit_client.c VERBATIM)
                add_custom_target(richedit_fixture_${installer_arch} ALL DEPENDS ${fixture}/richedit.exe)
                add_test(NAME native_richedit_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000 ${fixture}/richedit.exe)
                set_tests_properties(native_richedit_${installer_arch} PROPERTIES TIMEOUT 300 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/richedit-prefix)
                # Windowless rich edit through ITextServices2, drawn on a Direct2D render target as microsoft-ui-xaml's text boxes draw it.
                add_custom_command(OUTPUT ${fixture}/text-services.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -I${PROJECT_SOURCE_DIR}/native/guest/raven-riched20 -o ${fixture}/text-services.exe
                        ${PROJECT_SOURCE_DIR}/testdata/native_loader/text_services_client.c -loleaut32 -luser32 -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/text_services_client.c VERBATIM)
                add_custom_target(text_services_fixture_${installer_arch} ALL DEPENDS ${fixture}/text-services.exe)
                add_test(NAME native_text_services_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000
                    ${fixture}/text-services.exe)
                set_tests_properties(native_text_services_${installer_arch} PROPERTIES TIMEOUT 300 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/text-services-prefix)
                # Messages from the program's own message table, with inserts from a va_list, as installers write their logs.
                list(GET installer_compiler 0 installer_driver)
                # The tools beside the compiler, or on the path when it is reached through a wrapper directory such as ccache's.
                get_filename_component(installer_bin ${installer_driver} DIRECTORY)
                get_filename_component(installer_name ${installer_driver} NAME)
                string(REGEX REPLACE "gcc$" "windmc" message_name ${installer_name})
                string(REGEX REPLACE "gcc$" "windres" resource_name ${installer_name})
                find_program(RAVEN_WINDMC_${installer_arch} ${message_name} HINTS ${installer_bin})
                find_program(RAVEN_WINDRES_${installer_arch} ${resource_name} HINTS ${installer_bin})
                set(message_compiler ${RAVEN_WINDMC_${installer_arch}})
                set(resource_compiler ${RAVEN_WINDRES_${installer_arch}})
                file(MAKE_DIRECTORY ${fixture}/format)
                add_custom_command(OUTPUT ${fixture}/format.exe
                    COMMAND ${message_compiler} -h ${fixture}/format -r ${fixture}/format ${PROJECT_SOURCE_DIR}/testdata/native_loader/format_messages.mc
                    COMMAND ${resource_compiler} -O coff -I ${fixture}/format -i ${PROJECT_SOURCE_DIR}/testdata/native_loader/format_languages.rc -o ${fixture}/format/messages.o
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/format.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/format_client.c ${fixture}/format/messages.o -lkernel32
                    WORKING_DIRECTORY ${fixture}/format
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/format_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/format_languages.rc ${PROJECT_SOURCE_DIR}/testdata/native_loader/format_messages.mc VERBATIM)
                add_custom_target(format_fixture_${installer_arch} ALL DEPENDS ${fixture}/format.exe)
                add_test(NAME native_format_message_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000 ${fixture}/format.exe)
                set_tests_properties(native_format_message_${installer_arch} PROPERTIES TIMEOUT 120 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/format-prefix)
                # A library loaded by path from a folder of the program's names that path, and a child process opens the parent to watch it.
                file(MAKE_DIRECTORY ${fixture}/module-path/plugins)
                add_custom_command(OUTPUT ${fixture}/module-path/module-path.exe ${fixture}/module-path/plugins/module_plugin.dll
                    COMMAND ${installer_compiler} -O2 -nostdlib -shared -fno-stack-protector ${action_link}
                        -o ${fixture}/module-path/plugins/module_plugin.dll ${PROJECT_SOURCE_DIR}/testdata/native_loader/module_plugin.c -lkernel32
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/module-path/module-path.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/module_path_client.c -llz32 -luser32 -lkernel32 -lgcc
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/module_plugin.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/module_path_client.c VERBATIM)
                add_custom_target(module_path_fixture_${installer_arch} ALL DEPENDS ${fixture}/module-path/module-path.exe)
                add_test(NAME native_module_path_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000
                    ${fixture}/module-path/module-path.exe)
                set_tests_properties(native_module_path_${installer_arch} PROPERTIES TIMEOUT 120 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/module-path-prefix)
                set(winrt_local ${fixture}/winrt-local)
                file(MAKE_DIRECTORY ${winrt_local})
                add_custom_command(OUTPUT ${winrt_local}/winrt-local.exe ${winrt_local}/local-component.dll
                    COMMAND ${resource_compiler} -O coff -i winrt_local.rc -o ${winrt_local}/manifest.o
                    COMMAND ${installer_compiler} -O2 -nostdlib -shared -fno-stack-protector -fno-builtin ${action_link} -DRAVEN_WINRT_SERVER
                        -o ${winrt_local}/local-component.dll winrt_local.c -lruntimeobject -lkernel32
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${winrt_local}/winrt-local.exe winrt_local.c ${winrt_local}/manifest.o -lruntimeobject -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/winrt_local.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/winrt_local.rc
                        ${PROJECT_SOURCE_DIR}/testdata/native_loader/winrt_local.manifest
                    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/testdata/native_loader VERBATIM)
                add_custom_target(winrt_local_fixture_${installer_arch} ALL DEPENDS ${winrt_local}/winrt-local.exe ${winrt_local}/local-component.dll)
                add_test(NAME native_winrt_local_${installer_arch} COMMAND raven --run-process --execution=native ${winrt_local}/winrt-local.exe)
                set_tests_properties(native_winrt_local_${installer_arch} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                add_custom_command(OUTPUT ${fixture}/pathcch-append.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/pathcch-append.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/pathcch_append.c -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/pathcch_append.c VERBATIM)
                add_custom_target(pathcch_append_fixture_${installer_arch} ALL DEPENDS ${fixture}/pathcch-append.exe)
                add_test(NAME native_pathcch_append_${installer_arch} COMMAND raven --run-process --execution=native ${fixture}/pathcch-append.exe)
                set_tests_properties(native_pathcch_append_${installer_arch} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                add_custom_command(OUTPUT ${fixture}/apiset-services.exe
                    COMMAND ${resource_compiler} -O coff -i ${PROJECT_SOURCE_DIR}/testdata/native_loader/string_resources.rc -o ${fixture}/apiset-strings.o
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/apiset-services.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/apiset_services.c ${fixture}/apiset-strings.o -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/apiset_services.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/string_resources.rc VERBATIM)
                add_custom_target(apiset_services_fixture_${installer_arch} ALL DEPENDS ${fixture}/apiset-services.exe)
                add_test(NAME native_apiset_services_${installer_arch} COMMAND raven --run-process --execution=native ${fixture}/apiset-services.exe)
                set_tests_properties(native_apiset_services_${installer_arch} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                set(graphics_fixture ${fixture}/graphics-lookup)
                file(MAKE_DIRECTORY ${graphics_fixture}/driver)
                add_custom_command(OUTPUT ${graphics_fixture}/lookup.exe ${graphics_fixture}/driver/d3d11.dll
                    COMMAND ${installer_compiler} -O2 -nostdlib -shared -fno-stack-protector ${action_link}
                        -o ${graphics_fixture}/driver/d3d11.dll ${PROJECT_SOURCE_DIR}/testdata/native_loader/module_plugin.c -lkernel32
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${graphics_fixture}/lookup.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/graphics_lookup.c -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/module_plugin.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/graphics_lookup.c VERBATIM)
                add_custom_target(graphics_lookup_fixture_${installer_arch} ALL DEPENDS ${graphics_fixture}/lookup.exe ${graphics_fixture}/driver/d3d11.dll)
                add_test(NAME native_graphics_lookup_${installer_arch} COMMAND raven --run-process --execution=native ${graphics_fixture}/lookup.exe)
                set_tests_properties(native_graphics_lookup_${installer_arch} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_D3D_DIRECTORY=${graphics_fixture}/missing:${graphics_fixture}/driver)
                add_custom_command(OUTPUT ${fixture}/nt-io-completion.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/nt-io-completion.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/nt_io_completion.c -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/nt_io_completion.c VERBATIM)
                add_custom_target(nt_io_completion_fixture_${installer_arch} ALL DEPENDS ${fixture}/nt-io-completion.exe)
                add_test(NAME native_nt_io_completion_${installer_arch} COMMAND raven --run-process --execution=native ${fixture}/nt-io-completion.exe)
                set_tests_properties(native_nt_io_completion_${installer_arch} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                add_custom_command(OUTPUT ${fixture}/nt-wait-completion.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/nt-wait-completion.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/nt_wait_completion.c -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/nt_wait_completion.c VERBATIM)
                add_custom_target(nt_wait_completion_fixture_${installer_arch} ALL DEPENDS ${fixture}/nt-wait-completion.exe)
                add_test(NAME native_nt_wait_completion_${installer_arch} COMMAND raven --run-process --execution=native ${fixture}/nt-wait-completion.exe)
                set_tests_properties(native_nt_wait_completion_${installer_arch} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                add_custom_command(OUTPUT ${fixture}/alpc-attributes.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/alpc-attributes.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/alpc_attributes.c -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/alpc_attributes.c VERBATIM)
                add_custom_target(alpc_attributes_fixture_${installer_arch} ALL DEPENDS ${fixture}/alpc-attributes.exe)
                add_test(NAME native_alpc_attributes_${installer_arch} COMMAND raven --run-process --execution=native ${fixture}/alpc-attributes.exe)
                set_tests_properties(native_alpc_attributes_${installer_arch} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                add_custom_command(OUTPUT ${fixture}/alpc-port.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/alpc-port.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/alpc_port.c -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/alpc_port.c VERBATIM)
                add_custom_target(alpc_port_fixture_${installer_arch} ALL DEPENDS ${fixture}/alpc-port.exe)
                add_test(NAME native_alpc_port_${installer_arch} COMMAND raven --run-process --execution=native ${fixture}/alpc-port.exe)
                set_tests_properties(native_alpc_port_${installer_arch} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                add_custom_command(OUTPUT ${fixture}/alpc-wait.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/alpc-wait.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/alpc_wait.c -lkernel32 -ladvapi32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/alpc_wait.c VERBATIM)
                add_custom_target(alpc_wait_fixture_${installer_arch} ALL DEPENDS ${fixture}/alpc-wait.exe)
                add_test(NAME native_alpc_wait_${installer_arch} COMMAND raven --run-process --execution=native ${fixture}/alpc-wait.exe)
                set_tests_properties(native_alpc_wait_${installer_arch} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # Traced with every argument a call may take: a call made near the top of its stack shows what it can and goes on.
                add_test(NAME native_trace_arguments_${installer_arch} COMMAND raven --run-process --execution=native ${fixture}/alpc-wait.exe)
                set_tests_properties(native_trace_arguments_${installer_arch} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT "RAVEN_TRACE_API=1;RAVEN_TRACE_ARGS=12")
                add_custom_command(OUTPUT ${fixture}/alpc-round-trip.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/alpc-round-trip.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/alpc_round_trip.c -lkernel32 -ladvapi32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/alpc_round_trip.c VERBATIM)
                add_custom_target(alpc_round_trip_fixture_${installer_arch} ALL DEPENDS ${fixture}/alpc-round-trip.exe)
                add_test(NAME native_alpc_round_trip_${installer_arch} COMMAND raven --run-process --execution=native ${fixture}/alpc-round-trip.exe)
                set_tests_properties(native_alpc_round_trip_${installer_arch} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                add_test(NAME native_alpc_process_${installer_arch} COMMAND raven --run-process --execution=native ${fixture}/alpc-round-trip.exe -- --alpc-process)
                set_tests_properties(native_alpc_process_${installer_arch} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/alpc-process-prefix)
                add_test(NAME native_alpc_impersonation_${installer_arch} COMMAND raven --run-process --execution=native
                    ${fixture}/alpc-round-trip.exe -- --alpc-impersonation)
                set_tests_properties(native_alpc_impersonation_${installer_arch} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/alpc-impersonation-prefix)
                add_test(NAME native_alpc_dynamic_impersonation_${installer_arch} COMMAND raven --run-process --execution=native
                    ${fixture}/alpc-round-trip.exe -- --alpc-dynamic-impersonation)
                set_tests_properties(native_alpc_dynamic_impersonation_${installer_arch} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/alpc-dynamic-impersonation-prefix)
                add_custom_command(OUTPUT ${fixture}/nt-power-information.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/nt-power-information.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/nt_power_information.c -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/nt_power_information.c VERBATIM)
                add_custom_target(nt_power_information_fixture_${installer_arch} ALL DEPENDS ${fixture}/nt-power-information.exe)
                add_test(NAME native_nt_power_information_${installer_arch} COMMAND raven --run-process --execution=native ${fixture}/nt-power-information.exe)
                set_tests_properties(native_nt_power_information_${installer_arch} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                add_custom_command(OUTPUT ${fixture}/d3dkmt-contract.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/d3dkmt-contract.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/d3dkmt_contract.c -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/d3dkmt_contract.c VERBATIM)
                add_custom_target(d3dkmt_contract_fixture_${installer_arch} ALL DEPENDS ${fixture}/d3dkmt-contract.exe)
                add_test(NAME native_d3dkmt_contract_${installer_arch} COMMAND raven --run-process --execution=native ${fixture}/d3dkmt-contract.exe)
                set_tests_properties(native_d3dkmt_contract_${installer_arch} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                add_custom_command(OUTPUT ${fixture}/d3dkmt-adapter-info.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/d3dkmt-adapter-info.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/d3dkmt_adapter_info_client.c -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/d3dkmt_adapter_info_client.c VERBATIM)
                add_custom_target(d3dkmt_adapter_info_fixture_${installer_arch} ALL DEPENDS ${fixture}/d3dkmt-adapter-info.exe)
                add_test(NAME native_d3dkmt_adapter_info_${installer_arch} COMMAND raven --run-process --execution=native ${fixture}/d3dkmt-adapter-info.exe)
                set_tests_properties(native_d3dkmt_adapter_info_${installer_arch} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                add_custom_command(OUTPUT ${fixture}/shell-managed-window.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/shell-managed-window.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/shell_managed_window.c -luser32 -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/shell_managed_window.c VERBATIM)
                add_custom_target(shell_managed_window_fixture_${installer_arch} ALL DEPENDS ${fixture}/shell-managed-window.exe)
                add_test(NAME native_shell_managed_window_${installer_arch} COMMAND raven --run-process --execution=native ${fixture}/shell-managed-window.exe)
                set_tests_properties(native_shell_managed_window_${installer_arch} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # Side-by-side classes and visual styles: a program with the common controls 6 manifest gets the version 6 controls, contexts
                # activate from a manifest file, and the styles draw the accent default button.
                file(MAKE_DIRECTORY ${fixture}/actctx)
                add_custom_command(OUTPUT ${fixture}/actctx/actctx.exe ${fixture}/actctx/actctx.manifest
                    COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/testdata/native_loader/actctx.manifest ${fixture}/actctx/actctx.manifest
                    COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/testdata/native_loader/actctx_classes.manifest
                        ${PROJECT_SOURCE_DIR}/testdata/native_loader/Raven.Test.Managed.manifest ${fixture}/actctx
                    COMMAND ${resource_compiler} -O coff -i ${PROJECT_SOURCE_DIR}/testdata/native_loader/actctx.rc -o ${fixture}/actctx/actctx_res.o
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/actctx/actctx.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/actctx_client.c ${fixture}/actctx/actctx_res.o
                        -lcomctl32 -luxtheme -lole32 -luuid -lgdi32 -luser32 -lkernel32
                    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/testdata/native_loader
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/actctx_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/actctx.manifest
                        ${PROJECT_SOURCE_DIR}/testdata/native_loader/actctx_classes.manifest ${PROJECT_SOURCE_DIR}/testdata/native_loader/Raven.Test.Managed.manifest
                        ${PROJECT_SOURCE_DIR}/testdata/native_loader/actctx.rc VERBATIM)
                add_custom_target(actctx_fixture_${installer_arch} ALL DEPENDS ${fixture}/actctx/actctx.exe)
                add_test(NAME native_activation_contexts_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000
                    ${fixture}/actctx/actctx.exe)
                set_tests_properties(native_activation_contexts_${installer_arch} PROPERTIES TIMEOUT 120 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/actctx-prefix)
                # The .NET Framework 4.8 setup is told Windows 7 SP1, where it installs; the 4.8.1 setup, which installs only on Windows 10,
                # is told the version its manifest declares.
                file(MAKE_DIRECTORY ${fixture}/setup-version)
                add_custom_command(OUTPUT ${fixture}/setup-version/NDP48-x86-x64-AllOS-ENU.exe ${fixture}/setup-version/NDP481-x86-x64-AllOS-ENU.exe
                    COMMAND ${resource_compiler} -O coff -i setup_version.rc -o ${fixture}/setup-version/manifest.o
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/setup-version/NDP48-x86-x64-AllOS-ENU.exe setup_version_client.c ${fixture}/setup-version/manifest.o -lkernel32
                    COMMAND ${CMAKE_COMMAND} -E copy ${fixture}/setup-version/NDP48-x86-x64-AllOS-ENU.exe ${fixture}/setup-version/NDP481-x86-x64-AllOS-ENU.exe
                    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/testdata/native_loader
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/setup_version_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/setup_version.rc
                        ${PROJECT_SOURCE_DIR}/testdata/native_loader/setup_version.manifest VERBATIM)
                add_custom_target(setup_version_fixture_${installer_arch} ALL DEPENDS ${fixture}/setup-version/NDP481-x86-x64-AllOS-ENU.exe)
                foreach(setup IN ITEMS "NDP48|601" "NDP481|1000")
                    string(REPLACE "|" ";" setup "${setup}")
                    list(GET setup 0 setup_name)
                    list(GET setup 1 setup_version)
                    add_test(NAME native_setup_version_${setup_name}_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000
                        ${fixture}/setup-version/${setup_name}-x86-x64-AllOS-ENU.exe)
                    set_tests_properties(native_setup_version_${setup_name}_${installer_arch} PROPERTIES TIMEOUT 120
                        PASS_REGULAR_EXPRESSION "Native entry returned ${setup_version} " ENVIRONMENT "RAVEN_PREFIX=${fixture}/setup-version-prefix;RAVEN_NO_SNAPSHOT=1")
                endforeach()
                # Settings from the registry: a run switches the visual styles off as the control panel does, the next run starts without them.
                add_custom_command(OUTPUT ${fixture}/settings.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/settings.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/settings_client.c -luxtheme -ladvapi32 -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/settings_client.c VERBATIM)
                add_custom_target(settings_fixture_${installer_arch} ALL DEPENDS ${fixture}/settings.exe)
                add_test(NAME native_settings_reset_${installer_arch} COMMAND ${CMAKE_COMMAND} -E rm -rf ${fixture}/settings-prefix)
                add_test(NAME native_settings_${installer_arch} COMMAND sh -c "unset RAVEN_THEME; \"$1\" --run-process --execution=native --timeout-ms=60000 \"$2\" -- --write && unset RAVEN_THEME && \"$1\" --run-process --execution=native --timeout-ms=60000 \"$2\"" settings $<TARGET_FILE:raven> ${fixture}/settings.exe)
                set_tests_properties(native_settings_reset_${installer_arch} PROPERTIES FIXTURES_SETUP settings_${installer_arch})
                set_tests_properties(native_settings_${installer_arch} PROPERTIES TIMEOUT 120 FIXTURES_REQUIRED settings_${installer_arch}
                    PASS_REGULAR_EXPRESSION "Native entry returned 0 .*Native entry returned 0 " ENVIRONMENT RAVEN_PREFIX=${fixture}/settings-prefix)
                # What the setups of older frameworks rely on: executable heaps, read-only folders, the ANSI event log, the 64-bit .NET switch,
                # unquoted program paths, service settings, critical section fields, data file loads, bounded formatting and the shell functions
                # installers take by number.
                add_custom_command(OUTPUT ${fixture}/legacy.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/legacy.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/legacy_client.c -lshlwapi -luser32 -ladvapi32 -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/legacy_client.c VERBATIM)
                add_custom_target(legacy_fixture_${installer_arch} ALL DEPENDS ${fixture}/legacy.exe)
                add_test(NAME native_legacy_setup_services_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000 ${fixture}/legacy.exe)
                set_tests_properties(native_legacy_setup_services_${installer_arch} PROPERTIES TIMEOUT 120 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/legacy-prefix)
                # The session of services, where the Windows Installer server runs custom actions: its window station is not visible.
                add_test(NAME native_service_session_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000 --noninteractive
                    ${fixture}/legacy.exe -- --service)
                set_tests_properties(native_service_session_${installer_arch} PROPERTIES TIMEOUT 120 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/service-prefix)
                # What a Visual C++ redistributable leaves for programs, checked by the redistributable workflow below.
                add_custom_command(OUTPUT ${fixture}/redist-check.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/redist-check.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/redist_check.c -ladvapi32 -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/redist_check.c VERBATIM)
                add_custom_target(redist_check_fixture_${installer_arch} ALL DEPENDS ${fixture}/redist-check.exe)
                # A protected system: an installer writes its own kernel32 and msvcr120 into the system directory; both files are accepted and
                # their version reads as written, kernel32 stays the system's library and the redistributable loads from the new file.
                if(installer_arch STREQUAL x86)
                    set(library_entry _DllMain@12)
                else()
                    set(library_entry DllMain)
                endif()
                file(MAKE_DIRECTORY ${fixture}/protect)
                add_custom_command(OUTPUT ${fixture}/protect/protect.exe ${fixture}/protect/fake-library.dll
                    COMMAND ${resource_compiler} -O coff -i ${PROJECT_SOURCE_DIR}/testdata/native_loader/fake_library.rc -o ${fixture}/protect/fake_library_res.o
                    COMMAND ${installer_compiler} -O2 -shared -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${library_entry},--no-insert-timestamp
                        -o ${fixture}/protect/fake-library.dll ${PROJECT_SOURCE_DIR}/testdata/native_loader/fake_library.c ${fixture}/protect/fake_library_res.o
                        -lkernel32
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/protect/protect.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/protect_client.c -lversion -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/fake_library.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/fake_library.rc
                        ${PROJECT_SOURCE_DIR}/testdata/native_loader/protect_client.c VERBATIM)
                add_custom_target(protect_fixture_${installer_arch} ALL DEPENDS ${fixture}/protect/protect.exe)
                add_test(NAME native_protected_system_${installer_arch} COMMAND sh -c "rm -rf \"$3\" && RAVEN_PREFIX=\"$3\" \"$1\" --run-process --execution=native --timeout-ms=60000 \"$2\" -- --install && RAVEN_PREFIX=\"$3\" \"$1\" --run-process --execution=native --timeout-ms=60000 \"$2\"" protect $<TARGET_FILE:raven> ${fixture}/protect/protect.exe ${fixture}/protect-prefix)
                set_tests_properties(native_protected_system_${installer_arch} PROPERTIES TIMEOUT 120
                    PASS_REGULAR_EXPRESSION "Native entry returned 0 .*Native entry returned 0 ")
                # Work left for a restart: moves and deletions MoveFileEx delays, and a RunOnce entry, carried out by `raven --reboot`.
                add_custom_command(OUTPUT ${fixture}/pending.exe
                    COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                        -o ${fixture}/pending.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/pending_client.c -ladvapi32 -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/pending_client.c VERBATIM)
                add_custom_target(pending_fixture_${installer_arch} ALL DEPENDS ${fixture}/pending.exe)
                # The restart runs its programs without a window, wherever the tests are started from.
                add_test(NAME native_pending_restart_${installer_arch} COMMAND sh -c "set -e; unset WAYLAND_DISPLAY; rm -rf \"$3\"; export RAVEN_PREFIX=\"$3\"; \"$1\" --run-process --execution=native --timeout-ms=60000 \"$2\" -- --schedule | grep -q \"Native entry returned 0 \"; \"$1\" --reboot; \"$1\" --run-process --execution=native --timeout-ms=60000 \"$2\" | grep -q \"Native entry returned 0 \"; echo PASS: delayed moves and RunOnce carried out at the restart" pending $<TARGET_FILE:raven> ${fixture}/pending.exe ${fixture}/pending-prefix)
                set_tests_properties(native_pending_restart_${installer_arch} PROPERTIES TIMEOUT 300 PASS_REGULAR_EXPRESSION "PASS: delayed moves")
                # Prefix snapshots: an installer runs, the prefix is kept before it, and one command takes the prefix back to it.
                if(installer_arch STREQUAL x86)
                    file(MAKE_DIRECTORY ${fixture}/snapshot)
                    add_custom_command(OUTPUT ${fixture}/snapshot/setup-sample.exe ${fixture}/snapshot/snapshot-check.exe
                        COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                            -o ${fixture}/snapshot/setup-sample.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/snapshot_client.c -ladvapi32 -lkernel32
                        COMMAND ${CMAKE_COMMAND} -E copy ${fixture}/snapshot/setup-sample.exe ${fixture}/snapshot/snapshot-check.exe
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/snapshot_client.c VERBATIM)
                    add_custom_target(snapshot_fixture ALL DEPENDS ${fixture}/snapshot/setup-sample.exe)
                    add_test(NAME native_prefix_snapshot COMMAND sh -c "set -e; rm -rf \"$3\" \"$3.snapshots\"; export RAVEN_PREFIX=\"$3\"; \"$1\" --run-process --execution=native --timeout-ms=60000 \"$2/setup-sample.exe\" -- --install | grep -q \"Native entry returned 0 \"; \"$1\" --list-snapshots | grep -q install-setup-sample; \"$1\" --run-process --execution=native --timeout-ms=60000 \"$2/snapshot-check.exe\" -- --present | grep -q \"Native entry returned 0 \"; \"$1\" --restore-prefix; \"$1\" --run-process --execution=native --timeout-ms=60000 \"$2/snapshot-check.exe\" | grep -q \"Native entry returned 0 \"; echo PASS: snapshot taken before the installation and restored" snapshot $<TARGET_FILE:raven> ${fixture}/snapshot ${fixture}/snapshot-prefix)
                    set_tests_properties(native_prefix_snapshot PROPERTIES TIMEOUT 300 PASS_REGULAR_EXPRESSION "PASS: snapshot taken")
                    # Programs of one prefix see each other without changing each other: an installation is recorded, the program it installed
                    # changes the shared files and values only in its own layer, a program it starts sees them unchanged, and the layer
                    # thrown away gives the program the shared ones back. A program nothing installed, run from the host, gets a layer too,
                    # and a helper it starts that nothing installed shares it.
                    add_custom_command(OUTPUT ${fixture}/snapshot/setup-layer.exe ${fixture}/snapshot/layer-seed.exe ${fixture}/snapshot/setup-seed.exe
                        ${fixture}/snapshot/layer-helper.exe
                        COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                            -o ${fixture}/snapshot/setup-layer.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/layer_client.c -ladvapi32 -lkernel32
                        COMMAND ${CMAKE_COMMAND} -E copy ${fixture}/snapshot/setup-layer.exe ${fixture}/snapshot/layer-seed.exe
                        COMMAND ${CMAKE_COMMAND} -E copy ${fixture}/snapshot/setup-layer.exe ${fixture}/snapshot/setup-seed.exe
                        COMMAND ${CMAKE_COMMAND} -E copy ${fixture}/snapshot/setup-layer.exe ${fixture}/snapshot/layer-helper.exe
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/layer_client.c VERBATIM)
                    add_custom_target(layer_fixture ALL DEPENDS ${fixture}/snapshot/setup-layer.exe)
                    add_test(NAME native_app_layers COMMAND sh -c "set -e; rm -rf \"$3\" \"$3.snapshots\" \"$3.apps\" \"$3.layers\"; export RAVEN_PREFIX=\"$3\"; R=\"$1\"; D=\"$2\"; P=\"$3\"; run_as() { \"$R\" --run-process --execution=native --timeout-ms=120000 \"$1\" -- \"$2\" | grep -q \"Native entry returned 0 \" || { echo FAIL: \"$1\" \"$2\"; exit 1; }; }; run_as \"$D/setup-seed.exe\" --seed; run_as \"$D/setup-layer.exe\" --install; \"$R\" --list-apps | grep -qx setup-layer; run_as \"$P/drive_c/Program Files/LayerApp/layer-app.exe\" --use; grep -qx app \"$P.layers/setup-layer/drive_c/layer-shared.txt\"; grep -qx base \"$P/drive_c/layer-shared.txt\"; test -f \"$P/drive_c/layer-other.txt\"; run_as \"$D/layer-seed.exe\" --base; \"$R\" --discard-layer setup-layer | grep -q discarded; run_as \"$P/drive_c/Program Files/LayerApp/layer-app.exe\" --fresh; mkdir -p \"$P/drive_c/Tools/LayerHelper\"; cp \"$D/layer-helper.exe\" \"$P/drive_c/Tools/LayerHelper/\"; run_as \"$P/drive_c/Tools/LayerHelper/layer-helper.exe\" --alone; \"$R\" --list-apps | grep -q ^layer-helper-; run_as \"$D/layer-seed.exe\" --portable; \"$R\" --list-apps | grep -q ^layer-seed-; run_as \"$P/drive_c/windows/layer-check.exe\" --base; grep -qx mine \"$P/drive_c/layer-portable.txt\"; grep -qx portable \"$P.layers\"/layer-seed-*/drive_c/layer-shared.txt; grep -qx base \"$P/drive_c/layer-shared.txt\"; grep -qx v2 \"$P/drive_c/LayerGame/data.txt\"; ! \"$R\" --list-apps | grep -q ^layer-game-; echo PASS: each installed program changes the shared prefix only in its own layer" layers $<TARGET_FILE:raven> ${fixture}/snapshot ${fixture}/layer-prefix)
                    set_tests_properties(native_app_layers PROPERTIES TIMEOUT 600 PASS_REGULAR_EXPRESSION "PASS: each installed program")
                endif()
                # Programs built against each Visual C++ runtime from 2005 to 2013: the 2005 and 2008 ones name their side-by-side assembly
                # in the manifest, the later ones find their library in the system directory.
                if(installer_arch STREQUAL x86)
                    set(crt_architecture x86)
                    set(crt_system syswow64)
                else()
                    set(crt_architecture amd64)
                    set(crt_system system32)
                endif()
                set(crt_outputs)
                foreach(crt_version 80 90 100 110 120)
                    set(crt_objects)
                    if(crt_version STREQUAL 80 OR crt_version STREQUAL 90)
                        if(crt_version STREQUAL 80)
                            set(crt_assembly 8.0.50727.762)
                        else()
                            set(crt_assembly 9.0.21022.8)
                        endif()
                        configure_file(${PROJECT_SOURCE_DIR}/testdata/native_loader/crt_check.manifest.in ${fixture}/crt-vc${crt_version}.manifest @ONLY)
                        file(WRITE ${fixture}/crt-vc${crt_version}.rc "1 24 \"crt-vc${crt_version}.manifest\"\n")
                        add_custom_command(OUTPUT ${fixture}/crt-vc${crt_version}_res.o
                            COMMAND ${resource_compiler} -O coff -i ${fixture}/crt-vc${crt_version}.rc -o ${fixture}/crt-vc${crt_version}_res.o
                            WORKING_DIRECTORY ${fixture}
                            DEPENDS ${fixture}/crt-vc${crt_version}.rc ${fixture}/crt-vc${crt_version}.manifest VERBATIM)
                        set(crt_objects ${fixture}/crt-vc${crt_version}_res.o)
                        set(crt_place "\\\\winsxs\\\\${crt_architecture}_microsoft.vc${crt_version}.crt_1fc8b3b9a1e18e3b_")
                    else()
                        set(crt_place "\\\\windows\\\\${crt_system}\\\\msvcr${crt_version}.dll")
                    endif()
                    add_custom_command(OUTPUT ${fixture}/crt-vc${crt_version}.exe
                        COMMAND ${installer_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${installer_entry},--no-insert-timestamp
                            "-DCRT_NAME=L\"msvcr${crt_version}.dll\"" "-DCRT_PLACE=L\"${crt_place}\""
                            -o ${fixture}/crt-vc${crt_version}.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/crt_check.c ${crt_objects}
                            -lmsvcr${crt_version} -luser32 -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/crt_check.c ${crt_objects} VERBATIM)
                    list(APPEND crt_outputs ${fixture}/crt-vc${crt_version}.exe)
                endforeach()
                add_custom_target(crt_check_fixture_${installer_arch} ALL DEPENDS ${crt_outputs})
                # msiexec found by name in the system directory, installing and removing the package from the command line.
                add_test(NAME native_msiexec_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000 ${fixture}/msiexec-client.exe)
                set_tests_properties(native_msiexec_${installer_arch} PROPERTIES TIMEOUT 300 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/msiexec-prefix)
                # The Windows Installer service started through the service manager, which runs msiexec /V, and stopped again.
                add_test(NAME native_msi_service_${installer_arch} COMMAND raven --run-process --execution=native --timeout-ms=60000 ${fixture}/msi-service.exe)
                set_tests_properties(native_msi_service_${installer_arch} PROPERTIES TIMEOUT 120 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${fixture}/msi-service-prefix)
            endif()
        endforeach()
        if(RAVEN_INSTALLER32_COMPONENT_DIR AND RAVEN_MINGW32_INSTALLER)
            set(SYSTEM_COMPONENT_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/system-component-client.exe)
            add_custom_command(OUTPUT ${SYSTEM_COMPONENT_CLIENT}
                COMMAND ${RAVEN_MINGW32_INSTALLER} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,_raven_entry,--no-insert-timestamp -o ${SYSTEM_COMPONENT_CLIENT}
                    ${PROJECT_SOURCE_DIR}/testdata/native_loader/system_component_client.c -lkernel32 -lwintrust
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/system_component_client.c VERBATIM)
            add_custom_target(system_component_fixture ALL DEPENDS ${SYSTEM_COMPONENT_CLIENT})
            add_test(NAME native_system_components_x32 COMMAND raven --run-process --execution=native ${SYSTEM_COMPONENT_CLIENT})
            set_tests_properties(native_system_components_x32 PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/system-components-prefix)
        endif()
        if(RAVEN_MINGW32_INSTALLER)
            set(FOLD_VOLUME_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/fold-volume-client.exe)
            add_custom_command(OUTPUT ${FOLD_VOLUME_CLIENT}
                COMMAND ${RAVEN_MINGW32_INSTALLER} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,_raven_entry,--no-insert-timestamp -o ${FOLD_VOLUME_CLIENT}
                    ${PROJECT_SOURCE_DIR}/testdata/native_loader/fold_volume_client.c -lkernel32 -lntdll
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/fold_volume_client.c VERBATIM)
            add_custom_target(fold_volume_fixture ALL DEPENDS ${FOLD_VOLUME_CLIENT})
            add_test(NAME native_fold_volume_x32 COMMAND raven --run-process --execution=native ${FOLD_VOLUME_CLIENT})
            set_tests_properties(native_fold_volume_x32 PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/fold-volume-prefix)
        endif()
        # SQLite as Windows ships it, winsqlite3.dll (scripts/provision-sqlite.py), for 64-bit programs.
        set(RAVEN_SQLITE_COMPONENT_DIR "" CACHE PATH "Directory holding winsqlite3.dll built by scripts/provision-sqlite.py")
        if(RAVEN_SQLITE_COMPONENT_DIR)
            if(NOT EXISTS "${RAVEN_SQLITE_COMPONENT_DIR}/winsqlite3.dll")
                message(FATAL_ERROR "Configured SQLite component does not exist: ${RAVEN_SQLITE_COMPONENT_DIR}/winsqlite3.dll")
            endif()
            add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/winsqlite3.dll
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RAVEN_SQLITE_COMPONENT_DIR}/winsqlite3.dll ${CMAKE_CURRENT_BINARY_DIR}/winsqlite3.dll
                DEPENDS ${RAVEN_SQLITE_COMPONENT_DIR}/winsqlite3.dll VERBATIM)
            add_custom_target(sqlite_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/winsqlite3.dll)
            set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/winsqlite3.dll)
            set(SQLITE_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/sqlite-client.exe)
            add_custom_command(OUTPUT ${SQLITE_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,raven_entry,--no-insert-timestamp
                    -o ${SQLITE_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/sqlite_client.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/sqlite_client.c VERBATIM)
            add_custom_target(sqlite_fixture ALL DEPENDS ${SQLITE_CLIENT} sqlite_component)
            add_test(NAME native_sqlite_x64 COMMAND raven --run-process --execution=native ${SQLITE_CLIENT})
            set_tests_properties(native_sqlite_x64 PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/sqlite-prefix)
        endif()
        set(RAVEN_CONTROLS_COMPONENT_DIR "" CACHE PATH "Directory holding the common controls component built by scripts/provision-controls.py")
        # The same components built for 32-bit programs (scripts/provision-controls.py --arch x86); they sit in a directory beside the runtime.
        set(RAVEN_CONTROLS32_COMPONENT_DIR "" CACHE PATH "Directory holding the 32-bit components built by scripts/provision-controls.py --arch x86")
        if(RAVEN_CONTROLS32_COMPONENT_DIR)
            foreach(component comctl32.dll raven-user32.dll raven-shell.dll)
                if(NOT EXISTS "${RAVEN_CONTROLS32_COMPONENT_DIR}/${component}")
                    message(FATAL_ERROR "Configured 32-bit controls component does not exist: ${component}")
                endif()
            endforeach()
            add_custom_target(raven_controls32_components
                COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:raven>/x86
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RAVEN_CONTROLS32_COMPONENT_DIR}/comctl32.dll $<TARGET_FILE_DIR:raven>/x86/comctl32.dll
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RAVEN_CONTROLS32_COMPONENT_DIR}/raven-user32.dll $<TARGET_FILE_DIR:raven>/x86/raven-user32.dll
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RAVEN_CONTROLS32_COMPONENT_DIR}/raven-shell.dll $<TARGET_FILE_DIR:raven>/x86/raven-shell.dll
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RAVEN_CONTROLS32_COMPONENT_DIR}/control.exe $<TARGET_FILE_DIR:raven>/x86/control.exe
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RAVEN_CONTROLS32_COMPONENT_DIR}/raven-picker.exe $<TARGET_FILE_DIR:raven>/x86/raven-picker.exe
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RAVEN_CONTROLS32_COMPONENT_DIR}/raven-host.exe $<TARGET_FILE_DIR:raven>/x86/raven-host.exe
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RAVEN_CONTROLS32_COMPONENT_DIR}/regedit.exe $<TARGET_FILE_DIR:raven>/x86/regedit.exe)
            # Run at every build, so a component provisioned again reaches the runtime without relinking it.
            add_dependencies(raven raven_controls32_components)
            # The 32-bit file dialog's picker and host program ship with the runtime too.
            set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-picker.exe ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-host.exe)
            # Windows Animation, dism.exe and fondue.exe too, which a 32-bit program finds in SysWOW64 as on Windows.
            foreach(component raven-dwrite.dll raven-d2d1.dll raven-uianimation.dll dism.exe fondue.exe)
                if(EXISTS "${RAVEN_CONTROLS32_COMPONENT_DIR}/${component}")
                    add_custom_command(TARGET raven_controls32_components POST_BUILD
                        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RAVEN_CONTROLS32_COMPONENT_DIR}/${component} $<TARGET_FILE_DIR:raven>/x86/${component})
                endif()
            endforeach()
            if(RAVEN_MINGW32 AND FREETYPE_FOUND)
                set(DWRITE_CLIENT32 ${CMAKE_CURRENT_BINARY_DIR}/dwrite-client32.exe)
                add_custom_command(OUTPUT ${DWRITE_CLIENT32}
                    COMMAND ${RAVEN_MINGW32} -nostdlib -O1 -fno-builtin -fno-stack-protector -DRAVEN_TEST_DWRITE_LATE
                        -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${DWRITE_CLIENT32} ${PROJECT_SOURCE_DIR}/testdata/native_loader/dwrite_client.c -lkernel32 -lgcc
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/dwrite_client.c VERBATIM)
                add_custom_target(dwrite_fixture32 ALL DEPENDS ${DWRITE_CLIENT32})
                add_test(NAME native_dwrite_x32 COMMAND raven --run-process --execution=native --timeout-ms=20000 ${DWRITE_CLIENT32})
                set_tests_properties(native_dwrite_x32 PROPERTIES TIMEOUT 40 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # The system font collection of the newer factories in both family models.
                set(DWRITE_TYPOGRAPHIC_CLIENT32 ${CMAKE_CURRENT_BINARY_DIR}/dwrite-typographic32.exe)
                add_custom_command(OUTPUT ${DWRITE_TYPOGRAPHIC_CLIENT32}
                    COMMAND ${RAVEN_MINGW32} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${DWRITE_TYPOGRAPHIC_CLIENT32} ${PROJECT_SOURCE_DIR}/testdata/native_loader/dwrite_typographic_client.c -lkernel32 -lgcc
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/dwrite_typographic_client.c VERBATIM)
                add_custom_target(dwrite_typographic_fixture32 ALL DEPENDS ${DWRITE_TYPOGRAPHIC_CLIENT32})
                add_test(NAME native_dwrite_typographic_x32 COMMAND raven --run-process --execution=native --timeout-ms=20000 ${DWRITE_TYPOGRAPHIC_CLIENT32})
                set_tests_properties(native_dwrite_typographic_x32 PROPERTIES TIMEOUT 40 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # Faces of the newest kinds, font resources, references with simulations and axis values, and fallback by axes.
                set(DWRITE_RESOURCE_CLIENT32 ${CMAKE_CURRENT_BINARY_DIR}/dwrite-resource32.exe)
                add_custom_command(OUTPUT ${DWRITE_RESOURCE_CLIENT32}
                    COMMAND ${RAVEN_MINGW32} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${DWRITE_RESOURCE_CLIENT32} ${PROJECT_SOURCE_DIR}/testdata/native_loader/dwrite_resource_client.c -lkernel32 -lgcc
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/dwrite_resource_client.c VERBATIM)
                add_custom_target(dwrite_resource_fixture32 ALL DEPENDS ${DWRITE_RESOURCE_CLIENT32})
                add_test(NAME native_dwrite_resource_x32 COMMAND raven --run-process --execution=native --timeout-ms=20000 ${DWRITE_RESOURCE_CLIENT32})
                set_tests_properties(native_dwrite_resource_x32 PROPERTIES TIMEOUT 40 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # The direction of a text from its content, through the analyzer's private interface.
                set(DWRITE_DIRECTION_CLIENT32 ${CMAKE_CURRENT_BINARY_DIR}/dwrite-direction32.exe)
                add_custom_command(OUTPUT ${DWRITE_DIRECTION_CLIENT32}
                    COMMAND ${RAVEN_MINGW32} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${DWRITE_DIRECTION_CLIENT32} ${PROJECT_SOURCE_DIR}/testdata/native_loader/dwrite_direction_client.c -lkernel32 -lgcc
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/dwrite_direction_client.c VERBATIM)
                add_custom_target(dwrite_direction_fixture32 ALL DEPENDS ${DWRITE_DIRECTION_CLIENT32})
                add_test(NAME native_dwrite_direction_x32 COMMAND raven --run-process --execution=native --timeout-ms=20000 ${DWRITE_DIRECTION_CLIENT32})
                set_tests_properties(native_dwrite_direction_x32 PROPERTIES TIMEOUT 40 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            endif()
            if(RAVEN_MINGW32 AND RAVEN_INSTALLER32_COMPONENT_DIR AND RAVEN_SKIA_LIBRARY)
                set(D2D1_CONTEXT_CLIENT32 ${CMAKE_CURRENT_BINARY_DIR}/d2d1-context32.exe)
                add_custom_command(OUTPUT ${D2D1_CONTEXT_CLIENT32}
                    COMMAND ${RAVEN_MINGW32} -nostdlib -O1 -fno-builtin -fno-stack-protector
                        -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${D2D1_CONTEXT_CLIENT32} ${PROJECT_SOURCE_DIR}/testdata/native_loader/d2d1_context_client.c -lole32 -lkernel32 -lgcc
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/d2d1_context_client.c VERBATIM)
                add_custom_target(d2d1_context_fixture32 ALL DEPENDS ${D2D1_CONTEXT_CLIENT32})
                add_test(NAME native_d2d1_context_x32 COMMAND raven --run-process --execution=native ${D2D1_CONTEXT_CLIENT32})
                set_tests_properties(native_d2d1_context_x32 PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            endif()
        endif()
        if(RAVEN_CONTROLS_COMPONENT_DIR)
            if(NOT EXISTS "${RAVEN_CONTROLS_COMPONENT_DIR}/comctl32.dll")
                message(FATAL_ERROR "Configured controls component does not exist")
            endif()
            add_custom_target(raven_controls_components
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RAVEN_CONTROLS_COMPONENT_DIR}/comctl32.dll $<TARGET_FILE_DIR:raven>/comctl32.dll
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RAVEN_CONTROLS_COMPONENT_DIR}/raven-user32.dll $<TARGET_FILE_DIR:raven>/raven-user32.dll
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RAVEN_CONTROLS_COMPONENT_DIR}/raven-shell.dll $<TARGET_FILE_DIR:raven>/raven-shell.dll
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RAVEN_CONTROLS_COMPONENT_DIR}/control.exe $<TARGET_FILE_DIR:raven>/control.exe
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RAVEN_CONTROLS_COMPONENT_DIR}/raven-picker.exe $<TARGET_FILE_DIR:raven>/raven-picker.exe
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RAVEN_CONTROLS_COMPONENT_DIR}/raven-host.exe $<TARGET_FILE_DIR:raven>/raven-host.exe
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RAVEN_CONTROLS_COMPONENT_DIR}/dism.exe $<TARGET_FILE_DIR:raven>/dism.exe
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RAVEN_CONTROLS_COMPONENT_DIR}/fondue.exe $<TARGET_FILE_DIR:raven>/fondue.exe
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RAVEN_CONTROLS_COMPONENT_DIR}/regedit.exe $<TARGET_FILE_DIR:raven>/regedit.exe
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RAVEN_CONTROLS_COMPONENT_DIR}/raven-dwrite.dll $<TARGET_FILE_DIR:raven>/raven-dwrite.dll
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RAVEN_CONTROLS_COMPONENT_DIR}/raven-d2d1.dll $<TARGET_FILE_DIR:raven>/raven-d2d1.dll
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RAVEN_CONTROLS_COMPONENT_DIR}/raven-uianimation.dll $<TARGET_FILE_DIR:raven>/raven-uianimation.dll
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RAVEN_CONTROLS_COMPONENT_DIR}/ucrtbase.dll $<TARGET_FILE_DIR:raven>/ucrtbase.dll)
            # Run at every build, so a component provisioned again reaches the runtime without relinking it.
            add_dependencies(raven raven_controls_components)
            # The file dialog's picker and the program it runs the host's side through ship with the runtime, as the copies above put them.
            set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/raven-picker.exe ${CMAKE_CURRENT_BINARY_DIR}/raven-host.exe)
            set(EDIT_TEXT_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/edit-text.exe)
            add_custom_command(OUTPUT ${EDIT_TEXT_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib
                    -Wl,--entry,raven_entry,--image-base,0x1da000000,--no-insert-timestamp
                    -o ${EDIT_TEXT_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/edit_text_client.c -lkernel32 -luser32 -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/edit_text_client.c VERBATIM)
            add_custom_target(edit_text_fixture ALL DEPENDS ${EDIT_TEXT_CLIENT})
            add_test(NAME native_edit_text_contract COMMAND raven --run-process --execution=native ${EDIT_TEXT_CLIENT})
            set_tests_properties(native_edit_text_contract PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            # DirectWrite: fonts, a face, metrics, tables, an outline and a rendered glyph run, through the public interfaces.
            set(DWRITE_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/dwrite-client.exe)
            add_custom_command(OUTPUT ${DWRITE_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1dd000000,--no-insert-timestamp
                    -o ${DWRITE_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/dwrite_client.c -ldwrite -lkernel32 -lgcc
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/dwrite_client.c VERBATIM)
            add_custom_target(dwrite_fixture ALL DEPENDS ${DWRITE_CLIENT})
            if(FREETYPE_FOUND AND EXISTS "${RAVEN_CONTROLS_COMPONENT_DIR}/raven-dwrite.dll")
                add_test(NAME native_dwrite COMMAND raven --run-process --execution=native --timeout-ms=20000 ${DWRITE_CLIENT})
                set_tests_properties(native_dwrite PROPERTIES TIMEOUT 40 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # The system font collection of the newer factories in both family models.
                set(DWRITE_TYPOGRAPHIC_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/dwrite-typographic64.exe)
                add_custom_command(OUTPUT ${DWRITE_TYPOGRAPHIC_CLIENT}
                    COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,raven_entry,--no-insert-timestamp
                        -o ${DWRITE_TYPOGRAPHIC_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/dwrite_typographic_client.c -lkernel32 -lgcc
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/dwrite_typographic_client.c VERBATIM)
                add_custom_target(dwrite_typographic_fixture ALL DEPENDS ${DWRITE_TYPOGRAPHIC_CLIENT})
                add_test(NAME native_dwrite_typographic_x64 COMMAND raven --run-process --execution=native --timeout-ms=20000 ${DWRITE_TYPOGRAPHIC_CLIENT})
                set_tests_properties(native_dwrite_typographic_x64 PROPERTIES TIMEOUT 40 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # Faces of the newest kinds, font resources, references with simulations and axis values, and fallback by axes.
                set(DWRITE_RESOURCE_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/dwrite-resource64.exe)
                add_custom_command(OUTPUT ${DWRITE_RESOURCE_CLIENT}
                    COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,raven_entry,--no-insert-timestamp
                        -o ${DWRITE_RESOURCE_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/dwrite_resource_client.c -lkernel32 -lgcc
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/dwrite_resource_client.c VERBATIM)
                add_custom_target(dwrite_resource_fixture ALL DEPENDS ${DWRITE_RESOURCE_CLIENT})
                add_test(NAME native_dwrite_resource_x64 COMMAND raven --run-process --execution=native --timeout-ms=20000 ${DWRITE_RESOURCE_CLIENT})
                set_tests_properties(native_dwrite_resource_x64 PROPERTIES TIMEOUT 40 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # The direction of a text from its content, through the analyzer's private interface.
                set(DWRITE_DIRECTION_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/dwrite-direction64.exe)
                add_custom_command(OUTPUT ${DWRITE_DIRECTION_CLIENT}
                    COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,raven_entry,--no-insert-timestamp
                        -o ${DWRITE_DIRECTION_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/dwrite_direction_client.c -lkernel32 -lgcc
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/dwrite_direction_client.c VERBATIM)
                add_custom_target(dwrite_direction_fixture ALL DEPENDS ${DWRITE_DIRECTION_CLIENT})
                add_test(NAME native_dwrite_direction_x64 COMMAND raven --run-process --execution=native --timeout-ms=20000 ${DWRITE_DIRECTION_CLIENT})
                set_tests_properties(native_dwrite_direction_x64 PROPERTIES TIMEOUT 40 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            endif()
            # Pipes: overlapped transfers that report to a port, cancellation, message mode, a blocking read on a thread and anonymous pipes.
            set(PIPE_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/pipe-client.exe)
            add_custom_command(OUTPUT ${PIPE_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1de000000,--no-insert-timestamp
                    -o ${PIPE_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/pipe_client.c -lkernel32 -lgcc
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/pipe_client.c VERBATIM)
            add_custom_target(pipe_fixture ALL DEPENDS ${PIPE_CLIENT})
            add_test(NAME native_pipes COMMAND raven --run-process --execution=native --timeout-ms=30000 ${PIPE_CLIENT})
            set_tests_properties(native_pipes PROPERTIES TIMEOUT 40 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            # Host services: known folders, the computer name, adapters, data protection, security checks and job objects.
            set(PLATFORM_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/platform-client.exe)
            add_custom_command(OUTPUT ${PLATFORM_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1df000000,--no-insert-timestamp
                    -o ${PLATFORM_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/platform_client.c
                    -lkernel32 -lshell32 -liphlpapi -ladvapi32 -lcrypt32 -lole32 -luuid -lws2_32 -lwinmm -lntdll -lgcc
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/platform_client.c VERBATIM)
            add_custom_target(platform_fixture ALL DEPENDS ${PLATFORM_CLIENT})
            add_test(NAME native_platform_services COMMAND raven --run-process --execution=native --timeout-ms=30000 ${PLATFORM_CLIENT})
            set_tests_properties(native_platform_services PROPERTIES TIMEOUT 40 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            set(ETW_CLIENTS)
            set(PROCESS_ENUM_CLIENTS)
            set(WORKSTATION_CLIENTS)
            set(INITIALIZE_SPY_CLIENTS)
            foreach(width 64 32)
                if(width EQUAL 64)
                    set(etw_compiler ${RAVEN_MINGW64})
                    set(etw_entry raven_entry)
                else()
                    set(etw_compiler ${RAVEN_MINGW32})
                    set(etw_entry _raven_entry)
                endif()
                if(etw_compiler)
                    set(etw_client ${CMAKE_CURRENT_BINARY_DIR}/etw-controller${width}.exe)
                    add_custom_command(OUTPUT ${etw_client}
                        COMMAND ${etw_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -mno-stack-arg-probe
                            -Wl,--entry,${etw_entry},--image-base,0x1e400000,--no-insert-timestamp
                            -o ${etw_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/etw_controller_client.c -lkernel32 -ladvapi32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/etw_controller_client.c VERBATIM)
                    list(APPEND ETW_CLIENTS ${etw_client})
                    add_test(NAME native_etw_controller_x${width} COMMAND raven --run-process --execution=native ${etw_client})
                    set_tests_properties(native_etw_controller_x${width} PROPERTIES TIMEOUT 20 ENVIRONMENT RAVEN_PARALLEL=1
                        PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(enum_client ${CMAKE_CURRENT_BINARY_DIR}/process-enum${width}.exe)
                    add_custom_command(OUTPUT ${enum_client}
                        COMMAND ${etw_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -mno-stack-arg-probe
                            -Wl,--entry,${etw_entry},--image-base,0x1e500000,--no-insert-timestamp
                            -o ${enum_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/process_enum_client.c -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/process_enum_client.c VERBATIM)
                    list(APPEND PROCESS_ENUM_CLIENTS ${enum_client})
                    add_test(NAME native_process_enumeration_x${width} COMMAND raven --run-process --execution=native ${enum_client})
                    set_tests_properties(native_process_enumeration_x${width} PROPERTIES TIMEOUT 20 ENVIRONMENT RAVEN_PARALLEL=1
                        PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # The workstation information installers read through netapi32.
                    set(workstation_client ${CMAKE_CURRENT_BINARY_DIR}/workstation-client${width}.exe)
                    add_custom_command(OUTPUT ${workstation_client}
                        COMMAND ${etw_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -mno-stack-arg-probe
                            -Wl,--entry,${etw_entry},--image-base,0x1e600000,--no-insert-timestamp
                            -o ${workstation_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/workstation_client.c -lkernel32 -lnetapi32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/workstation_client.c VERBATIM)
                    list(APPEND WORKSTATION_CLIENTS ${workstation_client})
                    add_test(NAME native_workstation_info_x${width} COMMAND raven --run-process --execution=native ${workstation_client})
                    set_tests_properties(native_workstation_info_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # The spies programs register to hear of each COM initialization on their threads.
                    set(initialize_spy_client ${CMAKE_CURRENT_BINARY_DIR}/initialize-spy${width}.exe)
                    add_custom_command(OUTPUT ${initialize_spy_client}
                        COMMAND ${etw_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -mno-stack-arg-probe
                            -Wl,--entry,${etw_entry},--image-base,0x1e700000,--no-insert-timestamp
                            -o ${initialize_spy_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/initialize_spy_client.c -lole32 -luuid -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/initialize_spy_client.c VERBATIM)
                    list(APPEND INITIALIZE_SPY_CLIENTS ${initialize_spy_client})
                    add_test(NAME native_initialize_spy_x${width} COMMAND raven --run-process --execution=native ${initialize_spy_client})
                    set_tests_properties(native_initialize_spy_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # Values written to Unicode and ANSI profiles, as installers' page files are.
                    set(profile_client ${CMAKE_CURRENT_BINARY_DIR}/profile-client${width}.exe)
                    add_custom_command(OUTPUT ${profile_client}
                        COMMAND ${etw_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -mno-stack-arg-probe
                            -Wl,--entry,${etw_entry},--image-base,0x1ea00000,--no-insert-timestamp
                            -o ${profile_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/profile_client.c -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/profile_client.c VERBATIM)
                    list(APPEND PROFILE_CLIENTS ${profile_client})
                    add_test(NAME native_profile_encoding_x${width} COMMAND raven --run-process --execution=native ${profile_client})
                    set_tests_properties(native_profile_encoding_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                endif()
            endforeach()
            add_custom_target(etw_controller_fixtures ALL DEPENDS ${ETW_CLIENTS})
            add_custom_target(process_enum_fixtures ALL DEPENDS ${PROCESS_ENUM_CLIENTS})
            add_custom_target(workstation_fixtures ALL DEPENDS ${WORKSTATION_CLIENTS})
            add_custom_target(initialize_spy_fixtures ALL DEPENDS ${INITIALIZE_SPY_CLIENTS})
            add_custom_target(profile_fixtures ALL DEPENDS ${PROFILE_CLIENTS})
            set(SOCKET_MESSAGE_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/socket-message-client.exe)
            add_custom_command(OUTPUT ${SOCKET_MESSAGE_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--no-insert-timestamp -o ${SOCKET_MESSAGE_CLIENT}
                    ${PROJECT_SOURCE_DIR}/testdata/native_loader/socket_message_client.c -lkernel32 -lws2_32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/socket_message_client.c VERBATIM)
            add_custom_target(socket_message_fixture ALL DEPENDS ${SOCKET_MESSAGE_CLIENT})
            add_test(NAME native_socket_messages_x64 COMMAND raven --run-process --execution=native ${SOCKET_MESSAGE_CLIENT})
            set_tests_properties(native_socket_messages_x64 PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            # WinHTTP against a server of the test's own, internationalized domain names, and the task allocator as an IMalloc.
            if(OPENSSL_FOUND)
                set(WINHTTP_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/winhttp-client.exe)
                add_custom_command(OUTPUT ${WINHTTP_CLIENT}
                    COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                        -Wl,--entry,raven_entry,--no-insert-timestamp -o ${WINHTTP_CLIENT}
                        ${PROJECT_SOURCE_DIR}/testdata/native_loader/winhttp_client.c -lwinhttp -lnormaliz -lole32 -luuid -lws2_32 -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/winhttp_client.c VERBATIM)
                add_custom_target(winhttp_fixture ALL DEPENDS ${WINHTTP_CLIENT})
                add_test(NAME native_winhttp_x64 COMMAND raven --run-process --execution=native ${WINHTTP_CLIENT})
                set_tests_properties(native_winhttp_x64 PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            endif()
            find_program(RAVEN_OPENSSL_TOOL openssl)
            if(OPENSSL_FOUND AND RAVEN_OPENSSL_TOOL AND Python3_EXECUTABLE)
                set(SCHANNEL_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/schannel-client.exe)
                add_custom_command(OUTPUT ${SCHANNEL_CLIENT}
                    COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                        -Wl,--entry,raven_entry,--no-insert-timestamp -o ${SCHANNEL_CLIENT}
                        ${PROJECT_SOURCE_DIR}/testdata/native_loader/schannel_client.c -lkernel32 -lws2_32 -lsecur32 -lcrypt32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/schannel_client.c VERBATIM)
                add_custom_target(schannel_fixture ALL DEPENDS ${SCHANNEL_CLIENT})
                add_test(NAME native_schannel_x64 COMMAND ${Python3_EXECUTABLE}
                    ${PROJECT_SOURCE_DIR}/scripts/native-schannel.py $<TARGET_FILE:raven> ${SCHANNEL_CLIENT} ${CMAKE_CURRENT_BINARY_DIR})
                set_tests_properties(native_schannel_x64 PROPERTIES TIMEOUT 60)
            endif()
            find_program(RAVEN_MINGW32 i686-w64-mingw32-gcc)
            # Windows authentication between two programs of the machine, through the Negotiate package, at both widths.
            if(OPENSSL_FOUND)
                foreach(width 64 32)
                    set(ntlm_client ${CMAKE_CURRENT_BINARY_DIR}/ntlm-client${width}.exe)
                    if(width EQUAL 64)
                        set(ntlm_compiler ${RAVEN_MINGW64})
                        set(ntlm_entry raven_entry)
                    else()
                        set(ntlm_compiler ${RAVEN_MINGW32})
                        set(ntlm_entry _raven_entry)
                    endif()
                    if(ntlm_compiler)
                        add_custom_command(OUTPUT ${ntlm_client}
                            COMMAND ${ntlm_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${ntlm_entry},--no-insert-timestamp
                                -o ${ntlm_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/ntlm_client.c -lsecur32 -ladvapi32 -lkernel32
                            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/ntlm_client.c VERBATIM)
                        add_custom_target(ntlm_fixture${width} ALL DEPENDS ${ntlm_client})
                        add_test(NAME native_ntlm_x${width} COMMAND raven --run-process --execution=native ${ntlm_client})
                        set_tests_properties(native_ntlm_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    endif()
                endforeach()
            endif()
            # The structures crypt32 hands back for a signed message, read through wincrypt.h at both widths: openssl signs a message with a
            # certificate of known serial number and extensions, and the client finds every field where Windows keeps it.
            if(OPENSSL_FOUND AND RAVEN_OPENSSL_TOOL)
                set(signer_layout_folder ${CMAKE_CURRENT_BINARY_DIR}/signer-layout)
                file(MAKE_DIRECTORY ${signer_layout_folder})
                add_custom_command(OUTPUT ${signer_layout_folder}/signed-message.der
                    COMMAND ${RAVEN_OPENSSL_TOOL} req -x509 -newkey rsa:2048 -nodes -sha256 -days 3650 -subj /CN=Raven
                        -set_serial 0x0102030405060708090a0b0c0d0e0f10 -addext basicConstraints=critical,CA:FALSE -keyout signer-key.pem -out signer.pem
                    COMMAND ${RAVEN_OPENSSL_TOOL} smime -sign -binary -nodetach -md sha256 -signer signer.pem -inkey signer-key.pem
                        -in ${PROJECT_SOURCE_DIR}/testdata/native_loader/signer_layout_client.c -outform DER -out signed-message.der
                    WORKING_DIRECTORY ${signer_layout_folder} VERBATIM)
                # One target owns the message, so the two widths never sign it at once with each other's key.
                add_custom_target(signer_layout_message DEPENDS ${signer_layout_folder}/signed-message.der)
                foreach(width 64 32)
                    if(width EQUAL 64)
                        set(signer_layout_compiler ${RAVEN_MINGW64})
                        set(signer_layout_entry raven_entry)
                    else()
                        set(signer_layout_compiler ${RAVEN_MINGW32})
                        set(signer_layout_entry _raven_entry)
                    endif()
                    if(signer_layout_compiler)
                        set(signer_layout_client ${signer_layout_folder}/signer-layout${width}.exe)
                        add_custom_command(OUTPUT ${signer_layout_client}
                            COMMAND ${signer_layout_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${signer_layout_entry},--no-insert-timestamp
                                -o ${signer_layout_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/signer_layout_client.c -lcrypt32 -lkernel32 -lgcc
                            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/signer_layout_client.c VERBATIM)
                        add_custom_target(signer_layout_fixture${width} ALL DEPENDS ${signer_layout_client})
                        add_dependencies(signer_layout_fixture${width} signer_layout_message)
                        add_test(NAME native_signer_layout_x${width} COMMAND raven --run-process --execution=native ${signer_layout_client})
                        set_tests_properties(native_signer_layout_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                            ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/signer-layout-prefix${width}")
                    endif()
                endforeach()
            endif()
            set(REMOTE_PROCESS_CLIENTS)
            set(SHARED_WAIT_CLIENTS)
            set(PREFIX_SETUP_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/prefix-setup-client.exe)
            add_custom_command(OUTPUT ${PREFIX_SETUP_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--no-insert-timestamp -o ${PREFIX_SETUP_CLIENT}
                    ${PROJECT_SOURCE_DIR}/testdata/native_loader/prefix_setup_client.c -lkernel32 -ladvapi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/prefix_setup_client.c VERBATIM)
            add_custom_target(prefix_setup_fixture ALL DEPENDS ${PREFIX_SETUP_CLIENT})
            if(Python3_EXECUTABLE)
                add_test(NAME native_prefix_setup_children COMMAND ${Python3_EXECUTABLE}
                    ${PROJECT_SOURCE_DIR}/scripts/native-prefix-setup.py $<TARGET_FILE:raven> ${PREFIX_SETUP_CLIENT} ${CMAKE_CURRENT_BINARY_DIR})
                set_tests_properties(native_prefix_setup_children PROPERTIES TIMEOUT 60)
                add_test(NAME native_prefix_setup_children_parallel COMMAND ${Python3_EXECUTABLE}
                    ${PROJECT_SOURCE_DIR}/scripts/native-prefix-setup.py $<TARGET_FILE:raven> ${PREFIX_SETUP_CLIENT} ${CMAKE_CURRENT_BINARY_DIR})
                set_tests_properties(native_prefix_setup_children_parallel PROPERTIES TIMEOUT 60 ENVIRONMENT RAVEN_PARALLEL=1)
            endif()
            set(TOKEN_CLIENTS)
            set(STATUS_ERROR_CLIENTS)
            set(EVENT_CLIENTS)
            set(OPTIONAL_CALLS_CLIENTS)
            set(PEER_PROCESS_CLIENTS)
            set(RAW_DEVICE_CLIENTS)
            set(DIRECTORY_CLIENTS)
            set(SET_INFORMATION_CLIENTS)
            foreach(width 64 32)
                if(width EQUAL 64)
                    set(remote_compiler ${RAVEN_MINGW64})
                    set(remote_entry raven_entry)
                    set(remote_base 0x1e8000000)
                    set(token_base 0x1e9000000)
                else()
                    set(remote_compiler ${RAVEN_MINGW32})
                    set(remote_entry _raven_entry)
                    set(remote_base 0x1e800000)
                    set(token_base 0x1e900000)
                endif()
                if(remote_compiler)
                    set(dll_directory_client ${CMAKE_CURRENT_BINARY_DIR}/dll-directory${width}.exe)
                    add_custom_command(OUTPUT ${dll_directory_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${remote_entry},--no-insert-timestamp
                            -o ${dll_directory_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/dll_directory_client.c -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/dll_directory_client.c VERBATIM)
                    add_custom_target(dll_directory_fixture_x${width} ALL DEPENDS ${dll_directory_client})
                    add_test(NAME native_dll_directory_x${width} COMMAND raven --run-process --execution=native ${dll_directory_client})
                    set_tests_properties(native_dll_directory_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/dll-directory-prefix${width})
                    set(shared_wait_client ${CMAKE_CURRENT_BINARY_DIR}/shared-wait${width}.exe)
                    add_custom_command(OUTPUT ${shared_wait_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${remote_entry},--image-base,${remote_base},--no-insert-timestamp
                            -o ${shared_wait_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/shared_wait_client.c -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/shared_wait_client.c VERBATIM)
                    list(APPEND SHARED_WAIT_CLIENTS ${shared_wait_client})
                    add_test(NAME native_shared_infinite_wait_x${width} COMMAND raven --run-process --execution=native --timeout-ms=15000 ${shared_wait_client})
                    set_tests_properties(native_shared_infinite_wait_x${width} PROPERTIES TIMEOUT 25
                        ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/shared-wait-prefix${width};RAVEN_PARALLEL=1"
                        PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    if(Python3_Interpreter_FOUND)
                        add_test(NAME native_shared_wait_guards_x${width} COMMAND ${Python3_EXECUTABLE}
                            ${PROJECT_SOURCE_DIR}/scripts/native-wait-guards.py $<TARGET_FILE:raven> ${shared_wait_client})
                        set_tests_properties(native_shared_wait_guards_x${width} PROPERTIES TIMEOUT 30
                            ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/shared-wait-prefix${width};RAVEN_PARALLEL=1")
                    endif()
                    set(color_directory_client ${CMAKE_CURRENT_BINARY_DIR}/color-directory${width}.exe)
                    add_custom_command(OUTPUT ${color_directory_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${remote_entry},--no-insert-timestamp
                            -o ${color_directory_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/color_directory_client.c -lmscms -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/color_directory_client.c VERBATIM)
                    add_custom_target(color_directory_fixture_x${width} ALL DEPENDS ${color_directory_client})
                    add_test(NAME native_color_directory_x${width} COMMAND raven --run-process --execution=native ${color_directory_client})
                    set_tests_properties(native_color_directory_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/color-directory-prefix${width})
                    set(remote_client ${CMAKE_CURRENT_BINARY_DIR}/remote-process${width}.exe)
                    add_custom_command(OUTPUT ${remote_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${remote_entry},--image-base,${remote_base},--no-insert-timestamp
                            -o ${remote_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/remote_process_client.c -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/remote_process_client.c VERBATIM)
                    list(APPEND REMOTE_PROCESS_CLIENTS ${remote_client})
                    add_test(NAME native_remote_process_x${width} COMMAND raven --run-process --execution=native --timeout-ms=45000 ${remote_client})
                    set_tests_properties(native_remote_process_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/remote-process-prefix${width};RAVEN_PARALLEL=1")
                    # The ANSI forms of the shell's path and string functions, made from the wide ones.
                    set(shlwapi_ansi_client ${CMAKE_CURRENT_BINARY_DIR}/shlwapi-ansi${width}.exe)
                    add_custom_command(OUTPUT ${shlwapi_ansi_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${remote_entry},--no-insert-timestamp
                            -o ${shlwapi_ansi_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/shlwapi_ansi_client.c -lshlwapi -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/shlwapi_ansi_client.c VERBATIM)
                    add_custom_target(shlwapi_ansi_fixture${width} ALL DEPENDS ${shlwapi_ansi_client})
                    add_test(NAME native_shlwapi_ansi_x${width} COMMAND raven --run-process --execution=native ${shlwapi_ansi_client})
                    set_tests_properties(native_shlwapi_ansi_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/shlwapi-ansi-prefix${width}")
                    set(text_placement_client ${CMAKE_CURRENT_BINARY_DIR}/text-placement${width}.exe)
                    add_custom_command(OUTPUT ${text_placement_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${remote_entry},--no-insert-timestamp
                            -o ${text_placement_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/text_placement_client.c -lusp10 -lgdi32 -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/text_placement_client.c VERBATIM)
                    add_custom_target(text_placement_fixture_x${width} ALL DEPENDS ${text_placement_client})
                    add_test(NAME native_text_placement_x${width} COMMAND raven --run-process --execution=native ${text_placement_client})
                    set_tests_properties(native_text_placement_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/text-placement-prefix${width})
                    set(token_client ${CMAKE_CURRENT_BINARY_DIR}/token${width}.exe)
                    add_custom_command(OUTPUT ${token_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${remote_entry},--image-base,${token_base},--no-insert-timestamp
                            -o ${token_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/token_client.c -ladvapi32 -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/token_client.c VERBATIM)
                    list(APPEND TOKEN_CLIENTS ${token_client})
                    add_test(NAME native_process_token_x${width} COMMAND raven --run-process --execution=native --timeout-ms=45000 ${token_client})
                    set_tests_properties(native_process_token_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/token-prefix${width})
                    set(reverse_search_client ${CMAKE_CURRENT_BINARY_DIR}/reverse-search${width}.exe)
                    add_custom_command(OUTPUT ${reverse_search_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${remote_entry},--no-insert-timestamp
                            -o ${reverse_search_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/reverse_search_client.c -lshlwapi -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/reverse_search_client.c VERBATIM)
                    add_custom_target(reverse_search_fixture_x${width} ALL DEPENDS ${reverse_search_client})
                    add_test(NAME native_reverse_search_x${width} COMMAND raven --run-process --execution=native ${reverse_search_client})
                    set_tests_properties(native_reverse_search_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/reverse-search-prefix${width})
                    set(status_error_client ${CMAKE_CURRENT_BINARY_DIR}/status-error${width}.exe)
                    add_custom_command(OUTPUT ${status_error_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${remote_entry},--no-insert-timestamp
                            -o ${status_error_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/status_error_client.c -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/status_error_client.c VERBATIM)
                    list(APPEND STATUS_ERROR_CLIENTS ${status_error_client})
                    add_test(NAME native_status_error_x${width} COMMAND raven --run-process --execution=native ${status_error_client})
                    set_tests_properties(native_status_error_x${width} PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/status-error-prefix${width})
                    set(random_region_client ${CMAKE_CURRENT_BINARY_DIR}/random-region${width}.exe)
                    add_custom_command(OUTPUT ${random_region_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${remote_entry},--no-insert-timestamp
                            -o ${random_region_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/random_region_client.c -lgdi32 -luser32 -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/random_region_client.c VERBATIM)
                    add_custom_target(random_region_fixture_x${width} ALL DEPENDS ${random_region_client})
                    add_test(NAME native_random_region_x${width} COMMAND raven --run-process --execution=native ${random_region_client})
                    set_tests_properties(native_random_region_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/random-region-prefix${width})
                    set(event_client ${CMAKE_CURRENT_BINARY_DIR}/event${width}.exe)
                    add_custom_command(OUTPUT ${event_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${remote_entry},--no-insert-timestamp
                            -o ${event_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/process_event_client.c -ladvapi32 -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/process_event_client.c VERBATIM)
                    list(APPEND EVENT_CLIENTS ${event_client})
                    add_test(NAME native_process_event_x${width} COMMAND raven --run-process --execution=native --timeout-ms=45000 ${event_client})
                    set_tests_properties(native_process_event_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/event-prefix${width})
                    # The name a named event, mutex or semaphore has in the object manager, which NtQueryObject gives back.
                    set(named_object_client ${CMAKE_CURRENT_BINARY_DIR}/named-object${width}.exe)
                    add_custom_command(OUTPUT ${named_object_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${remote_entry},--no-insert-timestamp
                            -o ${named_object_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/named_object_name_client.c -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/named_object_name_client.c VERBATIM)
                    add_custom_target(named_object_fixture_x${width} ALL DEPENDS ${named_object_client})
                    add_test(NAME native_named_object_name_x${width} COMMAND raven --run-process --execution=native ${named_object_client})
                    set_tests_properties(native_named_object_name_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/named-object-prefix${width})
                    # DuplicateHandle into and out of a process that is neither the caller's child nor its parent.
                    set(ancestor_handle_client ${CMAKE_CURRENT_BINARY_DIR}/ancestor-handle${width}.exe)
                    add_custom_command(OUTPUT ${ancestor_handle_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${remote_entry},--no-insert-timestamp
                            -o ${ancestor_handle_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/ancestor_handle_client.c -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/ancestor_handle_client.c VERBATIM)
                    add_custom_target(ancestor_handle_fixture${width} ALL DEPENDS ${ancestor_handle_client})
                    add_test(NAME native_ancestor_handle_x${width} COMMAND raven --run-process --execution=native --timeout-ms=45000 ${ancestor_handle_client})
                    set_tests_properties(native_ancestor_handle_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/ancestor-handle-prefix${width})
                    # WSAAsyncSelect: network events posted to a window, as Qt's socket notifiers wait for them.
                    set(socket_window_client ${CMAKE_CURRENT_BINARY_DIR}/socket-window${width}.exe)
                    add_custom_command(OUTPUT ${socket_window_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${remote_entry},--no-insert-timestamp
                            -o ${socket_window_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/socket_window_client.c -lws2_32 -luser32 -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/socket_window_client.c VERBATIM)
                    add_custom_target(socket_window_fixture${width} ALL DEPENDS ${socket_window_client})
                    add_test(NAME native_socket_window_x${width} COMMAND raven --run-process --execution=native --timeout-ms=45000 ${socket_window_client})
                    set_tests_properties(native_socket_window_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/socket-window-prefix${width})
                    set(time_adjustment_client ${CMAKE_CURRENT_BINARY_DIR}/time-adjustment${width}.exe)
                    add_custom_command(OUTPUT ${time_adjustment_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${remote_entry},--no-insert-timestamp
                            -o ${time_adjustment_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/time_adjustment_client.c -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/time_adjustment_client.c VERBATIM)
                    add_custom_target(time_adjustment_fixture_x${width} ALL DEPENDS ${time_adjustment_client})
                    add_test(NAME native_time_adjustment_x${width} COMMAND raven --run-process --execution=native ${time_adjustment_client})
                    set_tests_properties(native_time_adjustment_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/time-adjustment-prefix${width})
                    set(optional_calls_client ${CMAKE_CURRENT_BINARY_DIR}/optional-calls${width}.exe)
                    add_custom_command(OUTPUT ${optional_calls_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${remote_entry},--no-insert-timestamp
                            -o ${optional_calls_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/optional_calls_client.c -ladvapi32 -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/optional_calls_client.c VERBATIM)
                    list(APPEND OPTIONAL_CALLS_CLIENTS ${optional_calls_client})
                    add_test(NAME native_optional_calls_x${width} COMMAND raven --run-process --execution=native ${optional_calls_client})
                    set_tests_properties(native_optional_calls_x${width} PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/optional-calls-prefix${width})
                    if(width EQUAL 64)
                        add_test(NAME native_optional_calls_parallel_x64 COMMAND raven --run-process --execution=native ${optional_calls_client})
                        set_tests_properties(native_optional_calls_parallel_x64 PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                            ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/optional-calls-parallel-prefix;RAVEN_PARALLEL=1")
                    endif()
                    set(gui_thread_info_client ${CMAKE_CURRENT_BINARY_DIR}/gui-thread-info${width}.exe)
                    add_custom_command(OUTPUT ${gui_thread_info_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${remote_entry},--no-insert-timestamp
                            -o ${gui_thread_info_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/gui_thread_info_client.c -luser32 -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/gui_thread_info_client.c VERBATIM)
                    add_custom_target(gui_thread_info_fixture_x${width} ALL DEPENDS ${gui_thread_info_client})
                    add_test(NAME native_gui_thread_info_x${width} COMMAND raven --run-process --execution=native ${gui_thread_info_client})
                    set_tests_properties(native_gui_thread_info_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/gui-thread-info-prefix${width})
                    set(peer_client ${CMAKE_CURRENT_BINARY_DIR}/peer-process${width}.exe)
                    add_custom_command(OUTPUT ${peer_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${remote_entry},--no-insert-timestamp
                            -o ${peer_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/peer_process_client.c -ladvapi32 -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/peer_process_client.c VERBATIM)
                    list(APPEND PEER_PROCESS_CLIENTS ${peer_client})
                    set(monitor_scale_client ${CMAKE_CURRENT_BINARY_DIR}/monitor-scale${width}.exe)
                    add_custom_command(OUTPUT ${monitor_scale_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${remote_entry},--no-insert-timestamp
                            -o ${monitor_scale_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/monitor_scale_client.c -lshcore -luser32 -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/monitor_scale_client.c VERBATIM)
                    add_custom_target(monitor_scale_fixture_x${width} ALL DEPENDS ${monitor_scale_client})
                    add_test(NAME native_monitor_scale_x${width} COMMAND raven --run-process --execution=native ${monitor_scale_client})
                    set_tests_properties(native_monitor_scale_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/monitor-scale-prefix${width})
                    set(raw_client ${CMAKE_CURRENT_BINARY_DIR}/raw-device${width}.exe)
                    add_custom_command(OUTPUT ${raw_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${remote_entry},--no-insert-timestamp
                            -o ${raw_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/raw_device_client.c -luser32 -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/raw_device_client.c VERBATIM)
                    list(APPEND RAW_DEVICE_CLIENTS ${raw_client})
                    set(validate_region_client ${CMAKE_CURRENT_BINARY_DIR}/validate-region${width}.exe)
                    add_custom_command(OUTPUT ${validate_region_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${remote_entry},--no-insert-timestamp
                            -o ${validate_region_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/validate_region_client.c -lgdi32 -luser32 -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/validate_region_client.c VERBATIM)
                    add_custom_target(validate_region_fixture_x${width} ALL DEPENDS ${validate_region_client})
                    add_test(NAME native_validate_region_x${width} COMMAND raven --run-process --execution=native ${validate_region_client})
                    set_tests_properties(native_validate_region_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/validate-region-prefix${width})
                    set(directory_client ${CMAKE_CURRENT_BINARY_DIR}/directory${width}.exe)
                    add_custom_command(OUTPUT ${directory_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${remote_entry},--no-insert-timestamp
                            -o ${directory_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/directory_client.c -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/directory_client.c VERBATIM)
                    list(APPEND DIRECTORY_CLIENTS ${directory_client})
                    add_test(NAME native_directory_x${width} COMMAND raven --run-process --execution=native ${directory_client})
                    set_tests_properties(native_directory_x${width} PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/directory-prefix${width})
                    set(ole_run_client ${CMAKE_CURRENT_BINARY_DIR}/ole-run${width}.exe)
                    add_custom_command(OUTPUT ${ole_run_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${remote_entry},--no-insert-timestamp
                            -o ${ole_run_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/ole_run_client.c -lole32 -luuid -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/ole_run_client.c VERBATIM)
                    add_custom_target(ole_run_fixture_x${width} ALL DEPENDS ${ole_run_client})
                    add_test(NAME native_ole_run_x${width} COMMAND raven --run-process --execution=native ${ole_run_client})
                    set_tests_properties(native_ole_run_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/ole-run-prefix${width})
                    set(set_information_client ${CMAKE_CURRENT_BINARY_DIR}/set-information${width}.exe)
                    add_custom_command(OUTPUT ${set_information_client}
                        COMMAND ${remote_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${remote_entry},--no-insert-timestamp
                            -o ${set_information_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/set_information_client.c -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/set_information_client.c VERBATIM)
                    list(APPEND SET_INFORMATION_CLIENTS ${set_information_client})
                    add_test(NAME native_set_information_x${width} COMMAND raven --run-process --execution=native ${set_information_client})
                    set_tests_properties(native_set_information_x${width} PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/set-information-prefix${width})
                    add_test(NAME native_raw_device_x${width} COMMAND raven --run-process --execution=native ${raw_client})
                    set_tests_properties(native_raw_device_x${width} PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    add_test(NAME native_peer_process_x${width} COMMAND raven --run-process --execution=native --timeout-ms=45000 ${peer_client})
                    set_tests_properties(native_peer_process_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/peer-process-prefix${width})
                endif()
            endforeach()
            add_custom_target(remote_process_fixtures ALL DEPENDS ${REMOTE_PROCESS_CLIENTS})
            add_custom_target(shared_wait_fixtures ALL DEPENDS ${SHARED_WAIT_CLIENTS})
            add_custom_target(token_fixtures ALL DEPENDS ${TOKEN_CLIENTS})
            add_custom_target(status_error_fixtures ALL DEPENDS ${STATUS_ERROR_CLIENTS})
            add_custom_target(event_fixtures ALL DEPENDS ${EVENT_CLIENTS})
            add_custom_target(optional_calls_fixtures ALL DEPENDS ${OPTIONAL_CALLS_CLIENTS})
            add_custom_target(peer_process_fixtures ALL DEPENDS ${PEER_PROCESS_CLIENTS})
            add_custom_target(raw_device_fixtures ALL DEPENDS ${RAW_DEVICE_CLIENTS})
            add_custom_target(directory_fixtures ALL DEPENDS ${DIRECTORY_CLIENTS})
            add_custom_target(set_information_fixtures ALL DEPENDS ${SET_INFORMATION_CLIENTS})
            set(UCRT_IO_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/ucrt-io.exe)
            add_custom_command(OUTPUT ${UCRT_IO_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1dc000000,--no-insert-timestamp
                    -o ${UCRT_IO_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/ucrt_io_client.c -lucrtbase -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/ucrt_io_client.c VERBATIM)
            add_custom_target(ucrt_io_fixture ALL DEPENDS ${UCRT_IO_CLIENT})
            # The C runtime entry points Visual C++ 2019 and 2022 programs and their libraries import, resolved and called by name.
            set(UCRT_VC2022_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/ucrt-vc2022.exe)
            add_custom_command(OUTPUT ${UCRT_VC2022_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--no-insert-timestamp
                    -o ${UCRT_VC2022_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/ucrt_vc2022_client.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/ucrt_vc2022_client.c VERBATIM)
            add_custom_target(ucrt_vc2022_fixture ALL DEPENDS ${UCRT_VC2022_CLIENT})
            # Every name of api-ms-win-crt-time-l1-1-0.dll, the 32-bit time forms among them, resolved and called through the API set.
            set(UCRT_TIME_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/ucrt-time.exe)
            add_custom_command(OUTPUT ${UCRT_TIME_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--no-insert-timestamp
                    -o ${UCRT_TIME_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/ucrt_time_client.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/ucrt_time_client.c VERBATIM)
            add_custom_target(ucrt_time_fixture ALL DEPENDS ${UCRT_TIME_CLIENT})
            # The msvcrt entry points libraries built by MinGW-w64 import, as VLC's plugins do, resolved and called by name.
            set(MSVCRT_MINGW_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/msvcrt-mingw.exe)
            add_custom_command(OUTPUT ${MSVCRT_MINGW_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--no-insert-timestamp
                    -o ${MSVCRT_MINGW_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/msvcrt_mingw_client.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/msvcrt_mingw_client.c VERBATIM)
            add_custom_target(msvcrt_mingw_fixture ALL DEPENDS ${MSVCRT_MINGW_CLIENT})
            # A library loaded by its path is found again by that path, by GetModuleHandleW and by GetModuleHandleExW pinning it.
            set(MODULE_PATH_LIBRARY ${CMAKE_CURRENT_BINARY_DIR}/module-path-library.dll)
            add_custom_command(OUTPUT ${MODULE_PATH_LIBRARY}
                COMMAND ${RAVEN_MINGW64} -shared -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_library_entry,--image-base,0x1ea600000,--no-insert-timestamp
                    -o ${MODULE_PATH_LIBRARY} ${PROJECT_SOURCE_DIR}/testdata/native_loader/module_path_library.c
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/module_path_library.c VERBATIM)
            set(MODULE_HANDLE_PATH_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/module-handle-path.exe)
            add_custom_command(OUTPUT ${MODULE_HANDLE_PATH_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1ea700000,--no-insert-timestamp
                    -o ${MODULE_HANDLE_PATH_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/module_handle_path_client.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/module_handle_path_client.c VERBATIM)
            add_custom_target(module_handle_path_fixture ALL DEPENDS ${MODULE_HANDLE_PATH_CLIENT} ${MODULE_PATH_LIBRARY})
            add_test(NAME native_module_handle_path COMMAND raven --run-process --execution=native ${MODULE_HANDLE_PATH_CLIENT})
            set_tests_properties(native_module_handle_path PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/module-handle-path-prefix")
            # A library imported by a path relative to the program's folder, Sub/Folder.dll, and one loaded by such a path later.
            set(FOLDER_IMPORT_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/folder-import)
            add_custom_command(OUTPUT ${FOLDER_IMPORT_FIXTURES}/client.exe ${FOLDER_IMPORT_FIXTURES}/sub/folder.dll ${FOLDER_IMPORT_FIXTURES}/sub/later.dll
                COMMAND ${CMAKE_COMMAND} -E make_directory ${FOLDER_IMPORT_FIXTURES}/sub
                COMMAND ${RAVEN_MINGW64} -shared -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_library_entry,--image-base,0x1f4100000,--no-insert-timestamp
                    -o ${FOLDER_IMPORT_FIXTURES}/sub/folder.dll ${PROJECT_SOURCE_DIR}/testdata/native_loader/folder_import_library.c
                COMMAND ${RAVEN_MINGW64} -shared -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_library_entry,--image-base,0x1f4300000,--no-insert-timestamp
                    -o ${FOLDER_IMPORT_FIXTURES}/sub/later.dll ${PROJECT_SOURCE_DIR}/testdata/native_loader/folder_import_library.c
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1f4200000,--no-insert-timestamp
                    -o ${FOLDER_IMPORT_FIXTURES}/client.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/folder_import_client.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/folder_import_library.c
                    ${PROJECT_SOURCE_DIR}/testdata/native_loader/folder_import_client.c VERBATIM)
            add_custom_target(folder_import_fixture ALL DEPENDS ${FOLDER_IMPORT_FIXTURES}/client.exe)
            add_test(NAME native_folder_import COMMAND raven --run-process --execution=native ${FOLDER_IMPORT_FIXTURES}/client.exe)
            set_tests_properties(native_folder_import PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/folder-import-prefix")
            # A library loaded after the program started that imports from ntdll.dll what the program does not, as clr.dll does.
            set(LATE_NTDLL_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/late-ntdll)
            add_custom_command(OUTPUT ${LATE_NTDLL_FIXTURES}/client.exe ${LATE_NTDLL_FIXTURES}/late-ntdll.dll
                COMMAND ${CMAKE_COMMAND} -E make_directory ${LATE_NTDLL_FIXTURES}
                COMMAND ${RAVEN_MINGW64} -shared -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_library_entry,--image-base,0x1f4500000,--no-insert-timestamp
                    -o ${LATE_NTDLL_FIXTURES}/late-ntdll.dll ${PROJECT_SOURCE_DIR}/testdata/native_loader/late_ntdll_library.c -lntdll
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1f4600000,--no-insert-timestamp
                    -o ${LATE_NTDLL_FIXTURES}/client.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/late_ntdll_client.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/late_ntdll_library.c
                    ${PROJECT_SOURCE_DIR}/testdata/native_loader/late_ntdll_client.c VERBATIM)
            add_custom_target(late_ntdll_fixture ALL DEPENDS ${LATE_NTDLL_FIXTURES}/client.exe)
            add_test(NAME native_late_ntdll COMMAND raven --run-process --execution=native ${LATE_NTDLL_FIXTURES}/client.exe)
            set_tests_properties(native_late_ntdll PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/late-ntdll-prefix")
            # Balloons of a tray icon shown as notifications of the Linux desktop, through a gdbus that records its calls.
            set(NOTIFICATION_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/notification.exe)
            add_custom_command(OUTPUT ${NOTIFICATION_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1f4400000,--no-insert-timestamp
                    -o ${NOTIFICATION_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/notification_client.c -lshell32 -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/notification_client.c VERBATIM)
            add_custom_target(notification_fixture ALL DEPENDS ${NOTIFICATION_CLIENT})
            add_test(NAME native_notification COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-notification.py
                $<TARGET_FILE:raven> ${NOTIFICATION_CLIENT} ${CMAKE_CURRENT_BINARY_DIR}/notification-work)
            set_tests_properties(native_notification PROPERTIES TIMEOUT 90)
            # A directory listed through GetFileInformationByHandleEx, entry by entry, then ERROR_NO_MORE_FILES; a restarting class starts over.
            set(DIRECTORY_BY_HANDLE_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/directory-by-handle.exe)
            add_custom_command(OUTPUT ${DIRECTORY_BY_HANDLE_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1ea100000,--no-insert-timestamp
                    -o ${DIRECTORY_BY_HANDLE_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/directory_by_handle_client.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/directory_by_handle_client.c VERBATIM)
            add_custom_target(directory_by_handle_fixture ALL DEPENDS ${DIRECTORY_BY_HANDLE_CLIENT})
            add_test(NAME native_directory_by_handle COMMAND raven --run-process --execution=native ${DIRECTORY_BY_HANDLE_CLIENT})
            set_tests_properties(native_directory_by_handle PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/directory-by-handle-prefix")
            # The clocks of KUSER_SHARED_DATA advance and agree with GetSystemTimeAsFileTime.
            set(SHARED_CLOCK_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/shared-clock.exe)
            add_custom_command(OUTPUT ${SHARED_CLOCK_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1ea400000,--no-insert-timestamp
                    -o ${SHARED_CLOCK_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/shared_clock_client.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/shared_clock_client.c VERBATIM)
            add_custom_target(shared_clock_fixture ALL DEPENDS ${SHARED_CLOCK_CLIENT})
            add_test(NAME native_shared_clock COMMAND raven --run-process --execution=native ${SHARED_CLOCK_CLIENT})
            set_tests_properties(native_shared_clock PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/shared-clock-prefix")
            # The daylight saving rules of a zone with daylight time, from the host zone the test sets.
            set(TIME_ZONE_RULES_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/time-zone-rules.exe)
            add_custom_command(OUTPUT ${TIME_ZONE_RULES_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1ea500000,--no-insert-timestamp
                    -o ${TIME_ZONE_RULES_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/time_zone_rules_client.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/time_zone_rules_client.c VERBATIM)
            add_custom_target(time_zone_rules_fixture ALL DEPENDS ${TIME_ZONE_RULES_CLIENT})
            add_test(NAME native_time_zone_rules COMMAND raven --run-process --execution=native ${TIME_ZONE_RULES_CLIENT})
            set_tests_properties(native_time_zone_rules PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/time-zone-rules-prefix;TZ=America/New_York")
            # NtCreateFile and NtOpenFile: dispositions, directories, relative names and the statuses of a clash and a missing name.
            set(NT_CREATE_FILE_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/nt-create-file.exe)
            add_custom_command(OUTPUT ${NT_CREATE_FILE_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1ea200000,--no-insert-timestamp
                    -o ${NT_CREATE_FILE_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/nt_create_file_client.c -lntdll -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/nt_create_file_client.c VERBATIM)
            add_custom_target(nt_create_file_fixture ALL DEPENDS ${NT_CREATE_FILE_CLIENT})
            add_test(NAME native_nt_create_file COMMAND raven --run-process --execution=native ${NT_CREATE_FILE_CLIENT})
            set_tests_properties(native_nt_create_file PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/nt-create-file-prefix")
            # Junctions through FSCTL_SET_REPARSE_POINT, read back and removed, and a file that is no reparse point.
            set(JUNCTION_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/junction.exe)
            add_custom_command(OUTPUT ${JUNCTION_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1ea900000,--no-insert-timestamp
                    -o ${JUNCTION_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/junction_client.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/junction_client.c VERBATIM)
            add_custom_target(junction_fixture ALL DEPENDS ${JUNCTION_CLIENT})
            add_test(NAME native_junction COMMAND raven --run-process --execution=native ${JUNCTION_CLIENT})
            set_tests_properties(native_junction PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/junction-prefix)
            # The fibers of a 64-bit program, which the guest RTL component serves for kernel32.
            set(FIBER_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/fiber64.exe)
            add_custom_command(OUTPUT ${FIBER_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1ea800000,--no-insert-timestamp
                    -o ${FIBER_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/fiber_client.c -lucrtbase -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/fiber_client.c VERBATIM)
            add_custom_target(fiber_fixture ALL DEPENDS ${FIBER_CLIENT})
            add_test(NAME native_fiber_x64 COMMAND raven --run-process --execution=native ${FIBER_CLIENT})
            set_tests_properties(native_fiber_x64 PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/fiber-prefix)
            # An environment block for CreateProcessW that ends at the end of a page with nothing mapped after it.
            set(CHILD_ENVIRONMENT_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/child-environment.exe)
            add_custom_command(OUTPUT ${CHILD_ENVIRONMENT_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1eb100000,--no-insert-timestamp
                    -o ${CHILD_ENVIRONMENT_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/child_environment_client.c -lntdll -lucrtbase -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/child_environment_client.c VERBATIM)
            add_custom_target(child_environment_fixture ALL DEPENDS ${CHILD_ENVIRONMENT_CLIENT})
            add_test(NAME native_child_environment_page_end COMMAND raven --run-process --execution=native ${CHILD_ENVIRONMENT_CLIENT})
            set_tests_properties(native_child_environment_page_end PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/child-environment-prefix)
            # The ntdll forms of kernel32 functions, ending with RtlExitUserProcess.
            set(NTDLL_ALIAS_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/ntdll-alias.exe)
            add_custom_command(OUTPUT ${NTDLL_ALIAS_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1eb200000,--no-insert-timestamp
                    -o ${NTDLL_ALIAS_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/ntdll_alias_client.c -lntdll -lucrtbase -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/ntdll_alias_client.c VERBATIM)
            add_custom_target(ntdll_alias_fixture ALL DEPENDS ${NTDLL_ALIAS_CLIENT})
            add_test(NAME native_ntdll_aliases COMMAND raven --run-process --execution=native ${NTDLL_ALIAS_CLIENT})
            set_tests_properties(native_ntdll_aliases PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native process exited with status 0"
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/ntdll-alias-prefix)
            # The native sleeps, waits and thread alerts.
            set(NATIVE_WAIT_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/native-wait.exe)
            add_custom_command(OUTPUT ${NATIVE_WAIT_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1eb300000,--no-insert-timestamp
                    -o ${NATIVE_WAIT_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/native_wait_client.c -lntdll -lucrtbase -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/native_wait_client.c VERBATIM)
            add_custom_target(native_wait_fixture ALL DEPENDS ${NATIVE_WAIT_CLIENT})
            add_test(NAME native_waits_and_alerts COMMAND raven --run-process --execution=native ${NATIVE_WAIT_CLIENT})
            set_tests_properties(native_waits_and_alerts PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/native-wait-prefix)
            # The thread alerts found by name in a program that does not import them.
            set(ALERT_LOOKUP_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/alert-lookup.exe)
            add_custom_command(OUTPUT ${ALERT_LOOKUP_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,raven_entry,--no-insert-timestamp
                    -o ${ALERT_LOOKUP_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/alert_lookup_client.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/alert_lookup_client.c VERBATIM)
            add_custom_target(alert_lookup_fixture ALL DEPENDS ${ALERT_LOOKUP_CLIENT})
            add_test(NAME native_alert_lookup COMMAND raven --run-process --execution=native ${ALERT_LOOKUP_CLIENT})
            set_tests_properties(native_alert_lookup PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/alert-lookup-prefix)
            # Thread priorities through the current thread's pseudo handle and through a real one.
            set(THREAD_PRIORITY_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/thread-priority.exe)
            add_custom_command(OUTPUT ${THREAD_PRIORITY_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,raven_entry,--no-insert-timestamp
                    -o ${THREAD_PRIORITY_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/thread_priority_client.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/thread_priority_client.c VERBATIM)
            add_custom_target(thread_priority_fixture ALL DEPENDS ${THREAD_PRIORITY_CLIENT})
            add_test(NAME native_thread_priority COMMAND raven --run-process --execution=native ${THREAD_PRIORITY_CLIENT})
            set_tests_properties(native_thread_priority PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            # The registers RtlCaptureContext gives its caller.
            set(CAPTURE_CONTEXT_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/capture-context.exe)
            add_custom_command(OUTPUT ${CAPTURE_CONTEXT_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,raven_entry,--no-insert-timestamp
                    -o ${CAPTURE_CONTEXT_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/capture_context_client.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/capture_context_client.c VERBATIM)
            add_custom_target(capture_context_fixture ALL DEPENDS ${CAPTURE_CONTEXT_CLIENT})
            add_test(NAME native_capture_context COMMAND raven --run-process --execution=native ${CAPTURE_CONTEXT_CLIENT})
            set_tests_properties(native_capture_context PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            # No debugger is reported, unless RAVEN_TRACE_DEBUGGER asks for one so that libraries write their failure logs.
            set(DEBUGGER_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/debugger.exe)
            add_custom_command(OUTPUT ${DEBUGGER_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,raven_entry,--no-insert-timestamp
                    -o ${DEBUGGER_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/debugger_client.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/debugger_client.c VERBATIM)
            add_custom_target(debugger_fixture ALL DEPENDS ${DEBUGGER_CLIENT})
            add_test(NAME native_debugger_absent COMMAND raven --run-process --execution=native ${DEBUGGER_CLIENT})
            set_tests_properties(native_debugger_absent PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            add_test(NAME native_debugger_reported COMMAND raven --run-process --execution=native ${DEBUGGER_CLIENT})
            set_tests_properties(native_debugger_reported PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 1 "
                ENVIRONMENT RAVEN_TRACE_DEBUGGER=1)
            # The basic information of a child that has ended.
            set(EXITED_CHILD_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/exited-child.exe)
            add_custom_command(OUTPUT ${EXITED_CHILD_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1eb400000,--no-insert-timestamp
                    -o ${EXITED_CHILD_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/exited_child_client.c -lntdll -lucrtbase -ladvapi32 -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/exited_child_client.c VERBATIM)
            add_custom_target(exited_child_fixture ALL DEPENDS ${EXITED_CHILD_CLIENT})
            add_test(NAME native_exited_child_information COMMAND raven --run-process --execution=native ${EXITED_CHILD_CLIENT})
            set_tests_properties(native_exited_child_information PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/exited-child-prefix)
            # dbghelp's symbol handler as far as walking a stack needs it.
            set(SYMBOL_HANDLER_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/symbol-handler.exe)
            add_custom_command(OUTPUT ${SYMBOL_HANDLER_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1eb700000,--no-insert-timestamp
                    -o ${SYMBOL_HANDLER_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/symbol_handler_client.c -ldbghelp -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/symbol_handler_client.c VERBATIM)
            add_custom_target(symbol_handler_fixture ALL DEPENDS ${SYMBOL_HANDLER_CLIENT})
            add_test(NAME native_symbol_handler COMMAND raven --run-process --execution=native ${SYMBOL_HANDLER_CLIENT})
            set_tests_properties(native_symbol_handler PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/symbol-handler-prefix)
            # ntdll's token calls: NtQueryInformationToken and NtAdjustPrivilegesToken.
            set(NATIVE_TOKEN_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/native-token.exe)
            add_custom_command(OUTPUT ${NATIVE_TOKEN_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1eb800000,--no-insert-timestamp
                    -o ${NATIVE_TOKEN_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/native_token_client.c -lntdll -ladvapi32 -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/native_token_client.c VERBATIM)
            add_custom_target(native_token_fixture ALL DEPENDS ${NATIVE_TOKEN_CLIENT})
            add_test(NAME native_token_calls COMMAND raven --run-process --execution=native ${NATIVE_TOKEN_CLIENT})
            set_tests_properties(native_token_calls PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/native-token-prefix)
            # LCMapString's lengths: nothing written after a counted source, the zero of a terminated one counted and written.
            set(LCMAP_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/lcmap.exe)
            add_custom_command(OUTPUT ${LCMAP_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1eba00000,--no-insert-timestamp
                    -o ${LCMAP_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/lcmap_client.c -luser32 -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/lcmap_client.c VERBATIM)
            add_custom_target(lcmap_fixture ALL DEPENDS ${LCMAP_CLIENT})
            add_test(NAME native_lcmap_string_lengths COMMAND raven --run-process --execution=native ${LCMAP_CLIENT})
            set_tests_properties(native_lcmap_string_lengths PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/lcmap-prefix)
            # A private side-by-side assembly a library's own manifest depends on, in its folder beside the program (as Ruby ships its libraries).
            if(RAVEN_WINDRES)
                set(PRIVATE_ASSEMBLY_DIR ${CMAKE_CURRENT_BINARY_DIR}/private-assembly)
                file(MAKE_DIRECTORY ${PRIVATE_ASSEMBLY_DIR}/raven.private)
                set(PRIVATE_ASSEMBLY_CLIENT ${PRIVATE_ASSEMBLY_DIR}/private-assembly.exe)
                add_custom_command(OUTPUT ${PRIVATE_ASSEMBLY_CLIENT}
                    COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/testdata/native_loader/raven.private.manifest ${PRIVATE_ASSEMBLY_DIR}/raven.private/raven.private.manifest
                    COMMAND ${RAVEN_MINGW64} -shared -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,DllMainCRTStartup,--no-insert-timestamp
                        -o ${PRIVATE_ASSEMBLY_DIR}/raven.private/private_target.dll ${PROJECT_SOURCE_DIR}/testdata/native_loader/private_target.c -lkernel32
                    COMMAND ${RAVEN_WINDRES} private_middle.rc ${PRIVATE_ASSEMBLY_DIR}/private_middle_res.o
                    COMMAND ${RAVEN_MINGW64} -shared -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,DllMainCRTStartup,--no-insert-timestamp
                        -o ${PRIVATE_ASSEMBLY_DIR}/private_middle.dll ${PROJECT_SOURCE_DIR}/testdata/native_loader/private_middle.c
                        ${PRIVATE_ASSEMBLY_DIR}/private_middle_res.o ${PRIVATE_ASSEMBLY_DIR}/raven.private/private_target.dll -lkernel32
                    COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                        -Wl,--entry,raven_entry,--image-base,0x1ebb00000,--no-insert-timestamp
                        -o ${PRIVATE_ASSEMBLY_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/private_assembly_client.c ${PRIVATE_ASSEMBLY_DIR}/private_middle.dll -lkernel32
                    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/testdata/native_loader
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/private_assembly_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/private_middle.c
                        ${PROJECT_SOURCE_DIR}/testdata/native_loader/private_target.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/private_middle.rc
                        ${PROJECT_SOURCE_DIR}/testdata/native_loader/private_middle.manifest ${PROJECT_SOURCE_DIR}/testdata/native_loader/raven.private.manifest VERBATIM)
                add_custom_target(private_assembly_fixture ALL DEPENDS ${PRIVATE_ASSEMBLY_CLIENT})
                add_test(NAME native_private_assembly COMMAND raven --run-process --execution=native ${PRIVATE_ASSEMBLY_CLIENT})
                set_tests_properties(native_private_assembly PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/private-assembly-prefix)
            endif()
            # CreateProcess finds a program named alone in the folders of PATH.
            set(PATH_SEARCH_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/path-search.exe)
            add_custom_command(OUTPUT ${PATH_SEARCH_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1ebd00000,--no-insert-timestamp
                    -o ${PATH_SEARCH_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/path_search_client.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/path_search_client.c VERBATIM)
            add_custom_target(path_search_fixture ALL DEPENDS ${PATH_SEARCH_CLIENT})
            add_test(NAME native_create_process_path_search COMMAND raven --run-process --execution=native ${PATH_SEARCH_CLIENT})
            set_tests_properties(native_create_process_path_search PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/path-search-prefix)
            # The volume devices of drives and the NT name of an open folder.
            set(VOLUME_NAME_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/volume-name.exe)
            add_custom_command(OUTPUT ${VOLUME_NAME_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1eb500000,--no-insert-timestamp
                    -o ${VOLUME_NAME_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/volume_name_client.c -lntdll -lucrtbase -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/volume_name_client.c VERBATIM)
            add_custom_target(volume_name_fixture ALL DEPENDS ${VOLUME_NAME_CLIENT})
            add_test(NAME native_volume_names COMMAND raven --run-process --execution=native ${VOLUME_NAME_CLIENT})
            set_tests_properties(native_volume_names PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/volume-name-prefix)
            # The AFD readiness poll mio and wepoll use: an accept completes through the completion port, a cancelled poll ends as cancelled.
            set(AFD_POLL_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/afd-poll.exe)
            add_custom_command(OUTPUT ${AFD_POLL_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1ea300000,--no-insert-timestamp
                    -o ${AFD_POLL_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/afd_poll_client.c -lws2_32 -lntdll -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/afd_poll_client.c VERBATIM)
            add_custom_target(afd_poll_fixture ALL DEPENDS ${AFD_POLL_CLIENT})
            add_test(NAME native_afd_poll COMMAND raven --run-process --execution=native ${AFD_POLL_CLIENT})
            set_tests_properties(native_afd_poll PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/afd-poll-prefix")
            # ntdll's critical sections from the guest RTL, and the PEB's free FastPebLock.
            set(NTDLL_LOCK_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/ntdll-lock.exe)
            add_custom_command(OUTPUT ${NTDLL_LOCK_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x1eb000000,--no-insert-timestamp
                    -o ${NTDLL_LOCK_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/ntdll_lock_client.c -lntdll -lucrtbase -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/ntdll_lock_client.c VERBATIM)
            add_custom_target(ntdll_lock_fixture ALL DEPENDS ${NTDLL_LOCK_CLIENT})
            add_test(NAME native_ntdll_critical_sections COMMAND raven --run-process --execution=native ${NTDLL_LOCK_CLIENT})
            set_tests_properties(native_ntdll_critical_sections PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/ntdll-lock-prefix)
            add_test(NAME native_ucrt_io_contract COMMAND raven --run-process --execution=native ${UCRT_IO_CLIENT})
            set_tests_properties(native_ucrt_io_contract PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/ucrt-prefix)
            add_test(NAME native_ucrt_vc2022_x64 COMMAND raven --run-process --execution=native ${UCRT_VC2022_CLIENT})
            set_tests_properties(native_ucrt_vc2022_x64 PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/ucrt-vc2022-prefix)
            add_test(NAME native_ucrt_time_x64 COMMAND raven --run-process --execution=native ${UCRT_TIME_CLIENT})
            set_tests_properties(native_ucrt_time_x64 PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/ucrt-time-prefix)
            add_test(NAME native_msvcrt_mingw_x64 COMMAND raven --run-process --execution=native ${MSVCRT_MINGW_CLIENT})
            set_tests_properties(native_msvcrt_mingw_x64 PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/msvcrt-mingw-prefix)
            foreach(width 64 32)
                if(width EQUAL 64)
                    set(crt_compiler ${RAVEN_MINGW64})
                    set(crt_entry raven_entry)
                else()
                    set(crt_compiler ${RAVEN_MINGW32})
                    set(crt_entry _raven_entry)
                endif()
                if(crt_compiler)
                    set(crt_client ${CMAKE_CURRENT_BINARY_DIR}/crt-errors${width}.exe)
                    add_custom_command(OUTPUT ${crt_client}
                        COMMAND ${crt_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${crt_entry},--no-insert-timestamp
                            -o ${crt_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/crt_errors_client.c -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/crt_errors_client.c VERBATIM)
                    add_custom_target(crt_errors_fixture${width} ALL DEPENDS ${crt_client})
                    add_test(NAME native_crt_errors_x${width} COMMAND raven --run-process --execution=native ${crt_client})
                    set_tests_properties(native_crt_errors_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/crt-errors-prefix${width})
                    # The C runtime entry points Python 3.14 imports: commands, programs started from a vector, console keys.
                    set(ucrt_python_client ${CMAKE_CURRENT_BINARY_DIR}/ucrt-python${width}.exe)
                    add_custom_command(OUTPUT ${ucrt_python_client}
                        COMMAND ${crt_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${crt_entry},--no-insert-timestamp
                            -o ${ucrt_python_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/ucrt_python_client.c -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/ucrt_python_client.c VERBATIM)
                    add_custom_target(ucrt_python_fixture${width} ALL DEPENDS ${ucrt_python_client})
                    # It starts over ten processes, which takes most of the suite's five seconds on a CI runner.
                    add_test(NAME native_ucrt_python_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${ucrt_python_client})
                    set_tests_properties(native_ucrt_python_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/ucrt-python-prefix${width})
                    # The C runtime entry points the EA app's launchers and services import, and a reopened standard stream.
                    set(ucrt_launcher_client ${CMAKE_CURRENT_BINARY_DIR}/ucrt-launcher${width}.exe)
                    add_custom_command(OUTPUT ${ucrt_launcher_client}
                        COMMAND ${crt_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${crt_entry},--no-insert-timestamp
                            -o ${ucrt_launcher_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/ucrt_launcher_client.c -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/ucrt_launcher_client.c VERBATIM)
                    add_custom_target(ucrt_launcher_fixture${width} ALL DEPENDS ${ucrt_launcher_client})
                    add_test(NAME native_ucrt_launcher_x${width} COMMAND raven --run-process --execution=native ${ucrt_launcher_client})
                    set_tests_properties(native_ucrt_launcher_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/ucrt-launcher-prefix${width})
                    # _wstat32i64 and _stat32i64: the 64-bit size with 32-bit times, as Geometry Dash imports it.
                    set(ucrt_stat_client ${CMAKE_CURRENT_BINARY_DIR}/ucrt-stat${width}.exe)
                    add_custom_command(OUTPUT ${ucrt_stat_client}
                        COMMAND ${crt_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${crt_entry},--no-insert-timestamp
                            -o ${ucrt_stat_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/ucrt_stat_client.c -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/ucrt_stat_client.c VERBATIM)
                    add_custom_target(ucrt_stat_fixture${width} ALL DEPENDS ${ucrt_stat_client})
                    add_test(NAME native_ucrt_stat_x${width} COMMAND raven --run-process --execution=native ${ucrt_stat_client})
                    set_tests_properties(native_ucrt_stat_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/ucrt-stat-prefix${width})
                    # strtoimax, strtoumax, wcstoimax and wcstoumax, as PPTXCompressor imports strtoumax.
                    set(ucrt_intmax_client ${CMAKE_CURRENT_BINARY_DIR}/ucrt-intmax${width}.exe)
                    add_custom_command(OUTPUT ${ucrt_intmax_client}
                        COMMAND ${crt_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${crt_entry},--no-insert-timestamp
                            -o ${ucrt_intmax_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/ucrt_intmax_client.c -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/ucrt_intmax_client.c VERBATIM)
                    add_custom_target(ucrt_intmax_fixture${width} ALL DEPENDS ${ucrt_intmax_client})
                    add_test(NAME native_ucrt_intmax_x${width} COMMAND raven --run-process --execution=native ${ucrt_intmax_client})
                    set_tests_properties(native_ucrt_intmax_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/ucrt-intmax-prefix${width})
                    # The msvcrt.dll entry points the games of Windows 7 import.
                    set(msvcrt_games_client ${CMAKE_CURRENT_BINARY_DIR}/msvcrt-games${width}.exe)
                    add_custom_command(OUTPUT ${msvcrt_games_client}
                        COMMAND ${crt_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${crt_entry},--no-insert-timestamp
                            -o ${msvcrt_games_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/msvcrt_games_client.c -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/msvcrt_games_client.c VERBATIM)
                    add_custom_target(msvcrt_games_fixture${width} ALL DEPENDS ${msvcrt_games_client})
                    add_test(NAME native_msvcrt_games_x${width} COMMAND raven --run-process --execution=native ${msvcrt_games_client})
                    set_tests_properties(native_msvcrt_games_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/msvcrt-games-prefix${width})
                    # The file functions an app of the Windows Runtime calls under its own access (fileapifromapp.h).
                    set(file_from_app_client ${CMAKE_CURRENT_BINARY_DIR}/file-from-app${width}.exe)
                    add_custom_command(OUTPUT ${file_from_app_client}
                        COMMAND ${crt_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${crt_entry},--no-insert-timestamp
                            -o ${file_from_app_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/file_from_app_client.c -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/file_from_app_client.c VERBATIM)
                    add_custom_target(file_from_app_fixture${width} ALL DEPENDS ${file_from_app_client})
                    add_test(NAME native_file_from_app_x${width} COMMAND raven --run-process --execution=native ${file_from_app_client})
                    set_tests_properties(native_file_from_app_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/file-from-app-prefix${width})
                    # The memory functions of an app of the Windows Runtime and the gaming device it runs on.
                    set(app_memory_client ${CMAKE_CURRENT_BINARY_DIR}/app-memory${width}.exe)
                    add_custom_command(OUTPUT ${app_memory_client}
                        COMMAND ${crt_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${crt_entry},--no-insert-timestamp
                            -o ${app_memory_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/app_memory_client.c -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/app_memory_client.c VERBATIM)
                    add_custom_target(app_memory_fixture${width} ALL DEPENDS ${app_memory_client})
                    add_test(NAME native_app_memory_x${width} COMMAND raven --run-process --execution=native ${app_memory_client})
                    set_tests_properties(native_app_memory_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # XInputUap.dll, imported by the apps of the Windows Runtime instead of xinput1_4.dll.
                    set(xinput_uap_client ${CMAKE_CURRENT_BINARY_DIR}/xinput-uap${width}.exe)
                    add_custom_command(OUTPUT ${xinput_uap_client}
                        COMMAND ${crt_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${crt_entry},--no-insert-timestamp
                            -o ${xinput_uap_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/xinput_uap_client.c -lxinputuap -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/xinput_uap_client.c VERBATIM)
                    add_custom_target(xinput_uap_fixture${width} ALL DEPENDS ${xinput_uap_client})
                    add_test(NAME native_xinput_uap_x${width} COMMAND raven --run-process --execution=native ${xinput_uap_client})
                    set_tests_properties(native_xinput_uap_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(shell_info_client ${CMAKE_CURRENT_BINARY_DIR}/shell-info${width}.exe)
                    add_custom_command(OUTPUT ${shell_info_client}
                        COMMAND ${crt_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${crt_entry},--no-insert-timestamp
                            -o ${shell_info_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/shell_info_client.c -lshell32 -lcomctl32 -ladvapi32 -lole32 -luser32 -lgdi32 -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/shell_info_client.c VERBATIM)
                    add_custom_target(shell_info_fixture${width} ALL DEPENDS ${shell_info_client})
                    add_test(NAME native_shell_info_x${width} COMMAND raven --run-process --execution=native ${shell_info_client})
                    set_tests_properties(native_shell_info_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/shell-info-prefix${width})
                    set(window_hooks_client ${CMAKE_CURRENT_BINARY_DIR}/window-hooks${width}.exe)
                    add_custom_command(OUTPUT ${window_hooks_client}
                        COMMAND ${crt_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${crt_entry},--no-insert-timestamp
                            -o ${window_hooks_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/window_hooks_client.c -luser32 -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/window_hooks_client.c VERBATIM)
                    add_custom_target(window_hooks_fixture${width} ALL DEPENDS ${window_hooks_client})
                    add_test(NAME native_window_hooks_x${width} COMMAND raven --run-process --execution=native ${window_hooks_client})
                    set_tests_properties(native_window_hooks_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/window-hooks-prefix${width})
                    set(memory_client ${CMAKE_CURRENT_BINARY_DIR}/installed-memory${width}.exe)
                    add_custom_command(OUTPUT ${memory_client}
                        COMMAND ${crt_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${crt_entry},--no-insert-timestamp
                            -o ${memory_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/installed_memory_client.c -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/installed_memory_client.c VERBATIM)
                    add_custom_target(installed_memory_fixture${width} ALL DEPENDS ${memory_client})
                    add_test(NAME native_installed_memory_x${width} COMMAND raven --run-process --execution=native ${memory_client})
                    set_tests_properties(native_installed_memory_x${width} PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(package_client ${CMAKE_CURRENT_BINARY_DIR}/package-identity${width}.exe)
                    add_custom_command(OUTPUT ${package_client}
                        COMMAND ${crt_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${crt_entry},--no-insert-timestamp
                            -o ${package_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/package_identity_client.c -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/package_identity_client.c VERBATIM)
                    add_custom_target(package_identity_fixture${width} ALL DEPENDS ${package_client})
                    add_test(NAME native_package_identity_x${width} COMMAND raven --run-process --execution=native ${package_client})
                    set_tests_properties(native_package_identity_x${width} PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(folder_client ${CMAKE_CURRENT_BINARY_DIR}/special-folder${width}.exe)
                    add_custom_command(OUTPUT ${folder_client}
                        COMMAND ${crt_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${crt_entry},--no-insert-timestamp
                            -o ${folder_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/special_folder_client.c -lshell32 -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/special_folder_client.c VERBATIM)
                    add_custom_target(special_folder_fixture${width} ALL DEPENDS ${folder_client})
                    add_test(NAME native_special_folder_x${width} COMMAND raven --run-process --execution=native ${folder_client})
                    set_tests_properties(native_special_folder_x${width} PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/special-folder-prefix${width})
                    set(normalize_client ${CMAKE_CURRENT_BINARY_DIR}/normalize${width}.exe)
                    add_custom_command(OUTPUT ${normalize_client}
                        COMMAND ${crt_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${crt_entry},--no-insert-timestamp
                            -o ${normalize_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/normalize_client.c -lnormaliz -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/normalize_client.c VERBATIM)
                    add_custom_target(normalize_fixture${width} ALL DEPENDS ${normalize_client})
                    add_test(NAME native_normalize_x${width} COMMAND raven --run-process --execution=native ${normalize_client})
                    set_tests_properties(native_normalize_x${width} PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(shell_folder_client ${CMAKE_CURRENT_BINARY_DIR}/shell-folder${width}.exe)
                    add_custom_command(OUTPUT ${shell_folder_client}
                        COMMAND ${crt_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${crt_entry},--no-insert-timestamp
                            -o ${shell_folder_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/shell_folder_client.c -lshell32 -lole32 -lkernel32 -luuid
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/shell_folder_client.c VERBATIM)
                    add_custom_target(shell_folder_fixture${width} ALL DEPENDS ${shell_folder_client})
                    add_test(NAME native_shell_folder_x${width} COMMAND raven --run-process --execution=native ${shell_folder_client})
                    set_tests_properties(native_shell_folder_x${width} PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/shell-folder-prefix${width})
                    set(ole_clipboard_client ${CMAKE_CURRENT_BINARY_DIR}/ole-clipboard${width}.exe)
                    add_custom_command(OUTPUT ${ole_clipboard_client}
                        COMMAND ${crt_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${crt_entry},--no-insert-timestamp
                            -o ${ole_clipboard_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/ole_clipboard_client.c -lole32 -luser32 -lkernel32 -luuid
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/ole_clipboard_client.c VERBATIM)
                    add_custom_target(ole_clipboard_fixture${width} ALL DEPENDS ${ole_clipboard_client})
                    add_test(NAME native_ole_clipboard_x${width} COMMAND raven --run-process --execution=native ${ole_clipboard_client})
                    set_tests_properties(native_ole_clipboard_x${width} PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/ole-clipboard-prefix${width})
                    set(snapshot_client ${CMAKE_CURRENT_BINARY_DIR}/thread-snapshot${width}.exe)
                    add_custom_command(OUTPUT ${snapshot_client}
                        COMMAND ${crt_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${crt_entry},--no-insert-timestamp
                            -o ${snapshot_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/thread_snapshot_client.c -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/thread_snapshot_client.c VERBATIM)
                    add_custom_target(thread_snapshot_fixture${width} ALL DEPENDS ${snapshot_client})
                    # Started with arguments, as by hand, so that the snapshot must name it by its program and not by those.
                    add_test(NAME native_thread_snapshot_x${width} COMMAND raven --run-process --execution=native ${snapshot_client} -- an argument)
                    set_tests_properties(native_thread_snapshot_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/thread-snapshot-prefix${width})
                    # What an updater asks of the machine and of the program it hands over to before it installs a newer version.
                    set(updater_client ${CMAKE_CURRENT_BINARY_DIR}/updater${width}.exe)
                    add_custom_command(OUTPUT ${updater_client}
                        COMMAND ${crt_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${crt_entry},--no-insert-timestamp
                            -o ${updater_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/updater_client.c -lkernel32 -luser32 -ladvapi32 -lshlwapi -lshell32 -lcrypt32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/updater_client.c VERBATIM)
                    add_custom_target(updater_fixture${width} ALL DEPENDS ${updater_client})
                    add_test(NAME native_updater_x${width} COMMAND raven --run-process --execution=native ${updater_client})
                    set_tests_properties(native_updater_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/updater-prefix${width})
                    # A launcher in a folder of its own, beside the one library it loads by name.
                    set(launcher_folder ${CMAKE_CURRENT_BINARY_DIR}/launcher${width})
                    file(MAKE_DIRECTORY ${launcher_folder})
                    if(width EQUAL 32)
                        set(launcher_library_entry -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp)
                    else()
                        set(launcher_library_entry -Wl,--entry,DllMain,--no-insert-timestamp)
                    endif()
                    add_custom_command(OUTPUT ${launcher_folder}/launcher.exe ${launcher_folder}/launcher_work.dll
                        COMMAND ${crt_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -shared ${launcher_library_entry}
                            -o ${launcher_folder}/launcher_work.dll ${PROJECT_SOURCE_DIR}/testdata/native_loader/launcher_work.c -lkernel32 -luser32
                        COMMAND ${crt_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${crt_entry},--no-insert-timestamp
                            -o ${launcher_folder}/launcher.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/launcher_client.c -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/launcher_client.c ${PROJECT_SOURCE_DIR}/testdata/native_loader/launcher_work.c VERBATIM)
                    add_custom_target(launcher_fixture${width} ALL DEPENDS ${launcher_folder}/launcher.exe ${launcher_folder}/launcher_work.dll)
                    add_test(NAME native_launcher_library_x${width} COMMAND raven --run-process --execution=native ${launcher_folder}/launcher.exe)
                    set_tests_properties(native_launcher_library_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/launcher-prefix${width})
                endif()
            endforeach()
        endif()
        set(RAVEN_RTL_COMPONENT_PATH "" CACHE FILEPATH "Guest RTL component built by scripts/provision-rtl.py")
        if(RAVEN_RTL_COMPONENT_PATH)
            if(NOT EXISTS "${RAVEN_RTL_COMPONENT_PATH}")
                message(FATAL_ERROR "Configured native RTL component does not exist")
            endif()
            add_custom_target(raven_rtl_component
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RAVEN_RTL_COMPONENT_PATH} $<TARGET_FILE_DIR:raven>/raven-rtl.dll)
            # Run at every build, so a component provisioned again reaches the runtime without relinking it.
            add_dependencies(raven raven_rtl_component)
            set(HEAP_FIXTURE_DIR ${CMAKE_CURRENT_BINARY_DIR}/heap-fixtures)
            set(HEAP_PROBE ${HEAP_FIXTURE_DIR}/heap-probe.dll)
            set(HEAP_CLIENT ${HEAP_FIXTURE_DIR}/client.exe)
            add_custom_command(OUTPUT ${HEAP_PROBE} ${HEAP_FIXTURE_DIR}/heap-probe.lib
                COMMAND ${CMAKE_COMMAND} -E make_directory ${HEAP_FIXTURE_DIR}
                COMMAND ${RAVEN_MINGW64} -shared -nostdlib
                    -Wl,--entry,DllMain,--image-base,0x1a3000000,--no-insert-timestamp
                    -Wl,--out-implib,${HEAP_FIXTURE_DIR}/heap-probe.lib
                    -o ${HEAP_PROBE} ${PROJECT_SOURCE_DIR}/testdata/native_loader/heap_probe.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/heap_probe.c VERBATIM)
            add_custom_command(OUTPUT ${HEAP_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib
                    -Wl,--entry,raven_entry,--image-base,0x1a2000000,--no-insert-timestamp
                    -Xlinker --heap -Xlinker 196608,8192
                    -o ${HEAP_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/heap_client.c
                    ${HEAP_FIXTURE_DIR}/heap-probe.lib -lkernel32 -lntdll
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/heap_client.c ${HEAP_PROBE}
                    ${HEAP_FIXTURE_DIR}/heap-probe.lib VERBATIM)
            add_custom_target(heap_pe_fixture ALL DEPENDS ${HEAP_CLIENT})
            add_test(NAME native_heap_cli COMMAND raven --run-process --execution=native
                ${HEAP_CLIENT} ${HEAP_PROBE} ${RAVEN_RTL_COMPONENT_PATH})
            set_tests_properties(native_heap_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            set(HEAP_CAPACITY ${HEAP_FIXTURE_DIR}/capacity.exe)
            add_custom_command(OUTPUT ${HEAP_CAPACITY}
                COMMAND ${RAVEN_MINGW64} -nostdlib
                    -Wl,--entry,raven_entry,--image-base,0x1a2000000,--no-insert-timestamp
                    -o ${HEAP_CAPACITY} ${PROJECT_SOURCE_DIR}/testdata/native_loader/heap_capacity.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/heap_capacity.c VERBATIM)
            add_custom_target(heap_capacity_fixture ALL DEPENDS ${HEAP_CAPACITY})
            add_test(NAME native_heap_capacity_cli COMMAND raven --run-process --execution=native
                --timeout-ms=30000 ${HEAP_CAPACITY} ${RAVEN_RTL_COMPONENT_PATH})
            set_tests_properties(native_heap_capacity_cli PROPERTIES TIMEOUT 40 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            # COM's task allocator, which runs in the component beside the process heap.
            set(TASK_MEMORY_CLIENT ${HEAP_FIXTURE_DIR}/task-memory.exe)
            add_custom_command(OUTPUT ${TASK_MEMORY_CLIENT}
                COMMAND ${CMAKE_COMMAND} -E make_directory ${HEAP_FIXTURE_DIR}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--no-insert-timestamp
                    -o ${TASK_MEMORY_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/task_memory_client.c
                    -lole32 -luuid -luser32 -lkernel32 -lgcc
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/task_memory_client.c VERBATIM)
            add_custom_target(task_memory_fixture ALL DEPENDS ${TASK_MEMORY_CLIENT})
            add_test(NAME native_task_memory COMMAND raven --run-process --execution=native --stdio=inherit ${TASK_MEMORY_CLIENT})
            set_tests_properties(native_task_memory PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "task allocator checks passed")
        endif()
        if(PNG_FOUND AND RAVEN_WINDRES)
            set(DESKTOP_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/desktop-fixtures)
            add_custom_command(OUTPUT ${DESKTOP_FIXTURES}/client.exe ${DESKTOP_FIXTURES}/icons.dll
                COMMAND ${CMAKE_COMMAND} -E make_directory ${DESKTOP_FIXTURES}
                COMMAND ${RAVEN_WINDRES} -I ${RAVEN_TESTDATA_DIR}/native_loader -I ${PROJECT_SOURCE_DIR}/testdata/native_loader
                    ${PROJECT_SOURCE_DIR}/testdata/native_loader/icon_resources.rc ${DESKTOP_FIXTURES}/resources.o
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x193000000
                    -o ${DESKTOP_FIXTURES}/client.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/icon_client.c
                    -lkernel32 -luser32 -lgdi32 -lcomctl32
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -shared -fno-stack-protector
                    -Wl,--entry,0,--image-base,0x194000000
                    -o ${DESKTOP_FIXTURES}/icons.dll ${PROJECT_SOURCE_DIR}/testdata/native_loader/icon_module.c ${DESKTOP_FIXTURES}/resources.o
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/icon_client.c
                    ${PROJECT_SOURCE_DIR}/testdata/native_loader/icon_module.c
                    ${PROJECT_SOURCE_DIR}/testdata/native_loader/icon_resources.rc
                    ${RAVEN_TESTDATA_DIR}/native_loader/icon_resources.ico
                    ${PROJECT_SOURCE_DIR}/testdata/native_loader/icon_data.h VERBATIM)
            add_custom_target(desktop_pe_fixtures ALL DEPENDS ${DESKTOP_FIXTURES}/client.exe ${DESKTOP_FIXTURES}/icons.dll)
            add_executable(desktop_test desktop/desktop_test.cpp)
            target_include_directories(desktop_test PRIVATE ${PROJECT_SOURCE_DIR}/testdata/native_loader)
            target_link_libraries(desktop_test PRIVATE raven_cpu)
            add_dependencies(desktop_test desktop_pe_fixtures raven-bootstrap)
            add_test(NAME native_desktop_icon_contract COMMAND desktop_test $<TARGET_FILE:raven-bootstrap> ${DESKTOP_FIXTURES}
                ${RAVEN_TESTDATA_DIR}/npp/notepad++.exe ${CMAKE_CURRENT_BINARY_DIR}/desktop-output)
            set_tests_properties(native_desktop_icon_contract PROPERTIES TIMEOUT 120)
            add_test(NAME native_desktop_icon_cli COMMAND raven --run-process --execution=native ${DESKTOP_FIXTURES}/client.exe)
            set_tests_properties(native_desktop_icon_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            add_custom_command(OUTPUT ${DESKTOP_FIXTURES}/extract-icon.exe
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -Wl,--entry,raven_entry,--no-insert-timestamp
                    -o ${DESKTOP_FIXTURES}/extract-icon.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/extract_icon_client.c
                    -lshell32 -lkernel32 -luser32 -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/extract_icon_client.c VERBATIM)
            add_custom_target(extract_icon_fixture ALL DEPENDS ${DESKTOP_FIXTURES}/extract-icon.exe desktop_pe_fixtures)
            add_test(NAME native_extract_icon_cli COMMAND raven --run-process --execution=native ${DESKTOP_FIXTURES}/extract-icon.exe)
            set_tests_properties(native_extract_icon_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            add_custom_command(OUTPUT ${DESKTOP_FIXTURES}/surface.exe
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x195000000
                    -o ${DESKTOP_FIXTURES}/surface.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/surface_client.c
                    -lkernel32 -luser32 -lgdi32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/surface_client.c
                    ${PROJECT_SOURCE_DIR}/testdata/native_loader/icon_data.h VERBATIM)
            add_custom_target(surface_pe_fixture ALL DEPENDS ${DESKTOP_FIXTURES}/surface.exe)
            add_test(NAME native_desktop_surface_cli COMMAND raven --run-process --execution=native ${DESKTOP_FIXTURES}/surface.exe)
            set_tests_properties(native_desktop_surface_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        endif()
        find_program(RAVEN_DLLTOOL x86_64-w64-mingw32-dlltool)
        # The link between a Linux program and the Windows program the runtime runs for it: the two take turns on words of the memory
        # they share, and the Linux side reports how long each turn took.
        if(RAVEN_DLLTOOL)
            set(LINK_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/link-fixtures)
            add_custom_command(OUTPUT ${LINK_FIXTURES}/client.exe
                COMMAND ${CMAKE_COMMAND} -E make_directory ${LINK_FIXTURES}
                COMMAND ${RAVEN_DLLTOOL} -d ${PROJECT_SOURCE_DIR}/native/guest/raven-vsthost/ravenhost64.def -l ${LINK_FIXTURES}/ravenhost.a
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -Wl,--entry,raven_entry
                    -o ${LINK_FIXTURES}/client.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/link_client.c ${LINK_FIXTURES}/ravenhost.a -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/link_client.c ${PROJECT_SOURCE_DIR}/native/guest/raven-vsthost/ravenhost64.def VERBATIM)
            add_custom_target(link_pe_fixture ALL DEPENDS ${LINK_FIXTURES}/client.exe)
            # A run with no time limit of its own, as a plugin a host keeps loaded has, outlasts the time a run is given by default.
            add_custom_command(OUTPUT ${LINK_FIXTURES}/sleep.exe
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -Wl,--entry,raven_entry
                    -o ${LINK_FIXTURES}/sleep.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/sleep_client.c -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/sleep_client.c VERBATIM)
            add_custom_target(sleep_pe_fixture ALL DEPENDS ${LINK_FIXTURES}/sleep.exe)
            add_test(NAME native_unlimited_run COMMAND raven --run-process --execution=native --timeout-ms=none ${LINK_FIXTURES}/sleep.exe)
            set_tests_properties(native_unlimited_run PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${KERNEL_PREFIX})
            add_executable(link_test nt/link_test.cpp)
            add_test(NAME native_link_turns COMMAND link_test $<TARGET_FILE:raven> ${LINK_FIXTURES}/client.exe)
            set_tests_properties(native_link_turns PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "link: 2000 rounds"
                ENVIRONMENT RAVEN_PREFIX=${KERNEL_PREFIX})
        endif()
        if(Vulkan_FOUND AND RAVEN_DLLTOOL)
            set(VULKAN_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/vulkan-fixtures)
            # The import library lists every command the guest provider exports: the hand-written ones and the generated ones.
            if(VULKAN_GENERATED_SOURCES)
                set(VULKAN_FIXTURE_DEF ${VULKAN_GENERATED_DIR}/vulkan_all_exports.def)
            else()
                set(VULKAN_FIXTURE_DEF ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan.def)
            endif()
            add_custom_command(OUTPUT ${VULKAN_FIXTURES}/vulkan.a
                COMMAND ${CMAKE_COMMAND} -E make_directory ${VULKAN_FIXTURES}
                COMMAND ${RAVEN_DLLTOOL} -d ${VULKAN_FIXTURE_DEF}
                    -l ${VULKAN_FIXTURES}/vulkan.a
                DEPENDS ${VULKAN_FIXTURE_DEF} VERBATIM)
            # One target owns each import library, so the fixtures that link it wait for it instead of running dlltool side by side.
            add_custom_target(vulkan_import64 DEPENDS ${VULKAN_FIXTURES}/vulkan.a)
            add_custom_command(OUTPUT ${VULKAN_FIXTURES}/client.exe
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -mno-stack-arg-probe
                    -idirafter ${Vulkan_INCLUDE_DIRS} -I${PROJECT_SOURCE_DIR}/testdata/native_cpu
                    -Wl,--entry,raven_entry,--image-base,0x18e000000
                    -o ${VULKAN_FIXTURES}/client.exe ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan_client.c
                    ${VULKAN_FIXTURES}/vulkan.a
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan_client.c
                    ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan_compute_spirv.h ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan_triangle_spirv.h ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan_quad_spirv.h ${VULKAN_FIXTURES}/vulkan.a VERBATIM)
            add_custom_target(vulkan_pe_fixture ALL DEPENDS ${VULKAN_FIXTURES}/client.exe)
            add_dependencies(vulkan_pe_fixture vulkan_import64)
            add_executable(vulkan_bridge_test graphics/vulkan_bridge_test.cpp)
            target_link_libraries(vulkan_bridge_test PRIVATE raven_cpu)
            add_dependencies(vulkan_bridge_test vulkan_pe_fixture raven-bootstrap)
            add_test(NAME native_vulkan_contract COMMAND vulkan_bridge_test
                $<TARGET_FILE:raven-bootstrap> ${VULKAN_FIXTURES}/client.exe)
            set_tests_properties(native_vulkan_contract PROPERTIES TIMEOUT 20 FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-")
            add_test(NAME native_vulkan_cli COMMAND raven --run-process --execution=native ${VULKAN_FIXTURES}/client.exe)
            set_tests_properties(native_vulkan_cli PROPERTIES TIMEOUT 20
                PASS_REGULAR_EXPRESSION "Native entry returned 0 " FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-")
            if(VULKAN_GENERATED_SOURCES)
                add_custom_command(OUTPUT ${VULKAN_FIXTURES}/extensions64.exe
                    COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -mno-stack-arg-probe
                        -idirafter ${Vulkan_INCLUDE_DIRS} -I${PROJECT_SOURCE_DIR}/testdata/native_cpu
                        -Wl,--entry,raven_entry,--image-base,0x18e000000
                        -o ${VULKAN_FIXTURES}/extensions64.exe ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan_extensions_client.c
                        ${VULKAN_FIXTURES}/vulkan.a
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan_extensions_client.c
                        ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan_compute_spirv.h ${VULKAN_FIXTURES}/vulkan.a VERBATIM)
                add_custom_target(vulkan_extensions64_fixture ALL DEPENDS ${VULKAN_FIXTURES}/extensions64.exe)
                add_dependencies(vulkan_extensions64_fixture vulkan_import64)
                add_test(NAME native_vulkan_extensions_x64 COMMAND raven --run-process --execution=native ${VULKAN_FIXTURES}/extensions64.exe)
                set_tests_properties(native_vulkan_extensions_x64 PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 " FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-")
                add_test(NAME native_vulkan_queued_extensions_x64 COMMAND ${Python3_EXECUTABLE}
                    ${PROJECT_SOURCE_DIR}/scripts/native-queued-vulkan.py $<TARGET_FILE:raven> ${VULKAN_FIXTURES}/extensions64.exe)
                set_tests_properties(native_vulkan_queued_extensions_x64 PROPERTIES TIMEOUT 30)
                add_custom_command(OUTPUT ${VULKAN_FIXTURES}/mapped-range64.exe
                    COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -mno-stack-arg-probe
                        -idirafter ${Vulkan_INCLUDE_DIRS}
                        -Wl,--entry,raven_entry,--image-base,0x18e000000
                        -o ${VULKAN_FIXTURES}/mapped-range64.exe ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan_mapped_range_client.c
                        ${VULKAN_FIXTURES}/vulkan.a
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan_mapped_range_client.c ${VULKAN_FIXTURES}/vulkan.a VERBATIM)
                add_custom_target(vulkan_mapped_range64_fixture ALL DEPENDS ${VULKAN_FIXTURES}/mapped-range64.exe)
                add_dependencies(vulkan_mapped_range64_fixture vulkan_import64)
                add_test(NAME native_vulkan_mapped_range_x64 COMMAND raven --run-process --execution=native ${VULKAN_FIXTURES}/mapped-range64.exe)
                set_tests_properties(native_vulkan_mapped_range_x64 PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 " FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-")
                if(RAVEN_LAVAPIPE_ICD)
                    add_custom_command(OUTPUT ${VULKAN_FIXTURES}/fresh-map64.exe
                        COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -mno-stack-arg-probe
                            -idirafter ${Vulkan_INCLUDE_DIRS}
                            -Wl,--entry,raven_entry,--image-base,0x18e000000
                            -o ${VULKAN_FIXTURES}/fresh-map64.exe ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan_fresh_map_client.c
                            ${VULKAN_FIXTURES}/vulkan.a
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan_fresh_map_client.c ${VULKAN_FIXTURES}/vulkan.a VERBATIM)
                    add_custom_target(vulkan_fresh_map64_fixture ALL DEPENDS ${VULKAN_FIXTURES}/fresh-map64.exe)
                    add_dependencies(vulkan_fresh_map64_fixture vulkan_import64)
                    # Lavapipe carves its allocations from one file, so a new allocation can hold bytes a freed one held. Its mappings
                    # can be shared with the guest: RAVEN_VULKAN_SHADOW takes the shadow path NVIDIA's mappings need.
                    add_test(NAME native_vulkan_fresh_map_x64 COMMAND raven --run-process --execution=native ${VULKAN_FIXTURES}/fresh-map64.exe)
                    set_tests_properties(native_vulkan_fresh_map_x64 PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-" ENVIRONMENT "VK_DRIVER_FILES=${RAVEN_LAVAPIPE_ICD};LP_NUM_THREADS=2;RAVEN_VULKAN_SHADOW=1")
                endif()
                # Lavapipe's host-visible memory is all coherent: the runtime treats it as not, so the flushes and invalidations it sends
                # for such memory reach the validation layer.
                if(RAVEN_LAVAPIPE_ICD AND RAVEN_VULKAN_VALIDATION_LAYER)
                    add_test(NAME native_vulkan_noncoherent_range_x64 COMMAND raven --run-process --execution=native ${VULKAN_FIXTURES}/mapped-range64.exe)
                    set_tests_properties(native_vulkan_noncoherent_range_x64 PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-"
                        ENVIRONMENT "VK_DRIVER_FILES=${RAVEN_LAVAPIPE_ICD};LP_NUM_THREADS=2;VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation;RAVEN_VULKAN_NONCOHERENT=1")
                endif()
                # The Vulkan bridge keeps the swap chains of the present tests itself: the validation layer, where it is installed, checks
                # what the bridge does with the device.
                set(RAVEN_PRESENT_VALIDATION "")
                if(RAVEN_VULKAN_VALIDATION_LAYER)
                    set(RAVEN_PRESENT_VALIDATION VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation)
                endif()
                # A swap chain over a window nobody has shown presents at once and is lost once the window is shown.
                add_custom_command(OUTPUT ${VULKAN_FIXTURES}/hidden-present64.exe
                    COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -mno-stack-arg-probe
                        -idirafter ${Vulkan_INCLUDE_DIRS}
                        -Wl,--entry,raven_entry,--image-base,0x18e000000
                        -o ${VULKAN_FIXTURES}/hidden-present64.exe ${PROJECT_SOURCE_DIR}/testdata/native_cpu/hidden_present_client.c
                        ${VULKAN_FIXTURES}/vulkan.a -luser32 -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_cpu/hidden_present_client.c ${VULKAN_FIXTURES}/vulkan.a VERBATIM)
                # Threads that record command buffers at once, each from a pool of its own: the recording is answered beside the turn.
                if(Python3_Interpreter_FOUND)
                    add_custom_command(OUTPUT ${VULKAN_FIXTURES}/parallel-vulkan64.exe
                        COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -mno-stack-arg-probe
                            -idirafter ${Vulkan_INCLUDE_DIRS}
                            -Wl,--entry,raven_entry,--image-base,0x18e000000
                            -o ${VULKAN_FIXTURES}/parallel-vulkan64.exe ${PROJECT_SOURCE_DIR}/testdata/native_cpu/parallel_vulkan_client.c
                            ${VULKAN_FIXTURES}/vulkan.a -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_cpu/parallel_vulkan_client.c ${VULKAN_FIXTURES}/vulkan.a VERBATIM)
                    add_custom_target(vulkan_parallel64_fixture ALL DEPENDS ${VULKAN_FIXTURES}/parallel-vulkan64.exe)
                    add_dependencies(vulkan_parallel64_fixture vulkan_import64)
                    add_test(NAME native_parallel_vulkan_x64 COMMAND ${Python3_EXECUTABLE}
                        ${PROJECT_SOURCE_DIR}/scripts/native-parallel-cycles.py $<TARGET_FILE:raven> ${VULKAN_FIXTURES}/parallel-vulkan64.exe
                        --beside vkCmdFillBuffer,vkCmdPipelineBarrier,vkBeginCommandBuffer,vkEndCommandBuffer,vkResetCommandBuffer)
                    set_tests_properties(native_parallel_vulkan_x64 PROPERTIES TIMEOUT 120 FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-"
                        ENVIRONMENT "RAVEN_PARALLEL=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/parallel-vulkan-x64-prefix")
                    # A thread that submits and signals a timeline semaphore and one that waits for it, as Direct3D over Vulkan hands its
                    # frames on: submitting, resetting the pool and the waits are answered beside the turn too.
                    add_custom_command(OUTPUT ${VULKAN_FIXTURES}/parallel-vulkan-queue64.exe
                        COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -mno-stack-arg-probe
                            -idirafter ${Vulkan_INCLUDE_DIRS}
                            -Wl,--entry,raven_entry,--image-base,0x18e000000
                            -o ${VULKAN_FIXTURES}/parallel-vulkan-queue64.exe ${PROJECT_SOURCE_DIR}/testdata/native_cpu/parallel_vulkan_queue_client.c
                            ${VULKAN_FIXTURES}/vulkan.a -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_cpu/parallel_vulkan_queue_client.c ${VULKAN_FIXTURES}/vulkan.a VERBATIM)
                    add_custom_target(vulkan_parallel_queue64_fixture ALL DEPENDS ${VULKAN_FIXTURES}/parallel-vulkan-queue64.exe)
                    add_dependencies(vulkan_parallel_queue64_fixture vulkan_import64)
                    add_test(NAME native_parallel_vulkan_queue_x64 COMMAND ${Python3_EXECUTABLE}
                        ${PROJECT_SOURCE_DIR}/scripts/native-parallel-cycles.py $<TARGET_FILE:raven> ${VULKAN_FIXTURES}/parallel-vulkan-queue64.exe
                        --beside vkQueueSubmit,vkWaitSemaphores,vkResetCommandPool,vkGetSemaphoreCounterValue)
                    set_tests_properties(native_parallel_vulkan_queue_x64 PROPERTIES TIMEOUT 120 FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-"
                        ENVIRONMENT "RAVEN_PARALLEL=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/parallel-vulkan-queue-x64-prefix")
                    # In a serial process the waits reach the bridge through their served stubs, which cannot block there.
                    add_test(NAME native_vulkan_queue_serial_x64 COMMAND raven --run-process --execution=native --timeout-ms=60000
                        ${VULKAN_FIXTURES}/parallel-vulkan-queue64.exe)
                    set_tests_properties(native_vulkan_queue_serial_x64 PROPERTIES TIMEOUT 90 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-"
                        ENVIRONMENT "RAVEN_SERIAL=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/vulkan-queue-serial-x64-prefix")
                    # A GPU event one thread resets and has the device set while another spins on its status, as a Direct3D query does.
                    add_custom_command(OUTPUT ${VULKAN_FIXTURES}/event64.exe
                        COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -mno-stack-arg-probe
                            -idirafter ${Vulkan_INCLUDE_DIRS}
                            -Wl,--entry,raven_entry,--image-base,0x18e000000
                            -o ${VULKAN_FIXTURES}/event64.exe ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan_event_client.c
                            ${VULKAN_FIXTURES}/vulkan.a -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan_event_client.c ${VULKAN_FIXTURES}/vulkan.a VERBATIM)
                    add_custom_target(vulkan_event64_fixture ALL DEPENDS ${VULKAN_FIXTURES}/event64.exe)
                    add_dependencies(vulkan_event64_fixture vulkan_import64)
                    add_test(NAME native_vulkan_event_x64 COMMAND raven --run-process --execution=native --timeout-ms=60000
                        ${VULKAN_FIXTURES}/event64.exe)
                    set_tests_properties(native_vulkan_event_x64 PROPERTIES TIMEOUT 90 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-"
                        ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/vulkan-event-x64-prefix")
                endif()
                add_custom_target(vulkan_hidden_present64_fixture ALL DEPENDS ${VULKAN_FIXTURES}/hidden-present64.exe)
                add_dependencies(vulkan_hidden_present64_fixture vulkan_import64)
                add_test(NAME native_vulkan_hidden_present_x64 COMMAND raven --run-process --execution=native --timeout-ms=20000 ${VULKAN_FIXTURES}/hidden-present64.exe)
                set_tests_properties(native_vulkan_hidden_present_x64 PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-"
                    ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/hidden-present-x64-prefix;${RAVEN_PRESENT_VALIDATION}")
                # Its thousand presents and the acquires of its second thread are answered beside the turn when threads run in parallel,
                # and run again stopped at their trap in a serial process, whose served calls cannot wait.
                if(Python3_Interpreter_FOUND)
                    add_test(NAME native_vulkan_hidden_present_parallel_x64 COMMAND ${Python3_EXECUTABLE}
                        ${PROJECT_SOURCE_DIR}/scripts/native-parallel-cycles.py $<TARGET_FILE:raven> ${VULKAN_FIXTURES}/hidden-present64.exe
                        --beside vkQueuePresentKHR,vkAcquireNextImageKHR)
                    set_tests_properties(native_vulkan_hidden_present_parallel_x64 PROPERTIES TIMEOUT 120 FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-"
                        ENVIRONMENT "RAVEN_PARALLEL=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/hidden-present-parallel-x64-prefix")
                endif()
                add_test(NAME native_vulkan_hidden_present_serial_x64 COMMAND raven --run-process --execution=native --timeout-ms=20000 ${VULKAN_FIXTURES}/hidden-present64.exe)
                set_tests_properties(native_vulkan_hidden_present_serial_x64 PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-"
                    ENVIRONMENT "RAVEN_SERIAL=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/hidden-present-serial-x64-prefix;${RAVEN_PRESENT_VALIDATION}")
                add_custom_command(OUTPUT ${VULKAN_FIXTURES}/foreign-present64.exe
                    COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -mno-stack-arg-probe
                        -idirafter ${Vulkan_INCLUDE_DIRS}
                        -Wl,--entry,raven_entry,--image-base,0x18e000000
                        -o ${VULKAN_FIXTURES}/foreign-present64.exe ${PROJECT_SOURCE_DIR}/testdata/native_cpu/foreign_present_client.c
                        ${VULKAN_FIXTURES}/vulkan.a -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_cpu/foreign_present_client.c ${VULKAN_FIXTURES}/vulkan.a VERBATIM)
                add_custom_target(vulkan_foreign64_fixture ALL DEPENDS ${VULKAN_FIXTURES}/foreign-present64.exe)
                add_dependencies(vulkan_foreign64_fixture vulkan_import64)
                add_executable(foreign_present_test graphics/foreign_present_test.cpp)
                target_link_libraries(foreign_present_test PRIVATE raven_cpu)
                add_dependencies(foreign_present_test vulkan_foreign64_fixture raven-bootstrap)
                add_test(NAME native_vulkan_foreign_present_x64 COMMAND foreign_present_test
                    $<TARGET_FILE:raven-bootstrap> ${VULKAN_FIXTURES}/foreign-present64.exe)
                # A prefix of its own keeps its window records apart from the other tests that publish windows.
                set_tests_properties(native_vulkan_foreign_present_x64 PROPERTIES TIMEOUT 60 FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-"
                    ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/foreign-present-x64-prefix;${RAVEN_PRESENT_VALIDATION}")
                if(TARGET raven-vulkan-linux)
                    add_dependencies(foreign_present_test raven-vulkan-linux)
                    add_test(NAME native_vulkan_foreign_present_inprocess_x64 COMMAND foreign_present_test
                        $<TARGET_FILE:raven-bootstrap> ${VULKAN_FIXTURES}/foreign-present64.exe)
                    set_tests_properties(native_vulkan_foreign_present_inprocess_x64 PROPERTIES TIMEOUT 60
                        FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-"
                        ENVIRONMENT "RAVEN_VULKAN_INPROCESS=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/foreign-present-inprocess-x64-prefix")
                endif()
                add_custom_command(OUTPUT ${VULKAN_FIXTURES}/descriptor-buffer64.exe
                    COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -mno-stack-arg-probe
                        -idirafter ${Vulkan_INCLUDE_DIRS} -I${PROJECT_SOURCE_DIR}/testdata/native_cpu
                        -Wl,--entry,raven_entry,--image-base,0x18e000000
                        -o ${VULKAN_FIXTURES}/descriptor-buffer64.exe ${PROJECT_SOURCE_DIR}/testdata/native_cpu/descriptor_buffer_client.c
                        ${VULKAN_FIXTURES}/vulkan.a
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_cpu/descriptor_buffer_client.c
                        ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan_compute_spirv.h ${VULKAN_FIXTURES}/vulkan.a VERBATIM)
                add_custom_target(vulkan_descriptor64_fixture ALL DEPENDS ${VULKAN_FIXTURES}/descriptor-buffer64.exe)
                add_dependencies(vulkan_descriptor64_fixture vulkan_import64)
                add_test(NAME native_vulkan_descriptor_buffer_x64 COMMAND raven --run-process --execution=native ${VULKAN_FIXTURES}/descriptor-buffer64.exe)
                set_tests_properties(native_vulkan_descriptor_buffer_x64 PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 " FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-")
                # The same programs with their Vulkan calls run in their own process, one guest thread at a time and in parallel.
                if(TARGET raven-vulkan-linux)
                    foreach(fixture client extensions mapped-range descriptor-buffer parallel-vulkan hidden-present)
                        set(fixture_file ${fixture}64.exe)
                        if(fixture STREQUAL client)
                            set(fixture_file client.exe)
                        endif()
                        foreach(threads serial parallel)
                            string(TOUPPER ${threads} threads_setting)
                            add_test(NAME native_vulkan_inprocess_${fixture}_${threads}_x64
                                COMMAND raven --run-process --execution=native --timeout-ms=60000 ${VULKAN_FIXTURES}/${fixture_file})
                            set_tests_properties(native_vulkan_inprocess_${fixture}_${threads}_x64 PROPERTIES TIMEOUT 90
                                ENVIRONMENT "RAVEN_VULKAN_INPROCESS=1;RAVEN_${threads_setting}=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/inprocess-${fixture}-${threads}-prefix"
                                PASS_REGULAR_EXPRESSION "Vulkan in the program's process: [1-9][0-9]* commands.*Native entry returned 0 "
                                FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-")
                        endforeach()
                    endforeach()
                endif()
                if(TARGET vulkan_thunk32_generated)
                    find_program(RAVEN_DLLTOOL32 i686-w64-mingw32-dlltool)
                    if(RAVEN_DLLTOOL32)
                        add_custom_command(OUTPUT ${VULKAN_FIXTURES}/vulkan32.a
                            COMMAND ${CMAKE_COMMAND} -E make_directory ${VULKAN_FIXTURES}
                            COMMAND ${RAVEN_DLLTOOL32} --kill-at -d ${VULKAN_GENERATED_DIR}/vulkan_thunk32_exports.def -l ${VULKAN_FIXTURES}/vulkan32.a
                            DEPENDS ${VULKAN_GENERATED_DIR}/vulkan_thunk32_exports.def VERBATIM)
                        add_custom_target(vulkan_import32 DEPENDS ${VULKAN_FIXTURES}/vulkan32.a)
                        add_custom_command(OUTPUT ${VULKAN_FIXTURES}/foreign-present32.exe
                            COMMAND ${RAVEN_MINGW32_VULKAN} -minline-all-stringops -O2 -nostdlib -fno-stack-protector -mno-stack-arg-probe
                                -I${VULKAN_GENERATED_DIR}/mingw-include
                                -Wl,--entry,_raven_entry,--image-base,0x400000
                                -o ${VULKAN_FIXTURES}/foreign-present32.exe ${PROJECT_SOURCE_DIR}/testdata/native_cpu/foreign_present_client.c
                                ${VULKAN_FIXTURES}/vulkan32.a -lkernel32
                            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_cpu/foreign_present_client.c ${VULKAN_FIXTURES}/vulkan32.a VERBATIM)
                        add_custom_target(vulkan_foreign32_fixture ALL DEPENDS ${VULKAN_FIXTURES}/foreign-present32.exe)
                        add_dependencies(vulkan_foreign32_fixture vulkan_import32)
                        add_dependencies(foreign_present_test vulkan_foreign32_fixture)
                        add_test(NAME native_vulkan_foreign_present_x32 COMMAND foreign_present_test
                            $<TARGET_FILE:raven-bootstrap> ${VULKAN_FIXTURES}/foreign-present32.exe)
                        # A prefix of its own keeps its window records apart from the other tests that publish windows.
                        set_tests_properties(native_vulkan_foreign_present_x32 PROPERTIES TIMEOUT 60 FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-"
                            ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/foreign-present-x32-prefix;${RAVEN_PRESENT_VALIDATION}")
                        add_custom_command(OUTPUT ${VULKAN_FIXTURES}/descriptor-buffer32.exe
                            COMMAND ${RAVEN_MINGW32_VULKAN} -minline-all-stringops -O2 -nostdlib -fno-stack-protector -mno-stack-arg-probe
                                -I${VULKAN_GENERATED_DIR}/mingw-include -I${PROJECT_SOURCE_DIR}/testdata/native_cpu
                                -Wl,--entry,_raven_entry,--image-base,0x400000
                                -o ${VULKAN_FIXTURES}/descriptor-buffer32.exe ${PROJECT_SOURCE_DIR}/testdata/native_cpu/descriptor_buffer_client.c
                                ${VULKAN_FIXTURES}/vulkan32.a
                            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_cpu/descriptor_buffer_client.c
                                ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan_compute_spirv.h ${VULKAN_FIXTURES}/vulkan32.a VERBATIM)
                        add_custom_target(vulkan_descriptor32_fixture ALL DEPENDS ${VULKAN_FIXTURES}/descriptor-buffer32.exe)
                        add_dependencies(vulkan_descriptor32_fixture vulkan_import32)
                        add_test(NAME native_vulkan_descriptor_buffer_x32 COMMAND raven --run-process --execution=native ${VULKAN_FIXTURES}/descriptor-buffer32.exe)
                        set_tests_properties(native_vulkan_descriptor_buffer_x32 PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 " FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-")
                        add_custom_command(OUTPUT ${VULKAN_FIXTURES}/extensions32.exe
                            COMMAND ${RAVEN_MINGW32_VULKAN} -minline-all-stringops -O2 -nostdlib -fno-stack-protector -mno-stack-arg-probe
                                -I${VULKAN_GENERATED_DIR}/mingw-include -I${PROJECT_SOURCE_DIR}/testdata/native_cpu
                                -Wl,--entry,_raven_entry,--image-base,0x400000
                                -o ${VULKAN_FIXTURES}/extensions32.exe ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan_extensions_client.c
                                ${VULKAN_FIXTURES}/vulkan32.a
                            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan_extensions_client.c
                                ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan_compute_spirv.h ${VULKAN_FIXTURES}/vulkan32.a VERBATIM)
                        add_custom_target(vulkan_extensions32_fixture ALL DEPENDS ${VULKAN_FIXTURES}/extensions32.exe)
                        add_dependencies(vulkan_extensions32_fixture vulkan_import32)
                        add_test(NAME native_vulkan_extensions_x32 COMMAND raven --run-process --execution=native ${VULKAN_FIXTURES}/extensions32.exe)
                        set_tests_properties(native_vulkan_extensions_x32 PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 " FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-")
                        add_custom_command(OUTPUT ${VULKAN_FIXTURES}/mapped-range32.exe
                            COMMAND ${RAVEN_MINGW32_VULKAN} -minline-all-stringops -O2 -nostdlib -fno-stack-protector -mno-stack-arg-probe
                                -I${VULKAN_GENERATED_DIR}/mingw-include
                                -Wl,--entry,_raven_entry,--image-base,0x400000
                                -o ${VULKAN_FIXTURES}/mapped-range32.exe ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan_mapped_range_client.c
                                ${VULKAN_FIXTURES}/vulkan32.a
                            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_cpu/vulkan_mapped_range_client.c ${VULKAN_FIXTURES}/vulkan32.a VERBATIM)
                        add_custom_target(vulkan_mapped_range32_fixture ALL DEPENDS ${VULKAN_FIXTURES}/mapped-range32.exe)
                        add_dependencies(vulkan_mapped_range32_fixture vulkan_import32)
                        add_test(NAME native_vulkan_mapped_range_x32 COMMAND raven --run-process --execution=native ${VULKAN_FIXTURES}/mapped-range32.exe)
                        set_tests_properties(native_vulkan_mapped_range_x32 PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 " FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-")
                        if(RAVEN_LAVAPIPE_ICD AND RAVEN_VULKAN_VALIDATION_LAYER)
                            add_test(NAME native_vulkan_noncoherent_range_x32 COMMAND raven --run-process --execution=native ${VULKAN_FIXTURES}/mapped-range32.exe)
                            set_tests_properties(native_vulkan_noncoherent_range_x32 PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                                FAIL_REGULAR_EXPRESSION "Validation Error:|VUID-"
                                ENVIRONMENT "VK_DRIVER_FILES=${RAVEN_LAVAPIPE_ICD};LP_NUM_THREADS=2;VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation;RAVEN_VULKAN_NONCOHERENT=1")
                        endif()
                    endif()
                endif()
            endif()
        endif()
        set(CALLBACK_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/callback-fixtures)
        set(CALLBACK_SOURCES ${PROJECT_SOURCE_DIR}/testdata/native_cpu)
        add_custom_command(OUTPUT ${CALLBACK_FIXTURES}/ravenprobe.dll ${CALLBACK_FIXTURES}/probe.a
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CALLBACK_FIXTURES}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -shared -fno-stack-protector
                -Wl,--entry,0,--image-base,0x183000000
                -Wl,--out-implib,${CALLBACK_FIXTURES}/probe.a
                -o ${CALLBACK_FIXTURES}/ravenprobe.dll
                ${CALLBACK_SOURCES}/callback_probe.c ${CALLBACK_SOURCES}/callback_probe.def
            DEPENDS ${CALLBACK_SOURCES}/callback_probe.c ${CALLBACK_SOURCES}/callback_probe.def
            VERBATIM)
        add_custom_command(OUTPUT ${CALLBACK_FIXTURES}/client.exe
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x184000000
                -o ${CALLBACK_FIXTURES}/client.exe ${CALLBACK_SOURCES}/callback_client.c ${CALLBACK_FIXTURES}/probe.a
            DEPENDS ${CALLBACK_SOURCES}/callback_client.c ${CALLBACK_FIXTURES}/probe.a
            VERBATIM)
        add_custom_target(callback_pe_fixtures DEPENDS ${CALLBACK_FIXTURES}/client.exe ${CALLBACK_FIXTURES}/ravenprobe.dll)
        add_executable(callback_fixture_test cpu/callback_fixture_test.cpp)
        target_link_libraries(callback_fixture_test PRIVATE raven_cpu)
        add_dependencies(callback_fixture_test callback_pe_fixtures raven-bootstrap)
        add_test(NAME compiled_callback_contract COMMAND callback_fixture_test $<TARGET_FILE:raven-bootstrap>
            ${CALLBACK_FIXTURES}/client.exe ${CALLBACK_FIXTURES}/ravenprobe.dll)
        set_tests_properties(compiled_callback_contract PROPERTIES TIMEOUT 15)

        add_custom_command(OUTPUT ${CALLBACK_FIXTURES}/kernel32.dll ${CALLBACK_FIXTURES}/environment.a
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -shared -fno-stack-protector
                -Wl,--entry,0,--image-base,0x186000000
                -Wl,--out-implib,${CALLBACK_FIXTURES}/environment.a
                -o ${CALLBACK_FIXTURES}/kernel32.dll
                ${CALLBACK_SOURCES}/environment_probe.c ${CALLBACK_SOURCES}/environment_probe.def
            DEPENDS ${CALLBACK_SOURCES}/environment_probe.c ${CALLBACK_SOURCES}/environment_probe.def
            VERBATIM)
        add_custom_command(OUTPUT ${CALLBACK_FIXTURES}/environment.exe
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x185000000
                -o ${CALLBACK_FIXTURES}/environment.exe ${CALLBACK_SOURCES}/environment_client.c
                ${CALLBACK_FIXTURES}/environment.a
            DEPENDS ${CALLBACK_SOURCES}/environment_client.c ${CALLBACK_FIXTURES}/environment.a
            VERBATIM)
        add_custom_command(OUTPUT ${CALLBACK_FIXTURES}/api_loop.exe
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x187000000
                -o ${CALLBACK_FIXTURES}/api_loop.exe ${CALLBACK_SOURCES}/api_loop.c ${CALLBACK_FIXTURES}/environment.a
            DEPENDS ${CALLBACK_SOURCES}/api_loop.c ${CALLBACK_FIXTURES}/environment.a
            VERBATIM)
        add_custom_target(environment_pe_fixtures DEPENDS ${CALLBACK_FIXTURES}/environment.exe
            ${CALLBACK_FIXTURES}/kernel32.dll ${CALLBACK_FIXTURES}/api_loop.exe)
        add_executable(environment_test nt/environment_test.cpp)
        target_link_libraries(environment_test PRIVATE raven_cpu)
        add_dependencies(environment_test environment_pe_fixtures raven-bootstrap)
        add_test(NAME native_environment_contract COMMAND environment_test $<TARGET_FILE:raven-bootstrap>
            ${CALLBACK_FIXTURES}/environment.exe ${CALLBACK_FIXTURES}/kernel32.dll)
        set_tests_properties(native_environment_contract PROPERTIES TIMEOUT 15)
        add_test(NAME native_process_cli COMMAND raven --run-process --execution=native ${CALLBACK_FIXTURES}/environment.exe)
        set_tests_properties(native_process_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")

        set(MODULE_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/module-fixtures)
        set(LOADER_SOURCES ${PROJECT_SOURCE_DIR}/testdata/native_loader)
        add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/arguments.exe
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x18e000000
                -o ${CMAKE_CURRENT_BINARY_DIR}/arguments.exe ${LOADER_SOURCES}/arguments_client.c -lkernel32
            DEPENDS ${LOADER_SOURCES}/arguments_client.c VERBATIM)
        add_custom_target(arguments_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/arguments.exe)
        add_test(NAME native_guest_arguments_cli COMMAND raven --run-process --execution=native
            ${CMAKE_CURRENT_BINARY_DIR}/arguments.exe -- "" plain "with space" "a\"b" "C:\\tail\\" --)
        set_tests_properties(native_guest_arguments_cli PROPERTIES TIMEOUT 15)
        # Kernel contract fixtures check their own results and return a distinct non-zero code for each failed expectation.
        find_program(RAVEN_CLANG clang)
        find_package(Python3 COMPONENTS Interpreter QUIET)
        function(raven_kernel_fixture name source base libraries)
            set(output ${CMAKE_CURRENT_BINARY_DIR}/${name}.exe)
            add_custom_command(OUTPUT ${output}
                COMMAND ${RAVEN_MINGW64} -O1 -nostdlib -fno-stack-protector -fno-builtin -mno-stack-arg-probe
                    -Wl,--entry,raven_entry,--image-base,${base}
                    -o ${output} ${LOADER_SOURCES}/${source} ${libraries}
                DEPENDS ${LOADER_SOURCES}/${source} VERBATIM)
            add_custom_target(${name}_fixture ALL DEPENDS ${output})
        endfunction()
        raven_kernel_fixture(kernel-file kernel_files_client.c 0x1b1000000 "-lkernel32")
        raven_kernel_fixture(kernel-ansi kernel_ansi_client.c 0x1b5000000 "-lkernel32;-ladvapi32")
        # A game's import of XInput 1.3 by number (xinput_ordinal_client.c), through an import library that names the numbers alone.
        if(RAVEN_DLLTOOL)
            add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/xinput-ordinal.exe
                COMMAND ${RAVEN_DLLTOOL} -d ${LOADER_SOURCES}/xinput1_3_ordinals.def -l ${CMAKE_CURRENT_BINARY_DIR}/xinput1_3_ordinals.a
                COMMAND ${RAVEN_MINGW64} -O1 -nostdlib -fno-stack-protector -fno-builtin -mno-stack-arg-probe -Wl,--entry,raven_entry,--image-base,0x1d3000000
                    -o ${CMAKE_CURRENT_BINARY_DIR}/xinput-ordinal.exe ${LOADER_SOURCES}/xinput_ordinal_client.c ${CMAKE_CURRENT_BINARY_DIR}/xinput1_3_ordinals.a -lkernel32
                DEPENDS ${LOADER_SOURCES}/xinput_ordinal_client.c ${LOADER_SOURCES}/xinput1_3_ordinals.def VERBATIM)
            add_custom_target(xinput_ordinal_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/xinput-ordinal.exe)
            add_test(NAME native_xinput_ordinals COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/xinput-ordinal.exe)
            set_tests_properties(native_xinput_ordinals PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/test-prefixes/native_xinput_ordinals)
        endif()
        # The same import from a 32-bit game, whose names carry the stdcall argument size.
        find_program(RAVEN_DLLTOOL32 i686-w64-mingw32-dlltool)
        if(RAVEN_MINGW32 AND RAVEN_DLLTOOL32)
            add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/xinput-ordinal32.exe
                COMMAND ${RAVEN_DLLTOOL32} -k -d ${LOADER_SOURCES}/xinput1_3_ordinals32.def -l ${CMAKE_CURRENT_BINARY_DIR}/xinput1_3_ordinals32.a
                COMMAND ${RAVEN_MINGW32} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,_raven_entry,--no-insert-timestamp
                    -o ${CMAKE_CURRENT_BINARY_DIR}/xinput-ordinal32.exe ${LOADER_SOURCES}/xinput_ordinal_client.c ${CMAKE_CURRENT_BINARY_DIR}/xinput1_3_ordinals32.a -lkernel32
                DEPENDS ${LOADER_SOURCES}/xinput_ordinal_client.c ${LOADER_SOURCES}/xinput1_3_ordinals32.def VERBATIM)
            add_custom_target(xinput_ordinal32_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/xinput-ordinal32.exe)
            add_test(NAME native_x86_xinput_ordinals COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/xinput-ordinal32.exe)
            set_tests_properties(native_x86_xinput_ordinals PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/test-prefixes/native_x86_xinput_ordinals)
        endif()
        # Names in folders the runtime has read are found without looking at the folder again: the hot path's 20000 lookups check it
        # a handful of times, and changes made under one spelling are seen under another at once.
        raven_kernel_fixture(path-case path_case_client.c 0x1b5000000 "-lkernel32")
        # Java's runtime commits the low end of a thread's stack and guards it before it runs anything.
        raven_kernel_fixture(stack-guard stack_guard_client.c 0x1fd000000 "-lkernel32")
        add_test(NAME native_stack_guard COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/stack-guard.exe)
        set_tests_properties(native_stack_guard PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        # The dump asked for while one thread waits must name, for a guest task, the call it is blocked in and where its code made it.
        raven_kernel_fixture(thread-dump thread_dump_client.c 0x1fe000000 "-lkernel32")
        add_test(NAME native_thread_dump COMMAND sh -c "trigger=\"$2.trigger\"; : > \"$trigger\"; (sleep 2; touch \"$trigger\") & RAVEN_DUMP_THREADS_ON=\"$trigger\" \"$1\" --run-process --execution=native --timeout-ms=20000 \"$2\" 2>&1; wait; rm -f \"$trigger\"" dump $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/thread-dump.exe)
        set_tests_properties(native_thread_dump PROPERTIES TIMEOUT 60
            PASS_REGULAR_EXPRESSION "task syscall [0-9]+ \\([0-9a-f ]+\\) in [^ ]+ at [^ ]+ sp [0-9a-f]+.*Native entry returned 0 ")
        add_test(NAME native_path_case COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/path-case.exe)
        set_tests_properties(native_path_case PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
            ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/path-case-prefix")
        add_test(NAME native_path_folder_checks COMMAND raven --run-process --execution=native --stdio=inherit --timeout-ms=120000
            ${CMAKE_CURRENT_BINARY_DIR}/hotpath.exe)
        set_tests_properties(native_path_folder_checks PROPERTIES TIMEOUT 150 PASS_REGULAR_EXPRESSION "paths: folders checked [0-9]+ times"
            FAIL_REGULAR_EXPRESSION "paths: folders checked [0-9][0-9][0-9][0-9]+ times;hotpath failed"
            ENVIRONMENT "RAVEN_TRACE_PATHS=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/folder-checks-prefix")
        raven_kernel_fixture(kernel-threads kernel_threads_client.c 0x1b2000000 "-lkernel32")
        raven_kernel_fixture(served-semaphore served_semaphore_client.c 0x1b8000000 "-lkernel32")
        # A run whose threads all wait past its time limit ends at that limit.
        raven_kernel_fixture(timeout-waits timeout_waits_client.c 0x1b8000000 "-lkernel32")
        add_test(NAME native_timeout_waits COMMAND raven --run-process --execution=native --timeout-ms=2000
            ${CMAKE_CURRENT_BINARY_DIR}/timeout-waits.exe)
        set_tests_properties(native_timeout_waits PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "native entry timed out"
            ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/timeout-waits-prefix")
        foreach(mode default parallel table)
            add_test(NAME native_served_semaphore_${mode} COMMAND raven --run-process --execution=native
                ${CMAKE_CURRENT_BINARY_DIR}/served-semaphore.exe)
            set_tests_properties(native_served_semaphore_${mode} PROPERTIES TIMEOUT 30
                PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/served-semaphore-prefix-${mode}")
        endforeach()
        set_property(TEST native_served_semaphore_parallel APPEND PROPERTY ENVIRONMENT RAVEN_PARALLEL=1)
        set_property(TEST native_served_semaphore_table APPEND PROPERTY ENVIRONMENT RAVEN_NTSYNC=0)
        raven_kernel_fixture(api-hook api_hook_client.c 0x1b6000000 "-lkernel32;-luser32")
        # GdiAlphaBlend between 32-bit surfaces, and the time a window-sized blend may take.
        raven_kernel_fixture(alpha-blend alpha_blend_client.c 0x1c1000000 "-lkernel32;-lgdi32")
        add_test(NAME native_alpha_blend COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/alpha-blend.exe)
        set_tests_properties(native_alpha_blend PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        # The AVX part of a thread's state in its context, which the .NET runtime asks for before it uses the code compiled ahead for AVX2.
        raven_kernel_fixture(xstate-context xstate_context_client.c 0x1c0000000 "-lkernel32")
        add_test(NAME native_xstate_context COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/xstate-context.exe)
        set_tests_properties(native_xstate_context PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        raven_kernel_fixture(guest-answers guest_answers_client.c 0x1bf000000 "-lkernel32;-luser32;-lole32")
        foreach(mode default parallel)
            add_test(NAME native_guest_answers_${mode} COMMAND raven --run-process --execution=native
                ${CMAKE_CURRENT_BINARY_DIR}/guest-answers.exe)
            set_tests_properties(native_guest_answers_${mode} PROPERTIES TIMEOUT 30
                PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/guest-answers-prefix-${mode}")
        endforeach()
        set_property(TEST native_guest_answers_parallel APPEND PROPERTY ENVIRONMENT RAVEN_PARALLEL=1)
        # The fixed measure of calls into the system (see call_bench_client.c); the test runs it short, to check that it runs at all.
        raven_kernel_fixture(call-bench call_bench_client.c 0x1e4000000 "-lkernel32;-luser32")
        foreach(mode default parallel)
            add_test(NAME native_call_bench_${mode} COMMAND raven --run-process --execution=native
                "--command-line=call-bench.exe short" ${CMAKE_CURRENT_BINARY_DIR}/call-bench.exe)
            set_tests_properties(native_call_bench_${mode} PROPERTIES TIMEOUT 60
                PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/call-bench-prefix-${mode}")
        endforeach()
        set_property(TEST native_call_bench_parallel APPEND PROPERTY ENVIRONMENT RAVEN_PARALLEL=1)
        # With the guest's system calls filtered, a parallel guest waiting in its stub maps memory for the runtime itself, so VirtualAlloc
        # is answered without stopping it (memory_beside_client.c).
        raven_kernel_fixture(memory-beside memory_beside_client.c 0x1e6000000 "-lkernel32")
        add_test(NAME native_memory_beside COMMAND raven --run-process --execution=native --timeout-ms=30000
            ${CMAKE_CURRENT_BINARY_DIR}/memory-beside.exe)
        set_tests_properties(native_memory_beside PROPERTIES TIMEOUT 45
            PASS_REGULAR_EXPRESSION "profile: frequent [(]call[)] VirtualAlloc "
            FAIL_REGULAR_EXPRESSION "Native entry returned [1-9]|unhandled exception|[(]stop[)] VirtualAlloc "
            ENVIRONMENT "RAVEN_PARALLEL=1;RAVEN_SECCOMP=1;RAVEN_PROFILE=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/memory-beside-prefix")
        # A heap's reservations are mapped by the host too, so a buffer there is written to a file without being copied out of the guest
        # (shared_reservation_client.c).
        raven_kernel_fixture(shared-reservation shared_reservation_client.c 0x2e5000000 "-lkernel32")
        add_test(NAME native_shared_reservation COMMAND raven --run-process --execution=native --timeout-ms=30000
            ${CMAKE_CURRENT_BINARY_DIR}/shared-reservation.exe)
        set_tests_properties(native_shared_reservation PROPERTIES TIMEOUT 45
            PASS_REGULAR_EXPRESSION "cycles: +WriteFile +2 calls .* copies +0 "
            FAIL_REGULAR_EXPRESSION "Native entry returned [1-9]|unhandled exception"
            ENVIRONMENT "RAVEN_PARALLEL=1;RAVEN_CYCLES=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/shared-reservation-prefix")
        # Calls Windows answers in user mode, LocalAlloc's among them, are answered by the guest RTL and never reach the runtime
        # (guest_rtl_calls_client.c).
        raven_kernel_fixture(guest-rtl-calls guest_rtl_calls_client.c 0x1e7000000 "-lkernel32;-lntdll")
        add_test(NAME native_guest_rtl_calls COMMAND raven --run-process --execution=native --timeout-ms=30000
            ${CMAKE_CURRENT_BINARY_DIR}/guest-rtl-calls.exe)
        set_tests_properties(native_guest_rtl_calls PROPERTIES TIMEOUT 45
            PASS_REGULAR_EXPRESSION "Native entry returned 0 "
            FAIL_REGULAR_EXPRESSION "profile: [^\n]*(LocateXStateFeature|RtlGrowFunctionTable|Local[A-Z]|Global[A-Z])"
            ENVIRONMENT "RAVEN_PROFILE=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/guest-rtl-calls-prefix")
        # The tests of waits run in a third mode, table, on the host's own table of objects even where /dev/ntsync opens, so both ways of
        # keeping kernel objects are tested on a machine that has the kernel's.
        # Waking the threads that wait on an address goes beside the turn in parallel mode, and no wake is lost (address_beside_client.c).
        raven_kernel_fixture(address-beside address_beside_client.c 0x1e8000000 "-lkernel32;-lsynchronization")
        foreach(mode default parallel table)
            add_test(NAME native_address_beside_${mode} COMMAND raven --run-process --execution=native --timeout-ms=60000
                ${CMAKE_CURRENT_BINARY_DIR}/address-beside.exe)
            set_tests_properties(native_address_beside_${mode} PROPERTIES TIMEOUT 75 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/address-beside-prefix-${mode}")
        endforeach()
        set_property(TEST native_address_beside_parallel APPEND PROPERTY ENVIRONMENT RAVEN_PARALLEL=1 RAVEN_PROFILE=1)
        set_property(TEST native_address_beside_table APPEND PROPERTY ENVIRONMENT RAVEN_NTSYNC=0)
        # Threads that run at once wait on an address and wake each other in the guest itself, as on Windows: none of their thousands of
        # waits and wakes reaches the runtime (raven-rtl/address.c).
        add_test(NAME native_address_guest_x64 COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-parallel-cycles.py
            $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/address-beside.exe
            --guest RtlWaitOnAddress,RtlWakeAddressSingle,RtlWakeAddressAll,RavenRuntimeWaitOnAddress,RavenRuntimeWakeAddressSingle,RavenRuntimeWakeAddressAll)
        set_tests_properties(native_address_guest_x64 PROPERTIES TIMEOUT 120
            ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/address-guest-prefix;RAVEN_PARALLEL=1")
        # Two threads hand a turn back and forth through condition variables under a slim lock, a shared hold of it and a critical section,
        # and a sleep nobody wakes times out (condition_beside_client.c). In parallel mode the sleeps and wakes stay off the turn: they took
        # it for every one of their thousands of calls. In a serial process a sleep reaches the address wait through its served stub, which
        # cannot block there.
        raven_kernel_fixture(condition-beside condition_beside_client.c 0x1f8000000 "-lkernel32")
        foreach(mode default parallel table serial)
            add_test(NAME native_condition_beside_${mode} COMMAND raven --run-process --execution=native --timeout-ms=60000
                ${CMAKE_CURRENT_BINARY_DIR}/condition-beside.exe)
            set_tests_properties(native_condition_beside_${mode} PROPERTIES TIMEOUT 75 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/condition-beside-prefix-${mode}")
        endforeach()
        set_property(TEST native_condition_beside_parallel APPEND PROPERTY ENVIRONMENT RAVEN_PARALLEL=1 RAVEN_PROFILE=1)
        set_property(TEST native_condition_beside_parallel PROPERTY FAIL_REGULAR_EXPRESSION
            "profile: \\(call\\) (Sleep|RtlSleep|Wake|RtlWake|RtlWaitOnAddress)[A-Za-z]* calls=[0-9][0-9][0-9]")
        set_property(TEST native_condition_beside_table APPEND PROPERTY ENVIRONMENT RAVEN_NTSYNC=0)
        set_property(TEST native_condition_beside_serial APPEND PROPERTY ENVIRONMENT RAVEN_SERIAL=1)
        # A thread made and waited for at once starts within a fraction of a millisecond, three hundred times (thread_start_client.c): one
        # whose host thread came after its maker had given the runtime up waited for the next look at every thread.
        # Threads reading the clocks at once, as a game's threads time their frames, need no turn (clock_beside_client.c).
        raven_kernel_fixture(clock-beside clock_beside_client.c 0x1f7000000 "-lkernel32")
        add_test(NAME native_clock_beside_x64 COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-parallel-cycles.py
            $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/clock-beside.exe
            --always GetSystemTimeAsFileTime,GetSystemTimePreciseAsFileTime,GetSystemTime)
        set_tests_properties(native_clock_beside_x64 PROPERTIES TIMEOUT 120
            ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/clock-beside-prefix")
        raven_kernel_fixture(thread-start thread_start_client.c 0x1f9000000 "-lkernel32")
        foreach(mode default parallel serial)
            add_test(NAME native_thread_start_${mode} COMMAND raven --run-process --execution=native --timeout-ms=60000
                ${CMAKE_CURRENT_BINARY_DIR}/thread-start.exe)
            set_tests_properties(native_thread_start_${mode} PROPERTIES TIMEOUT 75 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/thread-start-prefix-${mode}")
        endforeach()
        set_property(TEST native_thread_start_parallel APPEND PROPERTY ENVIRONMENT RAVEN_PARALLEL=1)
        set_property(TEST native_thread_start_serial APPEND PROPERTY ENVIRONMENT RAVEN_SERIAL=1)
        # An ended thread is gone once its last handle is closed, and three thousand of them leave no descriptor behind (thread_end_client.c).
        raven_kernel_fixture(thread-end thread_end_client.c 0x1fa000000 "-lkernel32")
        foreach(mode default parallel serial)
            add_test(NAME native_thread_end_${mode} COMMAND sh -c "ulimit -n 512 && exec \"$0\" \"$@\"" $<TARGET_FILE:raven> --run-process
                --execution=native --timeout-ms=120000 ${CMAKE_CURRENT_BINARY_DIR}/thread-end.exe)
            set_tests_properties(native_thread_end_${mode} PROPERTIES TIMEOUT 150 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/thread-end-prefix-${mode}")
        endforeach()
        set_property(TEST native_thread_end_parallel APPEND PROPERTY ENVIRONMENT RAVEN_PARALLEL=1)
        set_property(TEST native_thread_end_serial APPEND PROPERTY ENVIRONMENT RAVEN_SERIAL=1)
        # Suspending a running thread holds it still, nested suspensions count, and a terminated thread ends its waiters with its exit code
        # (parallel_suspend_client.c), with each way of keeping kernel objects.
        raven_kernel_fixture(parallel-suspend parallel_suspend_client.c 0x1ef000000 "-lkernel32")
        foreach(mode default parallel table)
            add_test(NAME native_suspend_terminate_${mode} COMMAND raven --run-process --execution=native --timeout-ms=60000
                ${CMAKE_CURRENT_BINARY_DIR}/parallel-suspend.exe)
            set_tests_properties(native_suspend_terminate_${mode} PROPERTIES TIMEOUT 75 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/parallel-suspend-prefix-${mode}")
        endforeach()
        set_property(TEST native_suspend_terminate_parallel APPEND PROPERTY ENVIRONMENT RAVEN_PARALLEL=1)
        set_property(TEST native_suspend_terminate_table APPEND PROPERTY ENVIRONMENT RAVEN_NTSYNC=0)
        # SetEvent and ResetEvent as the guest makes them itself where the runtime lets it (guest_events_client.c); the job on /dev/ntsync
        # checks that it did.
        raven_kernel_fixture(guest-events guest_events_client.c 0x1ef000000 "-lkernel32")
        add_test(NAME native_guest_events_x64 COMMAND raven --run-process --execution=native --timeout-ms=60000
            ${CMAKE_CURRENT_BINARY_DIR}/guest-events.exe)
        set_tests_properties(native_guest_events_x64 PROPERTIES TIMEOUT 75 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
            ENVIRONMENT "RAVEN_TRACE_GUEST_EVENTS=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/guest-events-prefix")
        # A thread stopped or ended in the middle of the sets it makes itself leaves the event usable (guest_events_stops_client.c).
        raven_kernel_fixture(guest-events-stops guest_events_stops_client.c 0x1ef000000 "-lkernel32")
        add_test(NAME native_guest_events_stops_x64 COMMAND raven --run-process --execution=native --timeout-ms=60000 --stdio=inherit
            ${CMAKE_CURRENT_BINARY_DIR}/guest-events-stops.exe)
        # Its standard output is the test's own: it prints each phase, so a run that stops shows where.
        set_tests_properties(native_guest_events_stops_x64 PROPERTIES TIMEOUT 75 PASS_REGULAR_EXPRESSION "stops: done"
            ENVIRONMENT "RAVEN_TRACE_GUEST_EVENTS=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/guest-events-stops-prefix")
        # Suspending a thread that has waited long for a completion port returns at once and holds it until it is resumed
        # (suspend_waiting_client.c).
        raven_kernel_fixture(suspend-waiting suspend_waiting_client.c 0x1ef000000 "-lkernel32")
        foreach(mode default parallel table)
            add_test(NAME native_suspend_waiting_${mode} COMMAND raven --run-process --execution=native --timeout-ms=30000
                ${CMAKE_CURRENT_BINARY_DIR}/suspend-waiting.exe)
            set_tests_properties(native_suspend_waiting_${mode} PROPERTIES TIMEOUT 45 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/suspend-waiting-prefix-${mode}")
        endforeach()
        set_property(TEST native_suspend_waiting_parallel APPEND PROPERTY ENVIRONMENT RAVEN_PARALLEL=1)
        set_property(TEST native_suspend_waiting_table APPEND PROPERTY ENVIRONMENT RAVEN_NTSYNC=0)
        # A sleep lasts its time, a thread asleep for good is suspended and ended at once, and an alertable sleep ends for its APC, however
        # the sleep is answered (sleep_beside_client.c).
        raven_kernel_fixture(sleep-beside sleep_beside_client.c 0x1ef000000 "-lkernel32")
        foreach(mode default parallel table)
            add_test(NAME native_sleep_beside_${mode} COMMAND raven --run-process --execution=native --timeout-ms=30000
                ${CMAKE_CURRENT_BINARY_DIR}/sleep-beside.exe)
            set_tests_properties(native_sleep_beside_${mode} PROPERTIES TIMEOUT 45 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/sleep-beside-prefix-${mode}")
        endforeach()
        set_property(TEST native_sleep_beside_parallel APPEND PROPERTY ENVIRONMENT RAVEN_PARALLEL=1)
        set_property(TEST native_sleep_beside_table APPEND PROPERTY ENVIRONMENT RAVEN_NTSYNC=0)
        # A thread suspended before it first ran keeps the context it starts from (suspend_new_thread_client.c).
        raven_kernel_fixture(suspend-new-thread suspend_new_thread_client.c 0x1ef000000 "-lkernel32")
        foreach(mode default parallel table)
            add_test(NAME native_suspend_new_thread_${mode} COMMAND raven --run-process --execution=native --timeout-ms=60000
                ${CMAKE_CURRENT_BINARY_DIR}/suspend-new-thread.exe)
            set_tests_properties(native_suspend_new_thread_${mode} PROPERTIES TIMEOUT 75 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/suspend-new-thread-prefix-${mode}")
        endforeach()
        set_property(TEST native_suspend_new_thread_parallel APPEND PROPERTY ENVIRONMENT RAVEN_PARALLEL=1)
        set_property(TEST native_suspend_new_thread_table APPEND PROPERTY ENVIRONMENT RAVEN_NTSYNC=0)
        # The program the comparison with Wine times (scripts/benchmark-wine.py hotpath) runs to its end here, so the figures it prints come
        # from a run that did all its work.
        add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/hotpath.exe
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,entry,--no-insert-timestamp
                -o ${CMAKE_CURRENT_BINARY_DIR}/hotpath.exe ${PROJECT_SOURCE_DIR}/testdata/benchmark/hotpath.c -lkernel32
            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/benchmark/hotpath.c VERBATIM)
        add_custom_target(hotpath_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/hotpath.exe)
        add_test(NAME native_hotpath_bench COMMAND raven --run-process --execution=native --stdio=inherit --timeout-ms=120000
            ${CMAKE_CURRENT_BINARY_DIR}/hotpath.exe)
        set_tests_properties(native_hotpath_bench PROPERTIES TIMEOUT 150 PASS_REGULAR_EXPRESSION "hotpath done"
            FAIL_REGULAR_EXPRESSION "hotpath failed" ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/hotpath-prefix")
        # The same beside the guest's tasks kept under ptrace, as before the agent served their system calls: alone on one machine and taking
        # turns, which two tests are not, as CI's shards put them on different machines.
        if(Python3_Interpreter_FOUND)
            add_test(NAME native_hotpath_compare COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-hotpath-compare.py
                $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/hotpath.exe agent: ptrace:RAVEN_PTRACE=1)
            set_tests_properties(native_hotpath_compare PROPERTIES TIMEOUT 900 RUN_SERIAL TRUE
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/hotpath-compare-prefix")
        endif()
        # A system service's export has Windows 10's bytes and, with a host thread for each guest thread, makes no system call
        # (service_entry_client.c); one thread at a time it makes the system call those bytes hold.
        raven_kernel_fixture(service-entry service_entry_client.c 0x1d9000000 "-lkernel32")
        foreach(mode parallel serial)
            add_test(NAME native_service_entry_${mode} COMMAND raven --run-process --execution=native --timeout-ms=30000
                ${CMAKE_CURRENT_BINARY_DIR}/service-entry.exe)
            set_tests_properties(native_service_entry_${mode} PROPERTIES TIMEOUT 45
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/service-entry-prefix-${mode}")
        endforeach()
        set_property(TEST native_service_entry_parallel PROPERTY PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set_property(TEST native_service_entry_parallel APPEND PROPERTY ENVIRONMENT RAVEN_PARALLEL=1)
        set_property(TEST native_service_entry_serial PROPERTY PASS_REGULAR_EXPRESSION "Native entry returned 100 ")
        set_property(TEST native_service_entry_serial APPEND PROPERTY ENVIRONMENT RAVEN_SERIAL=1)
        # RAVEN_CYCLES counts the NT services a program calls, as it does the calls through served stubs.
        if(Python3_Interpreter_FOUND)
            add_test(NAME native_syscall_cycles_x64 COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-syscall-cycles.py
                $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/hotpath.exe)
            set_tests_properties(native_syscall_cycles_x64 PROPERTIES TIMEOUT 300
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/syscall-cycles-prefix")
        endif()
        # The guest reads the tick count itself from the start of the process, not only once its clock has been running for a while.
        if(Python3_Interpreter_FOUND)
            add_test(NAME native_clock_cycles_x64 COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-clock-cycles.py
                $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/hotpath.exe)
            set_tests_properties(native_clock_cycles_x64 PROPERTIES TIMEOUT 150
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/clock-cycles-prefix")
        endif()
        # A stop, as an NT system call is, ends its host thread's looks at the served block: the program's 20000 are seen at once.
        add_test(NAME native_stop_seen_x64 COMMAND raven --run-process --execution=native --stdio=inherit --timeout-ms=120000
            ${CMAKE_CURRENT_BINARY_DIR}/hotpath.exe)
        set_tests_properties(native_stop_seen_x64 PROPERTIES TIMEOUT 150 PASS_REGULAR_EXPRESSION "stops seen late [0-9]+ times"
            FAIL_REGULAR_EXPRESSION "stops seen late [0-9][0-9][0-9][0-9]+ times;hotpath failed"
            ENVIRONMENT "RAVEN_TRACE_WAITS=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/stop-seen-prefix")
        # Event waits are ended by whoever sets the event, never found by looking at the waiting threads (event_pingpong_client.c).
        raven_kernel_fixture(event-pingpong event_pingpong_client.c 0x1f5000000 "-lkernel32")
        add_test(NAME native_event_pingpong_x64 COMMAND raven --run-process --execution=native --timeout-ms=60000
            ${CMAKE_CURRENT_BINARY_DIR}/event-pingpong.exe)
        set_tests_properties(native_event_pingpong_x64 PROPERTIES TIMEOUT 75 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
            FAIL_REGULAR_EXPRESSION "conditions looked at [0-9][0-9][0-9]+ times"
            ENVIRONMENT "RAVEN_TRACE_WAITS=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/event-pingpong-prefix")
        # A setter handing over reads the woken thread's processor time, two files of /proc, only for one that runs on without waiting again:
        # in 2000 round trips that is the exception.
        add_test(NAME native_event_handover_x64 COMMAND raven --run-process --execution=native --timeout-ms=60000
            ${CMAKE_CURRENT_BINARY_DIR}/event-pingpong.exe)
        set_tests_properties(native_event_handover_x64 PROPERTIES TIMEOUT 75 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
            FAIL_REGULAR_EXPRESSION "processor times read [0-9][0-9][0-9][0-9]+ times"
            ENVIRONMENT "RAVEN_TRACE_WAITS=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/event-handover-prefix")
        # With more than one processor a set that wakes a waiting thread needs no turn, so the round trips' sets are answered beside it. On
        # /dev/ntsync the guest makes those sets itself (guest_events.h): the runtime's way is checked with the guest leaving them to it.
        add_test(NAME native_event_set_beside_x64 COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-parallel-cycles.py
            $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/event-pingpong.exe --always SetEvent)
        set_tests_properties(native_event_set_beside_x64 PROPERTIES TIMEOUT 120
            ENVIRONMENT "RAVEN_GUEST_EVENTS=0;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/event-set-beside-prefix")
        # A setter goes on while the thread its set woke runs elsewhere, as on Windows (event_setter_goes_on_client.c).
        raven_kernel_fixture(event-setter-goes-on event_setter_goes_on_client.c 0x1f6000000 "-lkernel32")
        add_test(NAME native_event_setter_goes_on_x64 COMMAND raven --run-process --execution=native --timeout-ms=60000
            ${CMAKE_CURRENT_BINARY_DIR}/event-setter-goes-on.exe)
        set_tests_properties(native_event_setter_goes_on_x64 PROPERTIES TIMEOUT 75 RUN_SERIAL TRUE PASS_REGULAR_EXPRESSION "Native entry returned 0 "
            ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/event-setter-goes-on-prefix")
        # Of its 6000 wakes, the few a thread makes while it holds the turn anyway are served there; taking the turn for each made hundreds.
        set_property(TEST native_address_beside_parallel PROPERTY FAIL_REGULAR_EXPRESSION "profile: \\(call\\) WakeByAddress[A-Za-z]* calls=[0-9][0-9][0-9]")
        # Releasing a semaphore goes beside the turn in parallel mode, and no release is lost (semaphore_beside_client.c).
        raven_kernel_fixture(semaphore-beside semaphore_beside_client.c 0x1ea000000 "-lkernel32")
        foreach(mode default parallel table)
            add_test(NAME native_semaphore_beside_${mode} COMMAND raven --run-process --execution=native --timeout-ms=60000
                ${CMAKE_CURRENT_BINARY_DIR}/semaphore-beside.exe)
            set_tests_properties(native_semaphore_beside_${mode} PROPERTIES TIMEOUT 75 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/semaphore-beside-prefix-${mode}")
        endforeach()
        set_property(TEST native_semaphore_beside_parallel APPEND PROPERTY ENVIRONMENT RAVEN_PARALLEL=1 RAVEN_PROFILE=1)
        # The partner's waits block beside the turn too; only the main thread's go the usual way.
        set_property(TEST native_semaphore_beside_parallel PROPERTY FAIL_REGULAR_EXPRESSION
            "profile: \\(call\\) (ReleaseSemaphore calls=[0-9][0-9][0-9]|WaitForSingleObject calls=(3[5-9]|[4-9])[0-9][0-9][0-9])")
        set_property(TEST native_semaphore_beside_table APPEND PROPERTY ENVIRONMENT RAVEN_NTSYNC=0)
        # Its thousands of releases the guest makes itself, as Windows makes them in one call into the kernel: only the first of each
        # semaphore reaches the runtime, which hands the semaphore over, and the release past the maximum, which the runtime fails.
        add_test(NAME native_semaphore_guest_x64 COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-parallel-cycles.py
            $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/semaphore-beside.exe --guest ReleaseSemaphore,WaitForSingleObject --requires /dev/ntsync)
        set_tests_properties(native_semaphore_guest_x64 PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77
            ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/semaphore-guest-prefix;RAVEN_PARALLEL=1")
        # Taking and releasing a mutex goes beside the turn in parallel mode (mutex_beside_client.c).
        raven_kernel_fixture(mutex-beside mutex_beside_client.c 0x1ec000000 "-lkernel32")
        foreach(mode default parallel table)
            add_test(NAME native_mutex_beside_${mode} COMMAND raven --run-process --execution=native --timeout-ms=60000
                ${CMAKE_CURRENT_BINARY_DIR}/mutex-beside.exe)
            set_tests_properties(native_mutex_beside_${mode} PROPERTIES TIMEOUT 75 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/mutex-beside-prefix-${mode}")
        endforeach()
        set_property(TEST native_mutex_beside_parallel APPEND PROPERTY ENVIRONMENT RAVEN_PARALLEL=1 RAVEN_PROFILE=1)
        set_property(TEST native_mutex_beside_parallel PROPERTY FAIL_REGULAR_EXPRESSION "profile: \\(call\\) ReleaseMutex calls=[0-9][0-9][0-9]")
        set_property(TEST native_mutex_beside_table APPEND PROPERTY ENVIRONMENT RAVEN_NTSYNC=0)
        # A wait for several objects goes beside the turn in parallel mode (multiple_beside_client.c).
        raven_kernel_fixture(multiple-beside multiple_beside_client.c 0x1ed000000 "-lkernel32")
        foreach(mode default parallel table)
            add_test(NAME native_multiple_beside_${mode} COMMAND raven --run-process --execution=native --timeout-ms=60000
                ${CMAKE_CURRENT_BINARY_DIR}/multiple-beside.exe)
            set_tests_properties(native_multiple_beside_${mode} PROPERTIES TIMEOUT 75 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/multiple-beside-prefix-${mode}")
        endforeach()
        set_property(TEST native_multiple_beside_parallel APPEND PROPERTY ENVIRONMENT RAVEN_PARALLEL=1 RAVEN_PROFILE=1)
        set_property(TEST native_multiple_beside_parallel PROPERTY FAIL_REGULAR_EXPRESSION
            "profile: \\(call\\) WaitForMultipleObjects(Ex)? calls=[0-9][0-9][0-9]")
        set_property(TEST native_multiple_beside_table APPEND PROPERTY ENVIRONMENT RAVEN_NTSYNC=0)
        # Registry calls go beside the turn in parallel mode, under the registry's own lock (registry_beside_client.c).
        raven_kernel_fixture(registry-beside registry_beside_client.c 0x1ee000000 "-ladvapi32;-lkernel32")
        foreach(mode default parallel)
            add_test(NAME native_registry_beside_${mode} COMMAND raven --run-process --execution=native --timeout-ms=60000
                ${CMAKE_CURRENT_BINARY_DIR}/registry-beside.exe)
            set_tests_properties(native_registry_beside_${mode} PROPERTIES TIMEOUT 75 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/registry-beside-prefix-${mode}")
        endforeach()
        set_property(TEST native_registry_beside_parallel APPEND PROPERTY ENVIRONMENT RAVEN_PARALLEL=1 RAVEN_PROFILE=1)
        set_property(TEST native_registry_beside_parallel PROPERTY FAIL_REGULAR_EXPRESSION
            "profile: \\(call\\) Reg(SetValueEx|QueryValueEx)W calls=[0-9][0-9][0-9]")
        # Transfers of plain files go beside the turn in parallel mode, under each file's own lock (file_beside_client.c).
        raven_kernel_fixture(file-beside file_beside_client.c 0x1e3000000 "-lkernel32")
        foreach(mode default parallel)
            add_test(NAME native_file_beside_${mode} COMMAND raven --run-process --execution=native --timeout-ms=60000
                ${CMAKE_CURRENT_BINARY_DIR}/file-beside.exe)
            set_tests_properties(native_file_beside_${mode} PROPERTIES TIMEOUT 75 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/file-beside-prefix-${mode}")
        endforeach()
        set_property(TEST native_file_beside_parallel APPEND PROPERTY ENVIRONMENT RAVEN_PARALLEL=1 RAVEN_PROFILE=1)
        # Starts forked from a warm host each look names up in folders of their own: the third start used to find the files it had just
        # made missing, as the host and the starts before it read one queue of folder changes.
        add_test(NAME native_file_beside_warm COMMAND sh -c "for start in 1 2 3 4; do \"$1\" --run-process --execution=native --timeout-ms=60000 \"$2\" | grep -q \"Native entry returned 0 \" || { echo FAIL: start $start; exit 1; }; done; echo PASS: every warm start sees the files it makes"
            warm $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/file-beside.exe)
        set_tests_properties(native_file_beside_warm PROPERTIES TIMEOUT 300 PASS_REGULAR_EXPRESSION "PASS: every warm start"
            ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/file-beside-prefix-warm")
        set_property(TEST native_file_beside_parallel PROPERTY FAIL_REGULAR_EXPRESSION
            "profile: \\(call\\) (ReadFile|WriteFile|SetFilePointer(Ex)?|GetFileSize(Ex)?) calls=[0-9][0-9][0-9]")
        # A completion port hands out its packets in order, and closing its last handle ends the waits on it (completion_port_client.c),
        # with a host thread for each guest thread and one at a time.
        raven_kernel_fixture(completion-port completion_port_client.c 0x1f1000000 "-lkernel32")
        foreach(mode default serial)
            add_test(NAME native_completion_port_${mode} COMMAND raven --run-process --execution=native --timeout-ms=30000
                ${CMAKE_CURRENT_BINARY_DIR}/completion-port.exe)
            set_tests_properties(native_completion_port_${mode} PROPERTIES TIMEOUT 45 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        endforeach()
        set_property(TEST native_completion_port_serial APPEND PROPERTY ENVIRONMENT RAVEN_SERIAL=1)
        # A message sent to a window of a thread that ends without taking it lets its sender go on (sent_ended_client.c), with a host
        # thread for each guest thread and one at a time.
        raven_kernel_fixture(sent-ended sent_ended_client.c 0x1f3000000 "-lkernel32;-luser32")
        foreach(mode default serial)
            add_test(NAME native_sent_ended_${mode} COMMAND raven --run-process --execution=native --timeout-ms=30000
                ${CMAKE_CURRENT_BINARY_DIR}/sent-ended.exe)
            set_tests_properties(native_sent_ended_${mode} PROPERTIES TIMEOUT 45 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        endforeach()
        set_property(TEST native_sent_ended_serial APPEND PROPERTY ENVIRONMENT RAVEN_SERIAL=1)
        # VirtualQuery goes beside the turn in parallel mode, under the memory accounting's lock (query_beside_client.c).
        raven_kernel_fixture(query-beside query_beside_client.c 0x1e1000000 "-lkernel32")
        foreach(mode default parallel)
            add_test(NAME native_query_beside_${mode} COMMAND raven --run-process --execution=native --timeout-ms=60000
                ${CMAKE_CURRENT_BINARY_DIR}/query-beside.exe)
            set_tests_properties(native_query_beside_${mode} PROPERTIES TIMEOUT 75 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        endforeach()
        set_property(TEST native_query_beside_parallel APPEND PROPERTY ENVIRONMENT RAVEN_PARALLEL=1 RAVEN_PROFILE=1)
        set_property(TEST native_query_beside_parallel PROPERTY FAIL_REGULAR_EXPRESSION
            "profile: \\(call\\) VirtualQuery calls=[0-9][0-9][0-9]")
        # Waits for events other processes share go beside the turn in parallel mode, sleeping on the events' words
        # (shared_wait_beside_client.c): a thread here and one of a child process play ping-pong.
        raven_kernel_fixture(shared-wait-beside shared_wait_beside_client.c 0x1c9000000 "-lkernel32")
        foreach(mode default parallel)
            add_test(NAME native_shared_wait_beside_${mode} COMMAND raven --run-process --execution=native --timeout-ms=60000
                ${CMAKE_CURRENT_BINARY_DIR}/shared-wait-beside.exe)
            set_tests_properties(native_shared_wait_beside_${mode} PROPERTIES TIMEOUT 75 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/shared-wait-beside-prefix-${mode}")
        endforeach()
        set_property(TEST native_shared_wait_beside_parallel APPEND PROPERTY ENVIRONMENT RAVEN_PARALLEL=1 RAVEN_PROFILE=1)
        set_property(TEST native_shared_wait_beside_parallel PROPERTY FAIL_REGULAR_EXPRESSION
            "profile: \\(call\\) WaitFor(SingleObject|MultipleObjects) calls=[0-9][0-9][0-9]")
        # A stub that stopped at its breakpoint after a wait answered beside the turn is let go on by its host thread, without the turn
        # (answered_stop_client.c): the waiter waits longer than it spins in its stub, every round.
        raven_kernel_fixture(answered-stop answered_stop_client.c 0x1cd000000 "-lkernel32")
        foreach(mode default parallel)
            add_test(NAME native_answered_stop_${mode} COMMAND raven --run-process --execution=native --timeout-ms=60000
                ${CMAKE_CURRENT_BINARY_DIR}/answered-stop.exe)
            set_tests_properties(native_answered_stop_${mode} PROPERTIES TIMEOUT 75 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        endforeach()
        set_property(TEST native_answered_stop_parallel APPEND PROPERTY ENVIRONMENT RAVEN_PARALLEL=1 RAVEN_PROFILE=1)
        # Only the client's own profile, printed after its entry returns, counts: the programs that make the prefix print theirs first.
        set_property(TEST native_answered_stop_parallel PROPERTY FAIL_REGULAR_EXPRESSION
            "Native entry returned 0 [^~]*\\(turn\\) resume after an answer calls=[0-9][0-9]")
        # A mutex its owner ends holding is abandoned to the next wait, and a pulse releases the wait there is (abandoned_mutex_client.c).
        raven_kernel_fixture(abandoned-mutex abandoned_mutex_client.c 0x1e5000000 "-lkernel32")
        foreach(mode default parallel table)
            add_test(NAME native_abandoned_mutex_${mode} COMMAND raven --run-process --execution=native
                ${CMAKE_CURRENT_BINARY_DIR}/abandoned-mutex.exe)
            set_tests_properties(native_abandoned_mutex_${mode} PROPERTIES TIMEOUT 30
                PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/abandoned-mutex-prefix-${mode}")
        endforeach()
        set_property(TEST native_abandoned_mutex_parallel APPEND PROPERTY ENVIRONMENT RAVEN_PARALLEL=1)
        set_property(TEST native_abandoned_mutex_table APPEND PROPERTY ENVIRONMENT RAVEN_NTSYNC=0)
        raven_kernel_fixture(queued-calls queued_calls_client.c 0x1b7000000 "")
        add_test(NAME native_queued_served_contract COMMAND providers_test $<TARGET_FILE:raven-bootstrap>
            --queued-served ${CMAKE_CURRENT_BINARY_DIR}/queued-calls.exe)
        set_tests_properties(native_queued_served_contract PROPERTIES TIMEOUT 30
            ENVIRONMENT "RAVEN_PARALLEL=1;RAVEN_QUEUED_GRAPHICS=1;RAVEN_QUEUED_OPENGL=1;RAVEN_COROUTINE_HOST=1")
        foreach(mode default parallel table)
            add_test(NAME native_apc_nonalertable_${mode} COMMAND providers_test $<TARGET_FILE:raven-bootstrap> --apc-wait)
            set_tests_properties(native_apc_nonalertable_${mode} PROPERTIES TIMEOUT 10)
        endforeach()
        set_tests_properties(native_apc_nonalertable_parallel PROPERTIES ENVIRONMENT RAVEN_PARALLEL=1)
        set_tests_properties(native_apc_nonalertable_table PROPERTIES ENVIRONMENT RAVEN_NTSYNC=0)
        # An APC queued to a thread that has ended, from 64-bit and 32-bit callers.
        raven_kernel_fixture(finished-apc finished_apc_client.c 0x1c3000000 "-lkernel32")
        add_test(NAME native_finished_apc COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/finished-apc.exe)
        set_tests_properties(native_finished_apc PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        if(RAVEN_MINGW32)
            add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/finished-apc32.exe
                COMMAND ${RAVEN_MINGW32} -O1 -nostdlib -fno-stack-protector -fno-builtin
                    -Wl,--entry,_raven_entry,--no-insert-timestamp
                    -o ${CMAKE_CURRENT_BINARY_DIR}/finished-apc32.exe ${LOADER_SOURCES}/finished_apc_client.c -lkernel32
                DEPENDS ${LOADER_SOURCES}/finished_apc_client.c VERBATIM)
            add_custom_target(finished_apc32_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/finished-apc32.exe)
            add_test(NAME native_finished_apc_x32 COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/finished-apc32.exe)
            set_tests_properties(native_finished_apc_x32 PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        endif()
        # The same with each guest thread on a host thread of its own (RAVEN_PARALLEL), where the ended thread's state is read from another host thread.
        foreach(width "" _x32)
            if(width STREQUAL "" OR RAVEN_MINGW32)
                if(width STREQUAL "")
                    set(finished_apc_client ${CMAKE_CURRENT_BINARY_DIR}/finished-apc.exe)
                else()
                    set(finished_apc_client ${CMAKE_CURRENT_BINARY_DIR}/finished-apc32.exe)
                endif()
                add_test(NAME native_finished_apc${width}_parallel COMMAND raven --run-process --execution=native ${finished_apc_client})
                set_tests_properties(native_finished_apc${width}_parallel PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT "RAVEN_PARALLEL=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/finished-apc${width}-parallel-prefix")
            endif()
        endforeach()
        add_test(NAME native_api_hook COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/api-hook.exe)
        set_tests_properties(native_api_hook PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        set(PARALLEL_CLIENTS)
        foreach(width 64 32)
            if(width EQUAL 64)
                set(parallel_compiler ${RAVEN_MINGW64})
                set(parallel_entry raven_entry)
                set(parallel_base 0x199800000)
            else()
                set(parallel_compiler ${RAVEN_MINGW32})
                set(parallel_entry _raven_entry)
                set(parallel_base 0x19980000)
            endif()
            if(parallel_compiler)
                foreach(kind guest suspend remote lifecycle served wait cycles)
                    set(parallel_client ${CMAKE_CURRENT_BINARY_DIR}/parallel-${kind}${width}.exe)
                    add_custom_command(OUTPUT ${parallel_client}
                        COMMAND ${parallel_compiler} -O2 -nostdlib -fno-builtin -fno-stack-protector
                            -Wl,--entry,${parallel_entry},--image-base,${parallel_base},--disable-dynamicbase,--no-insert-timestamp
                            -o ${parallel_client} ${LOADER_SOURCES}/parallel_${kind}_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/parallel_${kind}_client.c VERBATIM)
                    list(APPEND PARALLEL_CLIENTS ${parallel_client})
                    if(kind STREQUAL cycles AND width EQUAL 64)
                        # What threads that call at once cost, by RAVEN_CYCLES: served stubs are those of 64-bit providers.
                        if(Python3_Interpreter_FOUND)
                            add_test(NAME native_parallel_${kind}_x${width} COMMAND ${Python3_EXECUTABLE}
                                ${PROJECT_SOURCE_DIR}/scripts/native-call-cycles.py $<TARGET_FILE:raven> ${parallel_client})
                        endif()
                    elseif(kind STREQUAL lifecycle)
                        if(Python3_Interpreter_FOUND)
                            set(parallel_sampling)
                            if(width EQUAL 64)
                                set(parallel_sampling --sample)
                            endif()
                            add_test(NAME native_parallel_${kind}_x${width} COMMAND ${Python3_EXECUTABLE}
                                ${PROJECT_SOURCE_DIR}/scripts/native-parallel-lifecycle.py $<TARGET_FILE:raven> ${parallel_client} ${parallel_sampling})
                        endif()
                    else()
                        add_test(NAME native_parallel_${kind}_x${width} COMMAND raven --run-process --execution=native
                            --timeout-ms=12000 ${parallel_client})
                        set_tests_properties(native_parallel_${kind}_x${width} PROPERTIES PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    endif()
                    if(NOT (kind STREQUAL lifecycle OR (kind STREQUAL cycles AND width EQUAL 64)) OR Python3_Interpreter_FOUND)
                        set_tests_properties(native_parallel_${kind}_x${width} PROPERTIES TIMEOUT 30
                            ENVIRONMENT "RAVEN_PARALLEL=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/parallel-${kind}-prefix${width}")
                    endif()
                    # The lifecycle script runs its deadline case eight times.
                    if(kind STREQUAL lifecycle AND Python3_Interpreter_FOUND)
                        set_tests_properties(native_parallel_${kind}_x${width} PROPERTIES TIMEOUT 90)
                    endif()
                endforeach()
                # Threads that call USER and GDI at once, each on a window of its own, and what RAVEN_CYCLES reports for them.
                if(width EQUAL 64 AND Python3_Interpreter_FOUND)
                    set(parallel_desktop_client ${CMAKE_CURRENT_BINARY_DIR}/parallel-desktop${width}.exe)
                    add_custom_command(OUTPUT ${parallel_desktop_client}
                        COMMAND ${parallel_compiler} -O2 -nostdlib -fno-builtin -fno-stack-protector
                            -Wl,--entry,${parallel_entry},--image-base,${parallel_base},--disable-dynamicbase,--no-insert-timestamp
                            -o ${parallel_desktop_client} ${LOADER_SOURCES}/parallel_desktop_client.c -luser32 -lgdi32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/parallel_desktop_client.c VERBATIM)
                    list(APPEND PARALLEL_CLIENTS ${parallel_desktop_client})
                    # The share of their service the threads' calls on objects of their own spend waiting for one another is printed: it
                    # swings from 2% to 17% between runners, so it is not a pass or fail until it stays under a tenth on every one.
                    add_test(NAME native_parallel_desktop_x${width} COMMAND ${Python3_EXECUTABLE}
                        ${PROJECT_SOURCE_DIR}/scripts/native-parallel-cycles.py $<TARGET_FILE:raven> ${parallel_desktop_client} --runs 5
                        # Changes of window data and properties are answered beside the turn, under the desktop lock; what the guest reads from
                        # the runtime's tables reaches the runtime only when a change came in between, and so does a peek at a queue found
                        # empty a moment before.
                        --beside SetWindowLongPtrW,SetPropW,RemovePropW,InvalidateRect,GetDC,ReleaseDC
                        --guest GetAncestor,GetPropW,GetFocus,GetMenuItemCount,GetMenuItemID,GetSubMenu,PtInRegion,RectInRegion,GetRgnBox,GetObjectW,GetWindowRect,GetClientRect,GetWindowLongPtrW,SendMessageW,PeekMessageW
                        # A peek at a queue of its own that needs nothing of the whole desktop leaves the other threads' calls running: only the
                        # process's first takes it whole, to take in what other processes posted before.
                        --whole-at-most PeekMessageW:1
                        # Calls that reach no window or drawing, made as threads start and end, leave the desktop to the threads' calls.
                        --unlocked GetStdHandle,lstrcatW,DisableThreadLibraryCalls,GetCommandLineW)
                    # Those calls come from the processes that set a new prefix up, so the first of the runs starts from an empty one.
                    add_test(NAME native_parallel_desktop_reset_x${width} COMMAND ${CMAKE_COMMAND} -E rm -rf
                        ${CMAKE_CURRENT_BINARY_DIR}/parallel-desktop-prefix${width})
                    set_tests_properties(native_parallel_desktop_reset_x${width} PROPERTIES FIXTURES_SETUP parallel_desktop_x${width})
                    set_tests_properties(native_parallel_desktop_x${width} PROPERTIES TIMEOUT 120 FIXTURES_REQUIRED parallel_desktop_x${width}
                        ENVIRONMENT "RAVEN_PARALLEL=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/parallel-desktop-prefix${width}")
                    # Making and destroying windows writes the directory other processes find windows in, with the desktop lock let go.
                    add_test(NAME native_desktop_files_unlocked_x${width} COMMAND raven --run-process --execution=native --timeout-ms=30000
                        ${parallel_desktop_client})
                    set_tests_properties(native_desktop_files_unlocked_x${width} PROPERTIES TIMEOUT 60
                        PASS_REGULAR_EXPRESSION "window files written under the desktop lock 0 times"
                        FAIL_REGULAR_EXPRESSION "window files written under the desktop lock [1-9];Native entry returned [1-9]"
                        ENVIRONMENT "RAVEN_TRACE_DESKTOP_FILES=1;RAVEN_PARALLEL=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/desktop-files-prefix${width}")
                    # The painter's wait for its messages is looked at while it gave the desktop lock up, beside calls that change the desktop.
                    add_test(NAME native_desktop_conditions_locked_x${width} COMMAND raven --run-process --execution=native --timeout-ms=30000
                        ${parallel_desktop_client})
                    set_tests_properties(native_desktop_conditions_locked_x${width} PROPERTIES TIMEOUT 60
                        PASS_REGULAR_EXPRESSION "Native entry returned 0 " FAIL_REGULAR_EXPRESSION "read without the desktop lock"
                        ENVIRONMENT "RAVEN_CHECK_DESKTOP_LOCK=1;RAVEN_PARALLEL=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/desktop-conditions-prefix${width}")
                    # Threads that each draw into a bitmap of their own: the drawing calls are answered beside the turn, under the desktop lock.
                    set(parallel_gdi_client ${CMAKE_CURRENT_BINARY_DIR}/parallel-gdi${width}.exe)
                    add_custom_command(OUTPUT ${parallel_gdi_client}
                        COMMAND ${parallel_compiler} -O2 -nostdlib -fno-builtin -fno-stack-protector
                            -Wl,--entry,${parallel_entry},--image-base,${parallel_base},--disable-dynamicbase,--no-insert-timestamp
                            -o ${parallel_gdi_client} ${LOADER_SOURCES}/parallel_gdi_client.c -luser32 -lgdi32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/parallel_gdi_client.c VERBATIM)
                    list(APPEND PARALLEL_CLIENTS ${parallel_gdi_client})
                    add_test(NAME native_parallel_gdi_x${width} COMMAND ${Python3_EXECUTABLE}
                        ${PROJECT_SOURCE_DIR}/scripts/native-parallel-cycles.py $<TARGET_FILE:raven> ${parallel_gdi_client}
                        --beside PatBlt,FillRect,BitBlt,GetPixel --lock-under 10 --runs 5)
                    set_tests_properties(native_parallel_gdi_x${width} PROPERTIES TIMEOUT 120
                        ENVIRONMENT "RAVEN_PARALLEL=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/parallel-gdi-prefix${width}")
                endif()
            endif()
        endforeach()
        add_custom_target(parallel_fixtures ALL DEPENDS ${PARALLEL_CLIENTS})
        raven_kernel_fixture(kernel-shlwapi kernel_shlwapi_client.c 0x1b4000000 "-lkernel32;-lshlwapi")
        raven_kernel_fixture(kernel-heap-stress kernel_heap_stress_client.c 0x1b6000000 "-lkernel32")
        add_test(NAME native_parallel_heap COMMAND raven --run-process --execution=native --timeout-ms=120000
            ${CMAKE_CURRENT_BINARY_DIR}/kernel-heap-stress.exe)
        set_tests_properties(native_parallel_heap PROPERTIES TIMEOUT 150 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
            ENVIRONMENT "RAVEN_PARALLEL=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/parallel-heap-prefix")
        set(KERNEL_PREFIX ${CMAKE_CURRENT_BINARY_DIR}/kernel-prefix)
        # A file of another host file system, which native_kernel_files opens as one of another volume: /proc is on every Linux.
        file(WRITE ${KERNEL_PREFIX}/sandbox.conf "read /proc/version\n")
        add_test(NAME native_kernel_files COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/kernel-file.exe)
        add_test(NAME native_kernel_ansi COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/kernel-ansi.exe)
        add_test(NAME native_kernel_threads COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/kernel-threads.exe)
        add_test(NAME native_kernel_threads_parallel COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/kernel-threads.exe)
        set_tests_properties(native_kernel_threads_parallel PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
            ENVIRONMENT "RAVEN_PARALLEL=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/kernel-threads-parallel-prefix")
        add_test(NAME native_kernel_shlwapi COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/kernel-shlwapi.exe)
        add_test(NAME native_kernel_heap_stress COMMAND raven --run-process --execution=native --timeout-ms=120000 ${CMAKE_CURRENT_BINARY_DIR}/kernel-heap-stress.exe)
        set_tests_properties(native_kernel_files native_kernel_ansi native_kernel_threads native_kernel_shlwapi native_kernel_heap_stress PROPERTIES TIMEOUT 150
            PASS_REGULAR_EXPRESSION "Native entry returned 0 " ENVIRONMENT RAVEN_PREFIX=${KERNEL_PREFIX})
        # Twenty runs of the heap stress: a thread whose wake from WaitOnAddress was lost hung about one run in thirteen.
        add_test(NAME native_kernel_heap_stress_repeat COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-repeat.py
            $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/kernel-heap-stress.exe 20 8)
        set_tests_properties(native_kernel_heap_stress_repeat PROPERTIES TIMEOUT 400 PASS_REGULAR_EXPRESSION "20 runs passed"
            ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/heap-stress-repeat-prefix)
        add_test(NAME native_kernel_file_persistence COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/check-file-persistence.py ${KERNEL_PREFIX})
        # A fixture rather than an order: a shard that runs the check runs the test that leaves the file too.
        set_tests_properties(native_kernel_files PROPERTIES FIXTURES_SETUP kernel_files)
        set_tests_properties(native_kernel_file_persistence PROPERTIES TIMEOUT 15 FIXTURES_REQUIRED kernel_files)
        set(RAVEN_CLANG_MINGW_INCLUDE)
        if(RAVEN_CLANG)
            # Some distributions' clang does not search the MinGW headers the MinGW gcc uses: hand it the directory that holds windows.h.
            set(clang_probe ${CMAKE_CURRENT_BINARY_DIR}/clang-mingw-probe.c)
            file(WRITE ${clang_probe} "#include <windows.h>\n")
            execute_process(COMMAND ${RAVEN_CLANG} --target=x86_64-w64-mingw32 -fsyntax-only ${clang_probe}
                RESULT_VARIABLE clang_headers OUTPUT_QUIET ERROR_QUIET)
            if(NOT clang_headers EQUAL 0)
                execute_process(COMMAND ${RAVEN_MINGW64} -xc -E -Wp,-v ${clang_probe}
                    OUTPUT_QUIET ERROR_VARIABLE mingw_search)
                string(REGEX MATCHALL "\n [^\n]+" mingw_directories "${mingw_search}")
                foreach(directory ${mingw_directories})
                    string(STRIP "${directory}" directory)
                    if(EXISTS ${directory}/windows.h)
                        set(RAVEN_CLANG_MINGW_INCLUDE -isystem ${directory})
                        break()
                    endif()
                endforeach()
                execute_process(COMMAND ${RAVEN_CLANG} --target=x86_64-w64-mingw32 ${RAVEN_CLANG_MINGW_INCLUDE} -fsyntax-only ${clang_probe}
                    RESULT_VARIABLE clang_headers OUTPUT_QUIET ERROR_QUIET)
                if(NOT clang_headers EQUAL 0)
                    message(STATUS "clang cannot compile against the MinGW headers; the structured-exception test is skipped")
                endif()
            endif()
        endif()
        if(RAVEN_CLANG AND clang_headers EQUAL 0)
            # The structured-exception fixture needs the compiler's __try support; the program supplies its own scope-table handler.
            set(SEH_OBJECT ${CMAKE_CURRENT_BINARY_DIR}/kernel-seh.o)
            add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/kernel-seh.exe
                COMMAND ${RAVEN_CLANG} --target=x86_64-w64-mingw32 ${RAVEN_CLANG_MINGW_INCLUDE} -O0 -fms-extensions -fseh-exceptions -Xclang -fasync-exceptions -Wno-inconsistent-dllimport -fno-stack-protector -mno-stack-arg-probe -c
                    -o ${SEH_OBJECT} ${LOADER_SOURCES}/kernel_seh_client.c
                COMMAND ${RAVEN_MINGW64} -nostdlib -Wl,--entry,raven_entry,--image-base,0x1b3000000
                    -o ${CMAKE_CURRENT_BINARY_DIR}/kernel-seh.exe ${SEH_OBJECT} -lkernel32
                DEPENDS ${LOADER_SOURCES}/kernel_seh_client.c VERBATIM)
            add_custom_target(kernel_seh_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/kernel-seh.exe)
            add_test(NAME native_kernel_seh COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/kernel-seh.exe)
            set_tests_properties(native_kernel_seh PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${KERNEL_PREFIX})
        endif()
        add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/startup-info.exe
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -ffreestanding -fno-builtin -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x18c000000
                -o ${CMAKE_CURRENT_BINARY_DIR}/startup-info.exe ${LOADER_SOURCES}/startup_info_client.c -lkernel32
            DEPENDS ${LOADER_SOURCES}/startup_info_client.c VERBATIM)
        add_custom_target(startup_info_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/startup-info.exe)
        add_executable(startup_test nt/startup_test.cpp)
        target_link_libraries(startup_test PRIVATE raven_cpu)
        add_dependencies(startup_test startup_info_fixture raven-bootstrap)
        add_test(NAME native_startup_information COMMAND startup_test $<TARGET_FILE:raven-bootstrap> ${CMAKE_CURRENT_BINARY_DIR}/startup-info.exe)
        set_tests_properties(native_startup_information PROPERTIES TIMEOUT 30)
        add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/file-client.exe
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--no-insert-timestamp
                -o ${CMAKE_CURRENT_BINARY_DIR}/file-client.exe ${LOADER_SOURCES}/file_client.c -lkernel32
            DEPENDS ${LOADER_SOURCES}/file_client.c VERBATIM)
        add_custom_target(file_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/file-client.exe)
        add_executable(file_test nt/file_test.cpp)
        target_link_libraries(file_test PRIVATE raven_cpu)
        add_dependencies(file_test file_fixture raven-bootstrap)
        add_test(NAME native_standard_files COMMAND file_test $<TARGET_FILE:raven-bootstrap>
            ${CMAKE_CURRENT_BINARY_DIR}/file-client.exe ${CMAKE_CURRENT_BINARY_DIR}/file-contract.bin)
        set_tests_properties(native_standard_files PROPERTIES TIMEOUT 15)
        # The console over a pseudo-terminal: modes, colours, the cursor, line and key input, CONOUT$, and Ctrl+C handlers.
        add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/console-client.exe
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-builtin -fno-stack-protector
                -Wl,--entry,raven_entry,--no-insert-timestamp
                -o ${CMAKE_CURRENT_BINARY_DIR}/console-client.exe ${LOADER_SOURCES}/console_client.c -lkernel32
            DEPENDS ${LOADER_SOURCES}/console_client.c VERBATIM)
        add_custom_target(console_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/console-client.exe)
        add_executable(console_test nt/console_test.cpp)
        target_link_libraries(console_test PRIVATE raven_cpu util)
        add_dependencies(console_test console_fixture raven)
        add_test(NAME native_console COMMAND console_test $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/console-client.exe)
        set_tests_properties(native_console PROPERTIES TIMEOUT 60)
        # Starts of the same program served by a warm host, with their streams and exit status.
        add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/warm-start-client.exe
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-builtin -fno-stack-protector
                -Wl,--entry,raven_entry,--no-insert-timestamp
                -o ${CMAKE_CURRENT_BINARY_DIR}/warm-start-client.exe ${LOADER_SOURCES}/warm_start_client.c -lkernel32
            DEPENDS ${LOADER_SOURCES}/warm_start_client.c VERBATIM)
        add_custom_target(warm_start_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/warm-start-client.exe)
        add_test(NAME native_warm_start COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-warm-start.py
            $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/warm-start-client.exe)
        set_tests_properties(native_warm_start PROPERTIES TIMEOUT 120)
        # The command processor, built for each width beside the runtime, which copies it into every prefix's system folders.
        set(RAVEN_CMD_SOURCE ${PROJECT_SOURCE_DIR}/native/guest/raven-cmd/cmd.c)
        set(RAVEN_CMD_FLAGS -O2 -nostdlib -fno-builtin -fno-tree-loop-distribute-patterns -fno-stack-protector)
        add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/cmd.exe
            COMMAND ${RAVEN_MINGW64} ${RAVEN_CMD_FLAGS} -Wl,--entry,raven_cmd_entry,--no-insert-timestamp
                -o ${CMAKE_CURRENT_BINARY_DIR}/cmd.exe ${RAVEN_CMD_SOURCE} -lkernel32 -lgcc
            DEPENDS ${RAVEN_CMD_SOURCE} VERBATIM)
        set(RAVEN_CMD_OUTPUTS ${CMAKE_CURRENT_BINARY_DIR}/cmd.exe)
        find_program(RAVEN_MINGW32 i686-w64-mingw32-gcc)
        if(RAVEN_MINGW32)
            add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86/cmd.exe
                COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                COMMAND ${RAVEN_MINGW32} ${RAVEN_CMD_FLAGS} -Wl,--entry,_raven_cmd_entry,--no-insert-timestamp
                    -o ${CMAKE_CURRENT_BINARY_DIR}/x86/cmd.exe ${RAVEN_CMD_SOURCE} -lkernel32 -lgcc
                DEPENDS ${RAVEN_CMD_SOURCE} VERBATIM)
            list(APPEND RAVEN_CMD_OUTPUTS ${CMAKE_CURRENT_BINARY_DIR}/x86/cmd.exe)
        endif()
        # The command-line tools a prefix has beside cmd, one program each as Windows has them, for each width; MORE is a .com.
        set(RAVEN_TOOLS_DIRECTORY ${PROJECT_SOURCE_DIR}/native/guest/raven-tools)
        set(RAVEN_TOOL_HEADERS ${RAVEN_TOOLS_DIRECTORY}/tool.h ${RAVEN_TOOLS_DIRECTORY}/processes.h)
        foreach(tool find findstr more sort where xcopy attrib timeout choice whoami hostname tasklist taskkill reg rundll32 regsvr32)
            set(tool_file ${tool}.exe)
            if(tool STREQUAL "more")
                set(tool_file more.com)
            endif()
            add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/${tool_file}
                COMMAND ${RAVEN_MINGW64} ${RAVEN_CMD_FLAGS} -Wl,--entry,raven_tool_entry,--no-insert-timestamp
                    -o ${CMAKE_CURRENT_BINARY_DIR}/${tool_file} ${RAVEN_TOOLS_DIRECTORY}/${tool}.c -lkernel32 -ladvapi32 -lgcc
                DEPENDS ${RAVEN_TOOLS_DIRECTORY}/${tool}.c ${RAVEN_TOOL_HEADERS} VERBATIM)
            list(APPEND RAVEN_CMD_OUTPUTS ${CMAKE_CURRENT_BINARY_DIR}/${tool_file})
            if(RAVEN_MINGW32)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86/${tool_file}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW32} ${RAVEN_CMD_FLAGS} -Wl,--entry,_raven_tool_entry,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x86/${tool_file} ${RAVEN_TOOLS_DIRECTORY}/${tool}.c -lkernel32 -ladvapi32 -lgcc
                    DEPENDS ${RAVEN_TOOLS_DIRECTORY}/${tool}.c ${RAVEN_TOOL_HEADERS} VERBATIM)
                list(APPEND RAVEN_CMD_OUTPUTS ${CMAKE_CURRENT_BINARY_DIR}/x86/${tool_file})
            endif()
        endforeach()
        # The script host, for the console and with windows, from one source; it hosts the script engines through COM.
        set(RAVEN_WSH_LIBRARIES -lole32 -loleaut32 -luuid -luser32 -ladvapi32 -lkernel32 -lgcc)
        foreach(host cscript wscript)
            set(host_flags)
            if(host STREQUAL "wscript")
                set(host_flags -DWSH_WINDOWED -mwindows)
            endif()
            add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/${host}.exe
                COMMAND ${RAVEN_MINGW64} ${RAVEN_CMD_FLAGS} ${host_flags} -Wl,--entry,raven_tool_entry,--no-insert-timestamp
                    -o ${CMAKE_CURRENT_BINARY_DIR}/${host}.exe ${RAVEN_TOOLS_DIRECTORY}/wsh.c ${RAVEN_WSH_LIBRARIES}
                DEPENDS ${RAVEN_TOOLS_DIRECTORY}/wsh.c ${RAVEN_TOOL_HEADERS} VERBATIM)
            list(APPEND RAVEN_CMD_OUTPUTS ${CMAKE_CURRENT_BINARY_DIR}/${host}.exe)
            if(RAVEN_MINGW32)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86/${host}.exe
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW32} ${RAVEN_CMD_FLAGS} ${host_flags} -Wl,--entry,_raven_tool_entry,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x86/${host}.exe ${RAVEN_TOOLS_DIRECTORY}/wsh.c ${RAVEN_WSH_LIBRARIES}
                    DEPENDS ${RAVEN_TOOLS_DIRECTORY}/wsh.c ${RAVEN_TOOL_HEADERS} VERBATIM)
                list(APPEND RAVEN_CMD_OUTPUTS ${CMAKE_CURRENT_BINARY_DIR}/x86/${host}.exe)
            endif()
        endforeach()
        add_custom_target(raven_cmd ALL DEPENDS ${RAVEN_CMD_OUTPUTS})
        add_dependencies(raven raven_cmd)
        # rundll32 reaches a library's entry by name, its wide form first, with the rest of the command line.
        add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/rundll32-fixture.dll
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -shared -fno-stack-protector -Wl,--entry,raven_library_entry,--no-insert-timestamp
                -o ${CMAKE_CURRENT_BINARY_DIR}/rundll32-fixture.dll ${LOADER_SOURCES}/rundll32_fixture.c -lkernel32
            DEPENDS ${LOADER_SOURCES}/rundll32_fixture.c VERBATIM)
        add_custom_target(rundll32_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/rundll32-fixture.dll)
        add_test(NAME native_rundll32 COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/rundll32.exe -- rundll32-fixture.dll,Report 7)
        set_tests_properties(native_rundll32 PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "exited with status 47[^0-9]")
        add_test(NAME native_rundll32_wide COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/rundll32.exe -- rundll32-fixture.dll,Reported 7)
        set_tests_properties(native_rundll32_wide PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "exited with status 57[^0-9]")
        # regsvr32 tells the outcomes apart by its exit code.
        add_test(NAME native_regsvr32 COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/regsvr32.exe -- /s rundll32-fixture.dll)
        set_tests_properties(native_regsvr32 PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "exited with status 0[^0-9]")
        add_test(NAME native_regsvr32_install COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/regsvr32.exe -- /s /i:line /n rundll32-fixture.dll)
        set_tests_properties(native_regsvr32_install PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "exited with status 5[^0-9]")
        add_test(NAME native_regsvr32_missing COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/regsvr32.exe -- /s no-such-library.dll)
        set_tests_properties(native_regsvr32_missing PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "exited with status 3[^0-9]")
        # Batch files through CreateProcess, cmd /c, and commands piped to the prompt, for 64-bit and 32-bit callers.
        add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/cmd-client.exe
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-builtin -fno-tree-loop-distribute-patterns -fno-stack-protector
                -Wl,--entry,raven_entry,--no-insert-timestamp
                -o ${CMAKE_CURRENT_BINARY_DIR}/cmd-client.exe ${LOADER_SOURCES}/cmd_client.c -lkernel32 -ladvapi32 -lgcc
            DEPENDS ${LOADER_SOURCES}/cmd_client.c VERBATIM)
        set(RAVEN_CMD_CLIENTS ${CMAKE_CURRENT_BINARY_DIR}/cmd-client.exe)
        add_test(NAME native_cmd COMMAND raven --run-process --execution=native --timeout-ms=60000 ${CMAKE_CURRENT_BINARY_DIR}/cmd-client.exe)
        set_tests_properties(native_cmd PROPERTIES TIMEOUT 90 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        if(RAVEN_MINGW32)
            add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86-cmd-client.exe
                COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-builtin -fno-tree-loop-distribute-patterns -fno-stack-protector
                    -Wl,--entry,_raven_entry,--no-insert-timestamp
                    -o ${CMAKE_CURRENT_BINARY_DIR}/x86-cmd-client.exe ${LOADER_SOURCES}/cmd_client.c -lkernel32 -ladvapi32 -lgcc
                DEPENDS ${LOADER_SOURCES}/cmd_client.c VERBATIM)
            list(APPEND RAVEN_CMD_CLIENTS ${CMAKE_CURRENT_BINARY_DIR}/x86-cmd-client.exe)
            add_test(NAME native_cmd_x32 COMMAND raven --run-process --execution=native --timeout-ms=60000
                ${CMAKE_CURRENT_BINARY_DIR}/x86-cmd-client.exe)
            set_tests_properties(native_cmd_x32 PROPERTIES TIMEOUT 90 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        endif()
        add_custom_target(cmd_fixture ALL DEPENDS ${RAVEN_CMD_CLIENTS})
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(Python3_Interpreter_FOUND)
            find_program(RAVEN_MINGW32 i686-w64-mingw32-gcc)
            if(RAVEN_MINGW32)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86-client.exe
                    COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector -fno-builtin
                        -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x86-client.exe ${LOADER_SOURCES}/x86_client.c -lkernel32
                    DEPENDS ${LOADER_SOURCES}/x86_client.c VERBATIM)
                add_custom_target(x86_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/x86-client.exe)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86-kernel-client.exe
                    COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector -fno-builtin
                        -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x86-kernel-client.exe ${LOADER_SOURCES}/x86_kernel_client.c -lkernel32
                    DEPENDS ${LOADER_SOURCES}/x86_kernel_client.c VERBATIM)
                add_custom_target(x86_kernel_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/x86-kernel-client.exe)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86-thread-client.exe
                    COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector -fno-builtin
                        -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x86-thread-client.exe ${LOADER_SOURCES}/x86_thread_client.c -lkernel32
                    DEPENDS ${LOADER_SOURCES}/x86_thread_client.c VERBATIM)
                add_custom_target(x86_thread_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/x86-thread-client.exe)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/kernel-threads32.exe
                    COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector -fno-builtin
                        -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/kernel-threads32.exe ${LOADER_SOURCES}/kernel_threads_client.c -lkernel32
                    DEPENDS ${LOADER_SOURCES}/kernel_threads_client.c VERBATIM)
                add_custom_target(kernel_threads32_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/kernel-threads32.exe)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/served-semaphore32.exe
                    COMMAND ${RAVEN_MINGW32} -O1 -nostdlib -fno-stack-protector -fno-builtin
                        -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/served-semaphore32.exe ${LOADER_SOURCES}/served_semaphore_client.c -lkernel32
                    DEPENDS ${LOADER_SOURCES}/served_semaphore_client.c VERBATIM)
                add_custom_target(served_semaphore32_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/served-semaphore32.exe)
                foreach(mode default parallel)
                    add_test(NAME native_served_semaphore_x32_${mode} COMMAND raven --run-process --execution=native
                        ${CMAKE_CURRENT_BINARY_DIR}/served-semaphore32.exe)
                    set_tests_properties(native_served_semaphore_x32_${mode} PROPERTIES TIMEOUT 30
                        PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/served-semaphore32-prefix-${mode}")
                endforeach()
                set_property(TEST native_served_semaphore_x32_parallel APPEND PROPERTY ENVIRONMENT RAVEN_PARALLEL=1)
                # Event waits in a 32-bit process are ended by whoever sets the event: the runtime does not look at the waiting threads'
                # conditions to find them (event_pingpong_client.c; the 64-bit form is with the other kernel fixtures).
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/event-pingpong32.exe
                    COMMAND ${RAVEN_MINGW32} -O1 -nostdlib -fno-stack-protector -fno-builtin
                        -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/event-pingpong32.exe ${LOADER_SOURCES}/event_pingpong_client.c -lkernel32
                    DEPENDS ${LOADER_SOURCES}/event_pingpong_client.c VERBATIM)
                add_custom_target(event_pingpong32_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/event-pingpong32.exe)
                add_test(NAME native_event_pingpong_x32 COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/event-pingpong32.exe)
                set_tests_properties(native_event_pingpong_x32 PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    FAIL_REGULAR_EXPRESSION "conditions looked at [0-9][0-9][0-9]+ times"
                    ENVIRONMENT "RAVEN_TRACE_WAITS=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/event-pingpong32-prefix")
                foreach(mode default parallel)
                    # The run takes most of the suite's five seconds on a CI runner.
                    add_test(NAME native_kernel_threads_x32_${mode} COMMAND raven --run-process --execution=native --timeout-ms=20000
                        ${CMAKE_CURRENT_BINARY_DIR}/kernel-threads32.exe)
                    set_tests_properties(native_kernel_threads_x32_${mode} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/kernel-threads32-${mode}-prefix")
                endforeach()
                set_tests_properties(native_kernel_threads_x32_parallel PROPERTIES ENVIRONMENT
                    "RAVEN_PARALLEL=1;RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/kernel-threads32-parallel-prefix")
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86-socket-message-client.exe
                    COMMAND ${RAVEN_MINGW32} -nostdlib -O1 -fno-builtin -fno-stack-protector
                        -Wl,--entry,_raven_entry,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86-socket-message-client.exe
                        ${LOADER_SOURCES}/socket_message_client.c -lkernel32 -lws2_32
                    DEPENDS ${LOADER_SOURCES}/socket_message_client.c VERBATIM)
                add_custom_target(x86_socket_message_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/x86-socket-message-client.exe)
                add_test(NAME native_socket_messages_x32 COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/x86-socket-message-client.exe)
                set_tests_properties(native_socket_messages_x32 PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                if(OPENSSL_FOUND)
                    add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86-winhttp-client.exe
                        COMMAND ${RAVEN_MINGW32} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,_raven_entry,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86-winhttp-client.exe
                            ${LOADER_SOURCES}/winhttp_client.c -lwinhttp -lnormaliz -lole32 -luuid -lws2_32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/winhttp_client.c VERBATIM)
                    add_custom_target(x86_winhttp_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/x86-winhttp-client.exe)
                    add_test(NAME native_winhttp_x32 COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/x86-winhttp-client.exe)
                    set_tests_properties(native_winhttp_x32 PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                endif()
                # Dark visual style variants, the dark mode functions taken by number, and the dialog, menu and tooltip parts.
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86-theme-client.exe
                    COMMAND ${RAVEN_MINGW32} -nostdlib -O1 -fno-builtin -fno-stack-protector
                        -Wl,--entry,_raven_entry,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86-theme-client.exe
                        ${LOADER_SOURCES}/theme_client.c -luxtheme -lgdi32 -luser32 -lkernel32
                    DEPENDS ${LOADER_SOURCES}/theme_client.c VERBATIM)
                add_custom_target(x86_theme_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/x86-theme-client.exe)
                add_test(NAME native_theme_dark_x32 COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/x86-theme-client.exe)
                set_tests_properties(native_theme_dark_x32 PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # AES-GMAC and the secp256k1 curve through CNG, as SSH clients use them.
                if(OPENSSL_FOUND)
                    add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86-bcrypt-client.exe
                        COMMAND ${RAVEN_MINGW32} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,_raven_entry,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86-bcrypt-client.exe
                            ${LOADER_SOURCES}/bcrypt_client.c -lbcrypt -lkernel32
                        DEPENDS ${LOADER_SOURCES}/bcrypt_client.c VERBATIM)
                    add_custom_target(x86_bcrypt_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/x86-bcrypt-client.exe)
                    add_test(NAME native_bcrypt_x32 COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/x86-bcrypt-client.exe)
                    set_tests_properties(native_bcrypt_x32 PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                endif()
                add_test(NAME native_x86_threads COMMAND raven --run-process --execution=native
                    ${CMAKE_CURRENT_BINARY_DIR}/x86-thread-client.exe)
                set_tests_properties(native_x86_threads PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86-font-family-client.exe
                    COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector -fno-builtin
                        -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x86-font-family-client.exe ${LOADER_SOURCES}/x86_font_family_client.c -lgdi32 -lkernel32
                    DEPENDS ${LOADER_SOURCES}/x86_font_family_client.c VERBATIM)
                add_custom_target(x86_font_family_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/x86-font-family-client.exe)
                add_test(NAME native_x86_font_families COMMAND raven --run-process --execution=native --timeout-ms=60000
                    ${CMAKE_CURRENT_BINARY_DIR}/x86-font-family-client.exe)
                set_tests_properties(native_x86_font_families PROPERTIES TIMEOUT 90 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86-heap-client.exe
                    COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector -fno-builtin
                        -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x86-heap-client.exe ${LOADER_SOURCES}/x86_heap_client.c -lkernel32
                    DEPENDS ${LOADER_SOURCES}/x86_heap_client.c VERBATIM)
                add_custom_target(x86_heap_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/x86-heap-client.exe)
                # A stop in the runtime for each call would take tens of seconds for the two million pairs; with threads in parallel
                # on a shared runner they take several, as both threads contend for the one lock of the guest-side lists.
                add_test(NAME native_x86_heap COMMAND raven --run-process --execution=native --timeout-ms=16000
                    ${CMAKE_CURRENT_BINARY_DIR}/x86-heap-client.exe)
                set_tests_properties(native_x86_heap PROPERTIES TIMEOUT 30 ENVIRONMENT RAVEN_GUEST_HEAP=1 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86-rtl-client.exe
                    COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector -fno-builtin
                        -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x86-rtl-client.exe ${LOADER_SOURCES}/x86_rtl_client.c -lkernel32 -lntdll
                    DEPENDS ${LOADER_SOURCES}/x86_rtl_client.c VERBATIM)
                add_custom_target(x86_rtl_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/x86-rtl-client.exe)
                add_test(NAME native_x86_rtl COMMAND raven --run-process --execution=native
                    ${CMAKE_CURRENT_BINARY_DIR}/x86-rtl-client.exe)
                set_tests_properties(native_x86_rtl PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86-version-client.exe
                    COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector -fno-builtin
                        -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x86-version-client.exe ${LOADER_SOURCES}/x86_version_client.c -lkernel32 -lversion
                    DEPENDS ${LOADER_SOURCES}/x86_version_client.c VERBATIM)
                add_custom_target(x86_version_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/x86-version-client.exe)
                add_test(NAME native_x86_version COMMAND raven --run-process --execution=native
                    ${CMAKE_CURRENT_BINARY_DIR}/x86-version-client.exe)
                set_tests_properties(native_x86_version PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # The installer of a 32-bit redistributable library, whose system directory is SysWOW64.
                set(REDIST32_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/redist-fixtures32)
                add_custom_command(OUTPUT ${REDIST32_FIXTURES}/payload/ravenredist.dll ${REDIST32_FIXTURES}/ravenredist.a
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${REDIST32_FIXTURES}/payload
                    COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -shared -fno-stack-protector -Wl,--entry,_DllMain@12
                        -Wl,--out-implib,${REDIST32_FIXTURES}/ravenredist.a
                        -o ${REDIST32_FIXTURES}/payload/ravenredist.dll ${LOADER_SOURCES}/redist_payload.c
                    DEPENDS ${LOADER_SOURCES}/redist_payload.c VERBATIM)
                add_custom_command(OUTPUT ${REDIST32_FIXTURES}/redist-importer.exe
                    COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${REDIST32_FIXTURES}/redist-importer.exe ${LOADER_SOURCES}/redist_importer.c ${REDIST32_FIXTURES}/ravenredist.a
                    DEPENDS ${LOADER_SOURCES}/redist_importer.c ${REDIST32_FIXTURES}/ravenredist.a VERBATIM)
                add_custom_command(OUTPUT ${REDIST32_FIXTURES}/redist-install.exe
                    COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${REDIST32_FIXTURES}/redist-install.exe ${LOADER_SOURCES}/redist_install_client.c -lkernel32
                    DEPENDS ${LOADER_SOURCES}/redist_install_client.c VERBATIM)
                add_custom_target(redist32_fixtures ALL DEPENDS ${REDIST32_FIXTURES}/payload/ravenredist.dll ${REDIST32_FIXTURES}/redist-importer.exe
                    ${REDIST32_FIXTURES}/redist-install.exe)
                add_test(NAME native_x86_redist_system_directory COMMAND raven --run-process --execution=native ${REDIST32_FIXTURES}/redist-install.exe)
                set_tests_properties(native_x86_redist_system_directory PROPERTIES TIMEOUT 120 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/redist-prefix32)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86-d3d9-client.exe
                    COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector -fno-builtin
                        -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x86-d3d9-client.exe ${LOADER_SOURCES}/x86_d3d9_client.c -lkernel32
                    DEPENDS ${LOADER_SOURCES}/x86_d3d9_client.c VERBATIM)
                add_custom_target(x86_d3d9_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/x86-d3d9-client.exe)
                # In a folder of its own: the build tree beside the runtime holds the 64-bit DirectSound component as dsound.dll.
                set(x86_dsound_client ${CMAKE_CURRENT_BINARY_DIR}/x86-dsound/client.exe)
                add_custom_command(OUTPUT ${x86_dsound_client}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86-dsound
                    COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector -fno-builtin
                        -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${x86_dsound_client} ${LOADER_SOURCES}/x86_dsound_client.c -lkernel32 -luser32 -ldxguid
                    DEPENDS ${LOADER_SOURCES}/x86_dsound_client.c VERBATIM)
                add_custom_target(x86_dsound_fixture ALL DEPENDS ${x86_dsound_client})
                add_test(NAME native_x86_dsound COMMAND raven --run-process --execution=native ${x86_dsound_client})
                set_tests_properties(native_x86_dsound PROPERTIES TIMEOUT 30 ENVIRONMENT RAVEN_AUDIO=null PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # The thread alerts found by name in a 32-bit program that does not import them.
                set(x86_alert_lookup_client ${CMAKE_CURRENT_BINARY_DIR}/x86-alert-lookup/client.exe)
                add_custom_command(OUTPUT ${x86_alert_lookup_client}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86-alert-lookup
                    COMMAND ${RAVEN_MINGW32} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${x86_alert_lookup_client} ${LOADER_SOURCES}/alert_lookup_client.c -lkernel32 -lgcc
                    DEPENDS ${LOADER_SOURCES}/alert_lookup_client.c VERBATIM)
                add_custom_target(x86_alert_lookup_fixture ALL DEPENDS ${x86_alert_lookup_client})
                add_test(NAME native_x86_alert_lookup COMMAND raven --run-process --execution=native ${x86_alert_lookup_client})
                set_tests_properties(native_x86_alert_lookup PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # Thread priorities in a 32-bit program, CoreMessaging's among them.
                set(x86_thread_priority_client ${CMAKE_CURRENT_BINARY_DIR}/x86-thread-priority/client.exe)
                add_custom_command(OUTPUT ${x86_thread_priority_client}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86-thread-priority
                    COMMAND ${RAVEN_MINGW32} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${x86_thread_priority_client} ${LOADER_SOURCES}/thread_priority_client.c -lkernel32 -lgcc
                    DEPENDS ${LOADER_SOURCES}/thread_priority_client.c VERBATIM)
                add_custom_target(x86_thread_priority_fixture ALL DEPENDS ${x86_thread_priority_client})
                add_test(NAME native_x86_thread_priority COMMAND raven --run-process --execution=native ${x86_thread_priority_client})
                set_tests_properties(native_x86_thread_priority PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # The registers RtlCaptureContext gives a 32-bit caller.
                # A heap a 32-bit program builds over memory of its own, as DirectComposition builds the one it shares with its compositor.
                set(x86_placed_heap_client ${CMAKE_CURRENT_BINARY_DIR}/x86-placed-heap/client.exe)
                add_custom_command(OUTPUT ${x86_placed_heap_client}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86-placed-heap
                    COMMAND ${RAVEN_MINGW32} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${x86_placed_heap_client} ${LOADER_SOURCES}/placed_heap_client.c -lkernel32
                    DEPENDS ${LOADER_SOURCES}/placed_heap_client.c VERBATIM)
                add_custom_target(x86_placed_heap_fixture ALL DEPENDS ${x86_placed_heap_client})
                add_test(NAME native_x86_placed_heap COMMAND raven --run-process --execution=native ${x86_placed_heap_client})
                set_tests_properties(native_x86_placed_heap PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # Delay-loaded imports a 32-bit program resolves one at a time, as XAML resolves XmlLite's.
                set(x86_delay_resolve_client ${CMAKE_CURRENT_BINARY_DIR}/x86-delay-resolve/client.exe)
                add_custom_command(OUTPUT ${x86_delay_resolve_client}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86-delay-resolve
                    COMMAND ${RAVEN_MINGW32} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${x86_delay_resolve_client} ${LOADER_SOURCES}/delay_resolve_client.c -lkernel32
                    DEPENDS ${LOADER_SOURCES}/delay_resolve_client.c VERBATIM)
                add_custom_target(x86_delay_resolve_fixture ALL DEPENDS ${x86_delay_resolve_client})
                add_test(NAME native_x86_delay_resolve COMMAND raven --run-process --execution=native ${x86_delay_resolve_client})
                set_tests_properties(native_x86_delay_resolve PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # The ntdll forms of the slim reader/writer lock calls in a 32-bit program, as WinUI's composition imports them.
                set(x86_rtl_srw_client ${CMAKE_CURRENT_BINARY_DIR}/x86-rtl-srw/client.exe)
                add_custom_command(OUTPUT ${x86_rtl_srw_client}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86-rtl-srw
                    COMMAND ${RAVEN_MINGW32} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${x86_rtl_srw_client} ${LOADER_SOURCES}/rtl_srw_client.c -lkernel32
                    DEPENDS ${LOADER_SOURCES}/rtl_srw_client.c VERBATIM)
                add_custom_target(x86_rtl_srw_fixture ALL DEPENDS ${x86_rtl_srw_client})
                add_test(NAME native_x86_rtl_srw COMMAND raven --run-process --execution=native ${x86_rtl_srw_client})
                set_tests_properties(native_x86_rtl_srw PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # user32's private numbered entries pop what their 32-bit callers push, as WinUI's input libraries call them.
                set(x86_user32_ordinals_client ${CMAKE_CURRENT_BINARY_DIR}/x86-user32-ordinals/client.exe)
                add_custom_command(OUTPUT ${x86_user32_ordinals_client}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86-user32-ordinals
                    COMMAND ${RAVEN_MINGW32} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${x86_user32_ordinals_client} ${LOADER_SOURCES}/user32_ordinals_client.c -lkernel32
                    DEPENDS ${LOADER_SOURCES}/user32_ordinals_client.c VERBATIM)
                add_custom_target(x86_user32_ordinals_fixture ALL DEPENDS ${x86_user32_ordinals_client})
                add_test(NAME native_x86_user32_ordinals COMMAND raven --run-process --execution=native ${x86_user32_ordinals_client})
                set_tests_properties(native_x86_user32_ordinals PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # A 32-bit thread keeps its registers across a wait while another thread runs, as CoreMessaging waits on a reply.
                set(x86_wait_registers_client ${CMAKE_CURRENT_BINARY_DIR}/x86-wait-registers/client.exe)
                add_custom_command(OUTPUT ${x86_wait_registers_client}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86-wait-registers
                    COMMAND ${RAVEN_MINGW32} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${x86_wait_registers_client} ${LOADER_SOURCES}/wait_registers_client.c -lkernel32
                    DEPENDS ${LOADER_SOURCES}/wait_registers_client.c VERBATIM)
                add_custom_target(x86_wait_registers_fixture ALL DEPENDS ${x86_wait_registers_client})
                add_test(NAME native_x86_wait_registers COMMAND raven --run-process --execution=native ${x86_wait_registers_client})
                set_tests_properties(native_x86_wait_registers PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # The 64-bit arithmetic and stack helpers of the 32-bit ntdll, as WinUI's input library imports them.
                set(x86_ntdll_helpers_client ${CMAKE_CURRENT_BINARY_DIR}/x86-ntdll-helpers/client.exe)
                add_custom_command(OUTPUT ${x86_ntdll_helpers_client}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86-ntdll-helpers
                    COMMAND ${RAVEN_MINGW32} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${x86_ntdll_helpers_client} ${LOADER_SOURCES}/ntdll_helpers_client.c -lkernel32 -lgcc
                    DEPENDS ${LOADER_SOURCES}/ntdll_helpers_client.c VERBATIM)
                add_custom_target(x86_ntdll_helpers_fixture ALL DEPENDS ${x86_ntdll_helpers_client})
                add_test(NAME native_x86_ntdll_helpers COMMAND raven --run-process --execution=native ${x86_ntdll_helpers_client})
                set_tests_properties(native_x86_ntdll_helpers PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # A library already loaded is the same image when asked for by its full path, as WinUI asks for CoreMessagingXP.
                set(x86_path_once ${CMAKE_CURRENT_BINARY_DIR}/x86-path-once)
                add_custom_command(OUTPUT ${x86_path_once}/client.exe ${x86_path_once}/path-once-import.dll ${x86_path_once}/path-once-later.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${x86_path_once}
                    COMMAND ${RAVEN_MINGW32} -O1 -shared -nostdlib -fno-stack-protector -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp
                        -o ${x86_path_once}/path-once-import.dll ${LOADER_SOURCES}/path_once_library.c -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} -O1 -shared -nostdlib -fno-stack-protector -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp
                        -o ${x86_path_once}/path-once-later.dll ${LOADER_SOURCES}/path_once_library.c -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${x86_path_once}/client.exe ${LOADER_SOURCES}/path_once_client.c ${x86_path_once}/path-once-import.dll -lkernel32 -lgcc
                    DEPENDS ${LOADER_SOURCES}/path_once_client.c ${LOADER_SOURCES}/path_once_library.c VERBATIM)
                add_custom_target(x86_path_once_fixture ALL DEPENDS ${x86_path_once}/client.exe)
                add_test(NAME native_x86_path_once COMMAND raven --run-process --execution=native ${x86_path_once}/client.exe)
                set_tests_properties(native_x86_path_once PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # The splay and AVL generic tables of ntdll for a 32-bit program, as WinUI's composition libraries use them.
                set(x86_generic_tables_client ${CMAKE_CURRENT_BINARY_DIR}/x86-generic-tables/client.exe)
                add_custom_command(OUTPUT ${x86_generic_tables_client}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86-generic-tables
                    COMMAND ${RAVEN_MINGW32} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${x86_generic_tables_client} ${LOADER_SOURCES}/generic_tables_client.c -lkernel32 -lgcc
                    DEPENDS ${LOADER_SOURCES}/generic_tables_client.c VERBATIM)
                add_custom_target(x86_generic_tables_fixture ALL DEPENDS ${x86_generic_tables_client})
                add_test(NAME native_x86_generic_tables COMMAND raven --run-process --execution=native ${x86_generic_tables_client})
                set_tests_properties(native_x86_generic_tables PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # The SSE2 math entry points of the 32-bit C runtime, with their arguments and results in xmm registers.
                set(x86_sse2_math_client ${CMAKE_CURRENT_BINARY_DIR}/x86-sse2-math/client.exe)
                add_custom_command(OUTPUT ${x86_sse2_math_client}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86-sse2-math
                    COMMAND ${RAVEN_MINGW32} -O1 -msse2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${x86_sse2_math_client} ${LOADER_SOURCES}/sse2_math_client.c -lkernel32 -lgcc
                    DEPENDS ${LOADER_SOURCES}/sse2_math_client.c VERBATIM)
                add_custom_target(x86_sse2_math_fixture ALL DEPENDS ${x86_sse2_math_client})
                add_test(NAME native_x86_sse2_math COMMAND raven --run-process --execution=native ${x86_sse2_math_client})
                set_tests_properties(native_x86_sse2_math PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                set(x86_capture_context_client ${CMAKE_CURRENT_BINARY_DIR}/x86-capture-context/client.exe)
                add_custom_command(OUTPUT ${x86_capture_context_client}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86-capture-context
                    COMMAND ${RAVEN_MINGW32} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${x86_capture_context_client} ${LOADER_SOURCES}/capture_context_client.c -lkernel32 -lgcc
                    DEPENDS ${LOADER_SOURCES}/capture_context_client.c VERBATIM)
                add_custom_target(x86_capture_context_fixture ALL DEPENDS ${x86_capture_context_client})
                add_test(NAME native_x86_capture_context COMMAND raven --run-process --execution=native ${x86_capture_context_client})
                set_tests_properties(native_x86_capture_context PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # Direct2D, DirectWrite and Windows Animation in the system directory of a 32-bit program, as WinUI's CoreMessaging asks for them.
                set(x86_system_graphics_client ${CMAKE_CURRENT_BINARY_DIR}/x86-system-graphics/client.exe)
                add_custom_command(OUTPUT ${x86_system_graphics_client}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86-system-graphics
                    COMMAND ${RAVEN_MINGW32} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${x86_system_graphics_client} ${LOADER_SOURCES}/system_graphics_client.c -lkernel32 -lgcc
                    DEPENDS ${LOADER_SOURCES}/system_graphics_client.c VERBATIM)
                add_custom_target(x86_system_graphics_fixture ALL DEPENDS ${x86_system_graphics_client})
                add_test(NAME native_x86_system_graphics COMMAND raven --run-process --execution=native ${x86_system_graphics_client})
                set_tests_properties(native_x86_system_graphics PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # ntdll's generic tables and compiler helpers for 32-bit programs, from the sources of the guest RTL that serves 64-bit ones.
                set(rtl_source ${PROJECT_SOURCE_DIR}/native/guest/raven-rtl)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-rtl32.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW32} -O2 -ffreestanding -fno-builtin -shared -nostdlib -I${rtl_source} -ffile-prefix-map=${PROJECT_SOURCE_DIR}=raven
                        -Wl,--kill-at,--entry,0,--image-base,0x1a100000,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-rtl32.dll
                        ${rtl_source}/splay.c ${rtl_source}/tables.c ${rtl_source}/memory.c ${rtl_source}/x86_helpers.c ${rtl_source}/raven-rtl32.def -lgcc
                    DEPENDS ${rtl_source}/splay.c ${rtl_source}/tables.c ${rtl_source}/memory.c ${rtl_source}/x86_helpers.c ${rtl_source}/raven_rtl.h ${rtl_source}/raven-rtl32.def VERBATIM)
                add_custom_target(x86_rtl_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-rtl32.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-rtl32.dll)
                # The 32-bit C runtime component sits beside the runtime and is loaded when a 32-bit library imports ucrtbase or an API set.
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/ucrtbase32.dll
                    COMMAND ${RAVEN_MINGW32} -c -O2 -w -ffreestanding -fno-builtin -ffile-prefix-map=${PROJECT_SOURCE_DIR}=raven
                        ${PROJECT_SOURCE_DIR}/native/guest/raven-crt/ucrtbase.c -o ${CMAKE_CURRENT_BINARY_DIR}/ucrtbase32.o
                    COMMAND ${RAVEN_MINGW32} -shared -nostdlib -Wl,--entry,_DllMain@12,--image-base,0x1fc00000,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/ucrtbase32.dll ${CMAKE_CURRENT_BINARY_DIR}/ucrtbase32.o ${PROJECT_SOURCE_DIR}/native/guest/raven-crt/ucrtbase32.def -lkernel32 -lgcc
                    DEPENDS ${PROJECT_SOURCE_DIR}/native/guest/raven-crt/ucrtbase32.def ${PROJECT_SOURCE_DIR}/native/guest/raven-crt/ucrtbase.c ${PROJECT_SOURCE_DIR}/native/guest/raven-crt/ucrtbase_float.c ${PROJECT_SOURCE_DIR}/native/guest/raven-crt/ucrtbase_io.c ${PROJECT_SOURCE_DIR}/native/guest/raven-crt/ucrtbase_legacy.c ${PROJECT_SOURCE_DIR}/native/guest/raven-crt/ucrtbase_msvcrt.c ${PROJECT_SOURCE_DIR}/native/guest/raven-crt/ucrtbase_cpp.c ${PROJECT_SOURCE_DIR}/native/guest/raven-crt/ucrtbase_cxx.c ${PROJECT_SOURCE_DIR}/native/guest/raven-crt/ucrtbase_more.c ${PROJECT_SOURCE_DIR}/native/guest/raven-crt/ucrtbase_fiber.c ${PROJECT_SOURCE_DIR}/native/guest/raven-crt/ucrtbase_office.c ${PROJECT_SOURCE_DIR}/native/guest/raven-crt/ucrtbase_vc2022.c VERBATIM)
                add_custom_target(x86_ucrt_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/ucrtbase32.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/ucrtbase32.dll)
                # mscoree.dll, the system's entry to the .NET Framework, for each width: it hands every call to the shim implementation the
                # installed Framework brings.
                set(mscoree_source ${PROJECT_SOURCE_DIR}/native/guest/raven-mscoree)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/mscoree.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/mscoree.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW64} -O2 -shared -nostdlib -ffile-prefix-map=${PROJECT_SOURCE_DIR}=raven -Wl,--entry,DllMain,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/mscoree.dll ${mscoree_source}/mscoree.c ${mscoree_source}/mscoree64.def -lkernel32 -luser32 -ladvapi32
                    COMMAND ${RAVEN_MINGW32} -O2 -shared -nostdlib -ffile-prefix-map=${PROJECT_SOURCE_DIR}=raven -Wl,--entry,_DllMain@12,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x86/mscoree.dll ${mscoree_source}/mscoree.c ${mscoree_source}/mscoree32.def -lkernel32 -luser32 -ladvapi32
                    DEPENDS ${mscoree_source}/mscoree.c ${mscoree_source}/mscoree64.def ${mscoree_source}/mscoree32.def VERBATIM)
                add_custom_target(mscoree_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/mscoree.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/mscoree.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/mscoree.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/mscoree.dll)
                # taskschd.dll, the Task Scheduler's classes, for each width: Raven code on the public headers that keeps tasks as XML under
                # System32\Tasks. Its trace of methods nobody wrote goes to the runtime through ravenhost.dll.
                set(taskschd_source ${PROJECT_SOURCE_DIR}/native/guest/raven-taskschd)
                find_program(RAVEN_DLLTOOL x86_64-w64-mingw32-dlltool)
                find_program(RAVEN_DLLTOOL32 i686-w64-mingw32-dlltool)
                set(taskschd_flags -O2 -Wall -Wno-unused-function -Wno-unused-variable -Wno-unused-parameter -ffreestanding -fno-builtin -shared -nostdlib
                    -ffile-prefix-map=${PROJECT_SOURCE_DIR}=raven)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/taskschd.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/taskschd.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_DLLTOOL} -d ${taskschd_source}/ravenhost64.def -l ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-taskschd64.a
                    COMMAND ${RAVEN_DLLTOOL32} -k -d ${taskschd_source}/ravenhost32.def -l ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-taskschd32.a
                    COMMAND ${RAVEN_MINGW64} ${taskschd_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/taskschd.dll
                        ${taskschd_source}/taskschd.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c ${taskschd_source}/taskschd64.def
                        ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-taskschd64.a -loleaut32 -ladvapi32 -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${taskschd_flags} -Wl,--entry,_DllMain@12,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/taskschd.dll
                        ${taskschd_source}/taskschd.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c ${taskschd_source}/taskschd32.def
                        ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-taskschd32.a -loleaut32 -ladvapi32 -lkernel32 -lgcc
                    DEPENDS ${taskschd_source}/taskschd.c ${taskschd_source}/taskschd_tables.h ${taskschd_source}/taskschd64.def ${taskschd_source}/taskschd32.def
                        ${taskschd_source}/ravenhost64.def ${taskschd_source}/ravenhost32.def VERBATIM)
                add_custom_target(taskschd_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/taskschd.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/taskschd.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/taskschd.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/taskschd.dll)
                # webservices.dll, the XML reading of the Web Services API, for each width: Raven code on the public headers.
                set(webservices_source ${PROJECT_SOURCE_DIR}/native/guest/raven-webservices)
                set(webservices_flags -O2 -Wall -Wno-unused-parameter -ffreestanding -fno-builtin -shared -nostdlib -ffile-prefix-map=${PROJECT_SOURCE_DIR}=raven)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/webservices.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/webservices.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW64} ${webservices_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/webservices.dll
                        ${webservices_source}/webservices.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${webservices_flags} -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/webservices.dll
                        ${webservices_source}/webservices.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lkernel32 -lgcc
                    DEPENDS ${webservices_source}/webservices.c VERBATIM)
                add_custom_target(webservices_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/webservices.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/webservices.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/webservices.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/webservices.dll)
                foreach(width 64 32)
                    set(webservices_client ${CMAKE_CURRENT_BINARY_DIR}/webservices-client${width}.exe)
                    if(width EQUAL 64)
                        set(webservices_compiler ${RAVEN_MINGW64})
                        set(webservices_entry raven_entry)
                    else()
                        set(webservices_compiler ${RAVEN_MINGW32})
                        set(webservices_entry _raven_entry)
                    endif()
                    add_custom_command(OUTPUT ${webservices_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${webservices_client} ${LOADER_SOURCES}/webservices_client.c -lwebservices -lkernel32
                        DEPENDS ${LOADER_SOURCES}/webservices_client.c VERBATIM)
                    add_custom_target(webservices_fixture${width} ALL DEPENDS ${webservices_client} webservices_component)
                    add_test(NAME native_webservices_x${width} COMMAND raven --run-process --execution=native ${webservices_client})
                    set_tests_properties(native_webservices_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(class_info_client ${CMAKE_CURRENT_BINARY_DIR}/class-info${width}.exe)
                    add_custom_command(OUTPUT ${class_info_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${class_info_client} ${LOADER_SOURCES}/class_info_client.c -luser32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/class_info_client.c VERBATIM)
                    add_custom_target(class_info_fixture${width} ALL DEPENDS ${class_info_client})
                    add_test(NAME native_class_info_x${width} COMMAND raven --run-process --execution=native ${class_info_client})
                    set_tests_properties(native_class_info_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(dbcs_client ${CMAKE_CURRENT_BINARY_DIR}/dbcs${width}.exe)
                    add_custom_command(OUTPUT ${dbcs_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${dbcs_client} ${LOADER_SOURCES}/dbcs_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/dbcs_client.c VERBATIM)
                    add_custom_target(dbcs_fixture${width} ALL DEPENDS ${dbcs_client})
                    add_test(NAME native_dbcs_x${width} COMMAND raven --run-process --execution=native ${dbcs_client})
                    set_tests_properties(native_dbcs_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # In a folder of its own: the libraries beside a program count as its imports, and those of the build tree use comctl32.
                    set(late_controls_client ${CMAKE_CURRENT_BINARY_DIR}/late-comctl32-${width}/client.exe)
                    add_custom_command(OUTPUT ${late_controls_client}
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/late-comctl32-${width}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${late_controls_client} ${LOADER_SOURCES}/late_comctl32_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/late_comctl32_client.c VERBATIM)
                    add_custom_target(late_comctl32_fixture${width} ALL DEPENDS ${late_controls_client})
                    add_test(NAME native_late_comctl32_x${width} COMMAND raven --run-process --execution=native ${late_controls_client})
                    set_tests_properties(native_late_comctl32_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # A library loaded after start from beside its program, as PDF-XChange Editor loads its core, binds what it imports from the
                    # directory services by number and from the HTTP server, audio compression and color management libraries by name, with
                    # ntdll's keyed events and, in 64-bit processes, the path function of the path API set that allocates its result.
                    set(late_imports_dir ${CMAKE_CURRENT_BINARY_DIR}/late-imports-${width})
                    if(width EQUAL 64)
                        set(late_imports_dlltool ${RAVEN_DLLTOOL})
                        set(late_imports_entry DllMain)
                        set(late_imports_path -lpathcch)
                    else()
                        set(late_imports_dlltool ${RAVEN_DLLTOOL32} -k)
                        set(late_imports_entry _DllMain@12)
                        set(late_imports_path)
                    endif()
                    add_custom_command(OUTPUT ${late_imports_dir}/client.exe ${late_imports_dir}/late-imports.dll
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${late_imports_dir}
                        COMMAND ${late_imports_dlltool} -d ${LOADER_SOURCES}/late_activeds${width}.def -l ${CMAKE_CURRENT_BINARY_DIR}/late-activeds${width}.a
                        COMMAND ${webservices_compiler} -shared -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${late_imports_entry},--no-insert-timestamp
                            -o ${late_imports_dir}/late-imports.dll ${LOADER_SOURCES}/late_imports.c ${CMAKE_CURRENT_BINARY_DIR}/late-activeds${width}.a
                            -lhttpapi -lmsacm32 -lmscms ${late_imports_path} -lntdll -lkernel32
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${late_imports_dir}/client.exe ${LOADER_SOURCES}/late_imports_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/late_imports.c ${LOADER_SOURCES}/late_imports_client.c ${LOADER_SOURCES}/late_activeds${width}.def VERBATIM)
                    add_custom_target(late_imports_fixture${width} ALL DEPENDS ${late_imports_dir}/client.exe ${late_imports_dir}/late-imports.dll)
                    add_test(NAME native_late_system_imports_x${width} COMMAND raven --run-process --execution=native ${late_imports_dir}/client.exe)
                    set_tests_properties(native_late_system_imports_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # A library loaded after start whose import is forwarded to a library nothing has loaded yet.
                    set(forwarded_dir ${CMAKE_CURRENT_BINARY_DIR}/forwarded-import-${width})
                    add_custom_command(OUTPUT ${forwarded_dir}/client.exe ${forwarded_dir}/forwarded-import.dll
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${forwarded_dir}
                        COMMAND ${late_imports_dlltool} -d ${LOADER_SOURCES}/forwarded_import${width}.def -l ${CMAKE_CURRENT_BINARY_DIR}/forwarded-import${width}.a
                        COMMAND ${webservices_compiler} -shared -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${late_imports_entry},--no-insert-timestamp
                            -o ${forwarded_dir}/forwarded-import.dll ${LOADER_SOURCES}/forwarded_import.c ${CMAKE_CURRENT_BINARY_DIR}/forwarded-import${width}.a -lkernel32
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${forwarded_dir}/client.exe ${LOADER_SOURCES}/forwarded_import_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/forwarded_import.c ${LOADER_SOURCES}/forwarded_import_client.c ${LOADER_SOURCES}/forwarded_import${width}.def
                        VERBATIM)
                    add_custom_target(forwarded_import_fixture${width} ALL DEPENDS ${forwarded_dir}/client.exe ${forwarded_dir}/forwarded-import.dll)
                    add_test(NAME native_forwarded_import_x${width} COMMAND raven --run-process --execution=native ${forwarded_dir}/client.exe)
                    set_tests_properties(native_forwarded_import_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(app_languages_client ${CMAKE_CURRENT_BINARY_DIR}/app-languages${width}.exe)
                    add_custom_command(OUTPUT ${app_languages_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${app_languages_client} ${LOADER_SOURCES}/app_languages_client.c -lruntimeobject -lkernel32
                        DEPENDS ${LOADER_SOURCES}/app_languages_client.c VERBATIM)
                    add_custom_target(app_languages_fixture${width} ALL DEPENDS ${app_languages_client})
                    add_test(NAME native_app_languages_x${width} COMMAND raven --run-process --execution=native ${app_languages_client})
                    set_tests_properties(native_app_languages_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(font_languages_client ${CMAKE_CURRENT_BINARY_DIR}/font-languages${width}.exe)
                    add_custom_command(OUTPUT ${font_languages_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${font_languages_client} ${LOADER_SOURCES}/font_languages_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/font_languages_client.c VERBATIM)
                    add_custom_target(font_languages_fixture${width} ALL DEPENDS ${font_languages_client})
                    add_test(NAME native_font_languages_x${width} COMMAND raven --run-process --execution=native ${font_languages_client})
                    set_tests_properties(native_font_languages_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(rotated_text_client ${CMAKE_CURRENT_BINARY_DIR}/rotated-text${width}.exe)
                    add_custom_command(OUTPUT ${rotated_text_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${rotated_text_client} ${LOADER_SOURCES}/rotated_text_client.c -lgdi32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/rotated_text_client.c VERBATIM)
                    add_custom_target(rotated_text_fixture${width} ALL DEPENDS ${rotated_text_client})
                    add_test(NAME native_rotated_text_x${width} COMMAND raven --run-process --execution=native ${rotated_text_client})
                    set_tests_properties(native_rotated_text_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(glyph_index_client ${CMAKE_CURRENT_BINARY_DIR}/glyph-index${width}.exe)
                    add_custom_command(OUTPUT ${glyph_index_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${glyph_index_client} ${LOADER_SOURCES}/glyph_index_client.c -lusp10 -lgdi32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/glyph_index_client.c VERBATIM)
                    add_custom_target(glyph_index_fixture${width} ALL DEPENDS ${glyph_index_client})
                    add_test(NAME native_glyph_index_x${width} COMMAND raven --run-process --execution=native ${glyph_index_client})
                    set_tests_properties(native_glyph_index_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(font_file_client ${CMAKE_CURRENT_BINARY_DIR}/font-file${width}.exe)
                    add_custom_command(OUTPUT ${font_file_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${font_file_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/font_file_client.c -lgdi32 -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/font_file_client.c VERBATIM)
                    add_custom_target(font_file_fixture_x${width} ALL DEPENDS ${font_file_client})
                    add_test(NAME native_font_file_x${width} COMMAND raven --run-process --execution=native ${font_file_client})
                    set_tests_properties(native_font_file_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/font-file-prefix${width})
                    set(dialog_font_client ${CMAKE_CURRENT_BINARY_DIR}/dialog-font${width}.exe)
                    add_custom_command(OUTPUT ${dialog_font_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${dialog_font_client} ${LOADER_SOURCES}/dialog_font_client.c -lgdi32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/dialog_font_client.c VERBATIM)
                    add_custom_target(dialog_font_fixture${width} ALL DEPENDS ${dialog_font_client})
                    add_test(NAME native_dialog_font_x${width} COMMAND raven --run-process --execution=native ${dialog_font_client})
                    set_tests_properties(native_dialog_font_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(active_stacking_client ${CMAKE_CURRENT_BINARY_DIR}/active-stacking${width}.exe)
                    add_custom_command(OUTPUT ${active_stacking_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${active_stacking_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/active_stacking_client.c -luser32 -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/active_stacking_client.c VERBATIM)
                    add_custom_target(active_stacking_fixture_x${width} ALL DEPENDS ${active_stacking_client})
                    add_test(NAME native_active_stacking_x${width} COMMAND raven --run-process --execution=native ${active_stacking_client})
                    set_tests_properties(native_active_stacking_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/active-stacking-prefix${width})
                    set(cross_window_client ${CMAKE_CURRENT_BINARY_DIR}/cross-window${width}.exe)
                    add_custom_command(OUTPUT ${cross_window_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${cross_window_client} ${LOADER_SOURCES}/cross_window_client.c -luser32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/cross_window_client.c VERBATIM)
                    add_custom_target(cross_window_fixture${width} ALL DEPENDS ${cross_window_client})
                    add_test(NAME native_cross_window_x${width} COMMAND raven --run-process --execution=native --timeout-ms=30000 ${cross_window_client})
                    set_tests_properties(native_cross_window_x${width} PROPERTIES TIMEOUT 40 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # A layered window updated from another thread while its owner waits without a message loop (layered_cross_thread_client.c).
                    set(layered_cross_thread_client ${CMAKE_CURRENT_BINARY_DIR}/layered-cross-thread${width}.exe)
                    add_custom_command(OUTPUT ${layered_cross_thread_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${layered_cross_thread_client} ${LOADER_SOURCES}/layered_cross_thread_client.c -lgdi32 -luser32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/layered_cross_thread_client.c VERBATIM)
                    add_custom_target(layered_cross_thread_fixture${width} ALL DEPENDS ${layered_cross_thread_client})
                    add_test(NAME native_layered_cross_thread_x${width} COMMAND raven --run-process --execution=native --timeout-ms=30000 ${layered_cross_thread_client})
                    set_tests_properties(native_layered_cross_thread_x${width} PROPERTIES TIMEOUT 40 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/layered-cross-thread-prefix${width})
                    set(rebar_rows_client ${CMAKE_CURRENT_BINARY_DIR}/rebar-rows${width}.exe)
                    add_custom_command(OUTPUT ${rebar_rows_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${rebar_rows_client} ${LOADER_SOURCES}/rebar_rows_client.c -lcomctl32 -luser32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/rebar_rows_client.c VERBATIM)
                    add_custom_target(rebar_rows_fixture${width} ALL DEPENDS ${rebar_rows_client})
                    add_test(NAME native_rebar_rows_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${rebar_rows_client})
                    set_tests_properties(native_rebar_rows_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(file_panel_client ${CMAKE_CURRENT_BINARY_DIR}/file-panel${width}.exe)
                    add_custom_command(OUTPUT ${file_panel_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${file_panel_client} ${LOADER_SOURCES}/file_panel_client.c -lcomctl32 -luser32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/file_panel_client.c VERBATIM)
                    add_custom_target(file_panel_fixture${width} ALL DEPENDS ${file_panel_client})
                    add_test(NAME native_file_panel_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${file_panel_client})
                    set_tests_properties(native_file_panel_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(listview_selection_client ${CMAKE_CURRENT_BINARY_DIR}/listview-selection${width}.exe)
                    add_custom_command(OUTPUT ${listview_selection_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${listview_selection_client} ${LOADER_SOURCES}/listview_selection_client.c -lcomctl32 -luser32 -lgdi32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/listview_selection_client.c VERBATIM)
                    add_custom_target(listview_selection_fixture${width} ALL DEPENDS ${listview_selection_client})
                    add_test(NAME native_listview_selection_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${listview_selection_client})
                    set_tests_properties(native_listview_selection_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(draw_text_client ${CMAKE_CURRENT_BINARY_DIR}/draw-text${width}.exe)
                    add_custom_command(OUTPUT ${draw_text_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${draw_text_client} ${LOADER_SOURCES}/draw_text_client.c -luser32 -lgdi32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/draw_text_client.c VERBATIM)
                    add_custom_target(draw_text_fixture${width} ALL DEPENDS ${draw_text_client})
                    add_test(NAME native_draw_text_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${draw_text_client})
                    set_tests_properties(native_draw_text_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(tooltip_empty_client ${CMAKE_CURRENT_BINARY_DIR}/tooltip-empty${width}.exe)
                    add_custom_command(OUTPUT ${tooltip_empty_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${tooltip_empty_client} ${LOADER_SOURCES}/tooltip_empty_client.c -lcomctl32 -luser32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/tooltip_empty_client.c VERBATIM)
                    add_custom_target(tooltip_empty_fixture${width} ALL DEPENDS ${tooltip_empty_client})
                    add_test(NAME native_tooltip_empty_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${tooltip_empty_client})
                    set_tests_properties(native_tooltip_empty_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(mdi_maximize_client ${CMAKE_CURRENT_BINARY_DIR}/mdi-maximize${width}.exe)
                    add_custom_command(OUTPUT ${mdi_maximize_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${mdi_maximize_client} ${LOADER_SOURCES}/mdi_maximize_client.c -luser32 -lgdi32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/mdi_maximize_client.c VERBATIM)
                    add_custom_target(mdi_maximize_fixture${width} ALL DEPENDS ${mdi_maximize_client})
                    add_test(NAME native_mdi_maximize_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${mdi_maximize_client})
                    set_tests_properties(native_mdi_maximize_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(combo_selection_client ${CMAKE_CURRENT_BINARY_DIR}/combo-selection${width}.exe)
                    add_custom_command(OUTPUT ${combo_selection_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${combo_selection_client} ${LOADER_SOURCES}/combo_selection_client.c -luser32 -lgdi32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/combo_selection_client.c VERBATIM)
                    add_custom_target(combo_selection_fixture${width} ALL DEPENDS ${combo_selection_client})
                    add_test(NAME native_combo_selection_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${combo_selection_client})
                    set_tests_properties(native_combo_selection_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(frame_only_client ${CMAKE_CURRENT_BINARY_DIR}/frame-only${width}.exe)
                    add_custom_command(OUTPUT ${frame_only_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${frame_only_client} ${LOADER_SOURCES}/frame_only_client.c -luser32 -lgdi32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/frame_only_client.c VERBATIM)
                    add_custom_target(frame_only_fixture${width} ALL DEPENDS ${frame_only_client})
                    add_test(NAME native_frame_only_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${frame_only_client})
                    set_tests_properties(native_frame_only_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(scroll_dc_client ${CMAKE_CURRENT_BINARY_DIR}/scroll-dc${width}.exe)
                    add_custom_command(OUTPUT ${scroll_dc_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${scroll_dc_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/scroll_dc_client.c -lgdi32 -luser32 -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/scroll_dc_client.c VERBATIM)
                    add_custom_target(scroll_dc_fixture_x${width} ALL DEPENDS ${scroll_dc_client})
                    add_test(NAME native_scroll_dc_x${width} COMMAND raven --run-process --execution=native ${scroll_dc_client})
                    set_tests_properties(native_scroll_dc_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/scroll-dc-prefix${width})
                    set(opaque_rect_client ${CMAKE_CURRENT_BINARY_DIR}/opaque-rect${width}.exe)
                    add_custom_command(OUTPUT ${opaque_rect_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${opaque_rect_client} ${LOADER_SOURCES}/opaque_rect_client.c -lgdi32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/opaque_rect_client.c VERBATIM)
                    add_custom_target(opaque_rect_fixture${width} ALL DEPENDS ${opaque_rect_client})
                    add_test(NAME native_opaque_rect_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${opaque_rect_client})
                    set_tests_properties(native_opaque_rect_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(lasting_daylight_client ${CMAKE_CURRENT_BINARY_DIR}/lasting-daylight${width}.exe)
                    add_custom_command(OUTPUT ${lasting_daylight_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${lasting_daylight_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/lasting_daylight_client.c -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/lasting_daylight_client.c VERBATIM)
                    add_custom_target(lasting_daylight_fixture_x${width} ALL DEPENDS ${lasting_daylight_client})
                    # The zone is read from the test's prefix, which the confined runtime may read.
                    configure_file(${PROJECT_SOURCE_DIR}/testdata/timezone/lasting-daylight.tzif
                        ${CMAKE_CURRENT_BINARY_DIR}/lasting-daylight-prefix${width}/lasting-daylight.tzif COPYONLY)
                    add_test(NAME native_lasting_daylight_x${width} COMMAND raven --run-process --execution=native ${lasting_daylight_client})
                    set_tests_properties(native_lasting_daylight_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/lasting-daylight-prefix${width};TZ=:${CMAKE_CURRENT_BINARY_DIR}/lasting-daylight-prefix${width}/lasting-daylight.tzif")
                    set(help_quit_client ${CMAKE_CURRENT_BINARY_DIR}/help-quit${width}.exe)
                    add_custom_command(OUTPUT ${help_quit_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${help_quit_client} ${LOADER_SOURCES}/help_quit_client.c -luser32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/help_quit_client.c VERBATIM)
                    add_custom_target(help_quit_fixture${width} ALL DEPENDS ${help_quit_client})
                    add_test(NAME native_help_quit_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${help_quit_client})
                    set_tests_properties(native_help_quit_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(fault_continue_client ${CMAKE_CURRENT_BINARY_DIR}/fault-continue${width}.exe)
                    add_custom_command(OUTPUT ${fault_continue_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${fault_continue_client} ${LOADER_SOURCES}/fault_continue_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/fault_continue_client.c VERBATIM)
                    add_custom_target(fault_continue_fixture${width} ALL DEPENDS ${fault_continue_client})
                    add_test(NAME native_fault_continue_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${fault_continue_client})
                    set_tests_properties(native_fault_continue_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(forwarded_stub_client ${CMAKE_CURRENT_BINARY_DIR}/forwarded-stub${width}.exe)
                    add_custom_command(OUTPUT ${forwarded_stub_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${forwarded_stub_client} ${LOADER_SOURCES}/forwarded_stub_client.c -luser32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/forwarded_stub_client.c VERBATIM)
                    add_custom_target(forwarded_stub_fixture${width} ALL DEPENDS ${forwarded_stub_client})
                    add_test(NAME native_forwarded_stub_x${width} COMMAND raven --run-process --execution=native --timeout-ms=5000 ${forwarded_stub_client})
                    set_tests_properties(native_forwarded_stub_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(fault_loop_client ${CMAKE_CURRENT_BINARY_DIR}/fault-loop${width}.exe)
                    add_custom_command(OUTPUT ${fault_loop_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${fault_loop_client} ${LOADER_SOURCES}/fault_loop_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/fault_loop_client.c VERBATIM)
                    add_custom_target(fault_loop_fixture${width} ALL DEPENDS ${fault_loop_client})
                    add_test(NAME native_fault_loop_x${width} COMMAND raven --run-process --execution=native --timeout-ms=1500 ${fault_loop_client})
                    set_tests_properties(native_fault_loop_x${width} PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "raven: native guest fault signal 4 ")
                    set(shell_link_client ${CMAKE_CURRENT_BINARY_DIR}/shell-link${width}.exe)
                    add_custom_command(OUTPUT ${shell_link_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${shell_link_client} ${LOADER_SOURCES}/shell_link_client.c -lole32 -luuid -lkernel32
                        DEPENDS ${LOADER_SOURCES}/shell_link_client.c VERBATIM)
                    add_custom_target(shell_link_fixture${width} ALL DEPENDS ${shell_link_client})
                    add_test(NAME native_shell_link_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${shell_link_client})
                    set_tests_properties(native_shell_link_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(wave_out_client ${CMAKE_CURRENT_BINARY_DIR}/wave-out${width}.exe)
                    add_custom_command(OUTPUT ${wave_out_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${wave_out_client} ${LOADER_SOURCES}/wave_out_client.c -lwinmm -lkernel32
                        DEPENDS ${LOADER_SOURCES}/wave_out_client.c VERBATIM)
                    add_custom_target(wave_out_fixture${width} ALL DEPENDS ${wave_out_client})
                    add_test(NAME native_wave_out_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${wave_out_client})
                    set_tests_properties(native_wave_out_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(crypt_provider_parameter_client ${CMAKE_CURRENT_BINARY_DIR}/crypt-provider-parameter${width}.exe)
                    add_custom_command(OUTPUT ${crypt_provider_parameter_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${crypt_provider_parameter_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/crypt_provider_parameter_client.c -ladvapi32 -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/crypt_provider_parameter_client.c VERBATIM)
                    add_custom_target(crypt_provider_parameter_fixture_x${width} ALL DEPENDS ${crypt_provider_parameter_client})
                    add_test(NAME native_crypt_provider_parameter_x${width} COMMAND raven --run-process --execution=native ${crypt_provider_parameter_client})
                    set_tests_properties(native_crypt_provider_parameter_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/crypt-provider-parameter-prefix${width})
                    set(cert_store_duplicate_client ${CMAKE_CURRENT_BINARY_DIR}/cert-store-duplicate${width}.exe)
                    add_custom_command(OUTPUT ${cert_store_duplicate_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${cert_store_duplicate_client} ${LOADER_SOURCES}/cert_store_duplicate_client.c -lcrypt32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/cert_store_duplicate_client.c VERBATIM)
                    add_custom_target(cert_store_duplicate_fixture${width} ALL DEPENDS ${cert_store_duplicate_client})
                    add_test(NAME native_cert_store_duplicate_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${cert_store_duplicate_client})
                    set_tests_properties(native_cert_store_duplicate_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(cert_sha256_client ${CMAKE_CURRENT_BINARY_DIR}/cert-sha256${width}.exe)
                    add_custom_command(OUTPUT ${cert_sha256_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${cert_sha256_client} ${LOADER_SOURCES}/cert_sha256_client.c -lcrypt32 -lbcrypt -lkernel32
                        DEPENDS ${LOADER_SOURCES}/cert_sha256_client.c VERBATIM)
                    add_custom_target(cert_sha256_fixture${width} ALL DEPENDS ${cert_sha256_client})
                    add_test(NAME native_cert_sha256_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${cert_sha256_client})
                    set_tests_properties(native_cert_sha256_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(cert_chain_duplicate_client ${CMAKE_CURRENT_BINARY_DIR}/cert-chain-duplicate${width}.exe)
                    add_custom_command(OUTPUT ${cert_chain_duplicate_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${cert_chain_duplicate_client} ${LOADER_SOURCES}/cert_chain_duplicate_client.c -lcrypt32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/cert_chain_duplicate_client.c VERBATIM)
                    add_custom_target(cert_chain_duplicate_fixture${width} ALL DEPENDS ${cert_chain_duplicate_client})
                    add_test(NAME native_cert_chain_duplicate_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${cert_chain_duplicate_client})
                    set_tests_properties(native_cert_chain_duplicate_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(cert_system_store_client ${CMAKE_CURRENT_BINARY_DIR}/cert-system-store${width}.exe)
                    add_custom_command(OUTPUT ${cert_system_store_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${cert_system_store_client} ${LOADER_SOURCES}/cert_system_store_client.c -lcrypt32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/cert_system_store_client.c VERBATIM)
                    add_custom_target(cert_system_store_fixture${width} ALL DEPENDS ${cert_system_store_client})
                    add_test(NAME native_cert_system_store_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${cert_system_store_client})
                    set_tests_properties(native_cert_system_store_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(installer_calls_client ${CMAKE_CURRENT_BINARY_DIR}/installer-calls${width}.exe)
                    add_custom_command(OUTPUT ${installer_calls_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${installer_calls_client} ${LOADER_SOURCES}/installer_calls_client.c -lcrypt32 -ladvapi32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/installer_calls_client.c VERBATIM)
                    add_custom_target(installer_calls_fixture${width} ALL DEPENDS ${installer_calls_client})
                    add_test(NAME native_installer_calls_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${installer_calls_client})
                    set_tests_properties(native_installer_calls_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    if(RAVEN_FONT_DIRECTORY)
                        # The program reads a font that lies beside it, in a folder of its own.
                        set(font_memory_dir ${CMAKE_CURRENT_BINARY_DIR}/font-memory${width})
                        set(font_memory_client ${font_memory_dir}/font-memory.exe)
                        add_custom_command(OUTPUT ${font_memory_client}
                            COMMAND ${CMAKE_COMMAND} -E make_directory ${font_memory_dir}
                            COMMAND ${CMAKE_COMMAND} -E copy ${RAVEN_FONT_DIRECTORY}/LiberationSans-Regular.ttf ${font_memory_dir}/font.ttf
                            COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                                -o ${font_memory_client} ${LOADER_SOURCES}/font_memory_client.c -lgdi32 -lkernel32
                            DEPENDS ${LOADER_SOURCES}/font_memory_client.c VERBATIM)
                        add_custom_target(font_memory_fixture${width} ALL DEPENDS ${font_memory_client})
                        add_test(NAME native_font_memory_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${font_memory_client})
                        set_tests_properties(native_font_memory_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    endif()
                    set(slow_start_dir ${CMAKE_CURRENT_BINARY_DIR}/slow-start-${width})
                    add_custom_command(OUTPUT ${slow_start_dir}/client.exe ${slow_start_dir}/slow-start.dll
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${slow_start_dir}
                        COMMAND ${webservices_compiler} -shared -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${late_imports_entry},--no-insert-timestamp
                            -o ${slow_start_dir}/slow-start.dll ${LOADER_SOURCES}/slow_start.c -lkernel32
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${slow_start_dir}/client.exe ${LOADER_SOURCES}/slow_start_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/slow_start.c ${LOADER_SOURCES}/slow_start_client.c VERBATIM)
                    add_custom_target(slow_start_fixture${width} ALL DEPENDS ${slow_start_dir}/client.exe ${slow_start_dir}/slow-start.dll)
                    add_test(NAME native_slow_start_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${slow_start_dir}/client.exe)
                    set_tests_properties(native_slow_start_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(quiet_threads_dir ${CMAKE_CURRENT_BINARY_DIR}/quiet-threads-${width})
                    add_custom_command(OUTPUT ${quiet_threads_dir}/client.exe ${quiet_threads_dir}/quiet-threads.dll ${quiet_threads_dir}/loud-threads.dll
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${quiet_threads_dir}
                        COMMAND ${webservices_compiler} -shared -nostdlib -O1 -fno-builtin -fno-stack-protector -DQUIET -Wl,--entry,${late_imports_entry},--no-insert-timestamp
                            -o ${quiet_threads_dir}/quiet-threads.dll ${LOADER_SOURCES}/quiet_threads.c -lkernel32
                        COMMAND ${webservices_compiler} -shared -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${late_imports_entry},--no-insert-timestamp
                            -o ${quiet_threads_dir}/loud-threads.dll ${LOADER_SOURCES}/quiet_threads.c -lkernel32
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${quiet_threads_dir}/client.exe ${LOADER_SOURCES}/quiet_threads_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/quiet_threads.c ${LOADER_SOURCES}/quiet_threads_client.c VERBATIM)
                    add_custom_target(quiet_threads_fixture${width} ALL DEPENDS ${quiet_threads_dir}/client.exe)
                    add_test(NAME native_quiet_threads_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${quiet_threads_dir}/client.exe)
                    set_tests_properties(native_quiet_threads_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(busy_deadline_client ${CMAKE_CURRENT_BINARY_DIR}/busy-deadline${width}.exe)
                    add_custom_command(OUTPUT ${busy_deadline_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${busy_deadline_client} ${LOADER_SOURCES}/busy_deadline_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/busy_deadline_client.c VERBATIM)
                    add_custom_target(busy_deadline_fixture${width} ALL DEPENDS ${busy_deadline_client})
                    add_test(NAME native_busy_deadline_x${width} COMMAND raven --run-process --execution=native --timeout-ms=30000 ${busy_deadline_client})
                    set_tests_properties(native_busy_deadline_x${width} PROPERTIES TIMEOUT 45 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(directory_changes_client ${CMAKE_CURRENT_BINARY_DIR}/directory-changes${width}.exe)
                    add_custom_command(OUTPUT ${directory_changes_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${directory_changes_client} ${LOADER_SOURCES}/directory_changes_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/directory_changes_client.c VERBATIM)
                    add_custom_target(directory_changes_fixture${width} ALL DEPENDS ${directory_changes_client})
                    add_test(NAME native_directory_changes_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${directory_changes_client})
                    set_tests_properties(native_directory_changes_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(event_wakes_client ${CMAKE_CURRENT_BINARY_DIR}/event-wakes${width}.exe)
                    add_custom_command(OUTPUT ${event_wakes_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${event_wakes_client} ${LOADER_SOURCES}/event_wakes_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/event_wakes_client.c VERBATIM)
                    add_custom_target(event_wakes_fixture${width} ALL DEPENDS ${event_wakes_client})
                    add_test(NAME native_event_wakes_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${event_wakes_client})
                    set_tests_properties(native_event_wakes_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # The same on one processor shared with three busy loops, twenty times: a thread that is ending may wait for the
                    # processor longer than it runs, and the setter still goes on only once it has ended.
                    add_test(NAME native_event_wakes_loaded_x${width} COMMAND sh -c "for hog in 1 2 3 4 5 6; do taskset -c 0 sh -c 'while :; do :; done' & done; status=0; for run in $(seq 80); do out=$(taskset -c 0 \"$1\" --run-process --execution=native --timeout-ms=20000 \"$2\" 2>&1); echo \"$out\" | grep -q \"Native entry returned 0 \" || { status=1; echo FAIL: run $run; echo \"$out\" | tail -3; break; }; done; kill $(jobs -p); echo runs: $run; [ $status = 0 ] && echo PASS: woken threads ended before their setters went on; exit $status" loaded $<TARGET_FILE:raven> ${event_wakes_client})
                    # The two widths take turns: at once on that processor, each would run under twice the load it asks for.
                    set_tests_properties(native_event_wakes_loaded_x${width} PROPERTIES RESOURCE_LOCK raven_first_processor TIMEOUT 400 PASS_REGULAR_EXPRESSION "PASS: woken"
                        ENVIRONMENT RAVEN_PARALLEL=1)
                    add_test(NAME native_event_wakes_table_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${event_wakes_client})
                    set_tests_properties(native_event_wakes_table_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_NTSYNC=0)
                    set(event_wakes_often_client ${CMAKE_CURRENT_BINARY_DIR}/event-wakes-often${width}.exe)
                    add_custom_command(OUTPUT ${event_wakes_often_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${event_wakes_often_client} ${LOADER_SOURCES}/event_wakes_often_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/event_wakes_often_client.c VERBATIM)
                    add_custom_target(event_wakes_often_fixture${width} ALL DEPENDS ${event_wakes_often_client})
                    add_test(NAME native_event_wakes_often_x${width} COMMAND raven --run-process --execution=native --timeout-ms=150000 ${event_wakes_often_client})
                    set_tests_properties(native_event_wakes_often_x${width} PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE
                        PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # On one processor the woken thread may run before the setter looks for who waited.
                    add_test(NAME native_event_wakes_often_pinned_x${width} COMMAND taskset -c 0 $<TARGET_FILE:raven> --run-process --execution=native --timeout-ms=150000 ${event_wakes_often_client})
                    set_tests_properties(native_event_wakes_often_pinned_x${width} PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE
                        PASS_REGULAR_EXPRESSION "Native entry returned 0 " ENVIRONMENT RAVEN_PARALLEL=1)
                    set(event_beside_client ${CMAKE_CURRENT_BINARY_DIR}/event-beside${width}.exe)
                    add_custom_command(OUTPUT ${event_beside_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${event_beside_client} ${LOADER_SOURCES}/event_beside_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/event_beside_client.c VERBATIM)
                    add_custom_target(event_beside_fixture${width} ALL DEPENDS ${event_beside_client})
                    add_test(NAME native_event_beside_x${width} COMMAND raven --run-process --execution=native --timeout-ms=30000 ${event_beside_client})
                    set_tests_properties(native_event_beside_x${width} PROPERTIES TIMEOUT 45 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(cursor_picture_client ${CMAKE_CURRENT_BINARY_DIR}/cursor-picture${width}.exe)
                    add_custom_command(OUTPUT ${cursor_picture_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${cursor_picture_client} ${LOADER_SOURCES}/cursor_picture_client.c -loleaut32 -lole32 -luuid -lgdi32 -luser32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/cursor_picture_client.c VERBATIM)
                    add_custom_target(cursor_picture_fixture${width} ALL DEPENDS ${cursor_picture_client})
                    add_test(NAME native_cursor_picture_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${cursor_picture_client})
                    set_tests_properties(native_cursor_picture_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(memory_lock_client ${CMAKE_CURRENT_BINARY_DIR}/memory-lock${width}.exe)
                    add_custom_command(OUTPUT ${memory_lock_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${memory_lock_client} ${LOADER_SOURCES}/memory_lock_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/memory_lock_client.c VERBATIM)
                    add_custom_target(memory_lock_fixture${width} ALL DEPENDS ${memory_lock_client})
                    add_test(NAME native_memory_lock_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${memory_lock_client})
                    set_tests_properties(native_memory_lock_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(gdiplus_blur_client ${CMAKE_CURRENT_BINARY_DIR}/gdiplus-blur${width}.exe)
                    add_custom_command(OUTPUT ${gdiplus_blur_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${gdiplus_blur_client} ${LOADER_SOURCES}/gdiplus_blur_client.c -lgdiplus -lkernel32
                        DEPENDS ${LOADER_SOURCES}/gdiplus_blur_client.c VERBATIM)
                    add_custom_target(gdiplus_blur_fixture${width} ALL DEPENDS ${gdiplus_blur_client})
                    add_test(NAME native_gdiplus_blur_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${gdiplus_blur_client})
                    set_tests_properties(native_gdiplus_blur_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(gdiplus_dc_client ${CMAKE_CURRENT_BINARY_DIR}/gdiplus-dc${width}.exe)
                    add_custom_command(OUTPUT ${gdiplus_dc_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${gdiplus_dc_client} ${LOADER_SOURCES}/gdiplus_dc_client.c -lgdiplus -lgdi32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/gdiplus_dc_client.c VERBATIM)
                    add_custom_target(gdiplus_dc_fixture${width} ALL DEPENDS ${gdiplus_dc_client})
                    add_test(NAME native_gdiplus_dc_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${gdiplus_dc_client})
                    set_tests_properties(native_gdiplus_dc_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(split_lock_client ${CMAKE_CURRENT_BINARY_DIR}/split-lock${width}.exe)
                    add_custom_command(OUTPUT ${split_lock_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${split_lock_client} ${LOADER_SOURCES}/split_lock_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/split_lock_client.c VERBATIM)
                    add_custom_target(split_lock_fixture${width} ALL DEPENDS ${split_lock_client})
                    add_test(NAME native_split_lock_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${split_lock_client})
                    set_tests_properties(native_split_lock_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(existing_directory_client ${CMAKE_CURRENT_BINARY_DIR}/existing-directory${width}.exe)
                    add_custom_command(OUTPUT ${existing_directory_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${existing_directory_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/existing_directory_client.c -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/existing_directory_client.c VERBATIM)
                    add_custom_target(existing_directory_fixture_x${width} ALL DEPENDS ${existing_directory_client})
                    add_test(NAME native_existing_directory_x${width} COMMAND raven --run-process --execution=native ${existing_directory_client})
                    set_tests_properties(native_existing_directory_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/existing-directory-prefix${width})
                    set(reopen_file_client ${CMAKE_CURRENT_BINARY_DIR}/reopen-file${width}.exe)
                    add_custom_command(OUTPUT ${reopen_file_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${reopen_file_client} ${LOADER_SOURCES}/reopen_file_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/reopen_file_client.c VERBATIM)
                    add_custom_target(reopen_file_fixture${width} ALL DEPENDS ${reopen_file_client})
                    add_test(NAME native_reopen_file_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${reopen_file_client})
                    set_tests_properties(native_reopen_file_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(drag_drop_client ${CMAKE_CURRENT_BINARY_DIR}/drag-drop${width}.exe)
                    add_custom_command(OUTPUT ${drag_drop_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector
                            -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${drag_drop_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/drag_drop_client.c -lole32 -luuid -luser32 -lkernel32
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/drag_drop_client.c VERBATIM)
                    add_custom_target(drag_drop_fixture_x${width} ALL DEPENDS ${drag_drop_client})
                    add_test(NAME native_drag_drop_x${width} COMMAND raven --run-process --execution=native ${drag_drop_client})
                    set_tests_properties(native_drag_drop_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/drag-drop-prefix${width})
                    set(menu_insert_client ${CMAKE_CURRENT_BINARY_DIR}/menu-insert${width}.exe)
                    add_custom_command(OUTPUT ${menu_insert_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${menu_insert_client} ${LOADER_SOURCES}/menu_insert_client.c -luser32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/menu_insert_client.c VERBATIM)
                    add_custom_target(menu_insert_fixture${width} ALL DEPENDS ${menu_insert_client})
                    add_test(NAME native_menu_insert_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${menu_insert_client})
                    set_tests_properties(native_menu_insert_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(command_link_client ${CMAKE_CURRENT_BINARY_DIR}/command-link${width}.exe)
                    add_custom_command(OUTPUT ${command_link_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${command_link_client} ${LOADER_SOURCES}/command_link_client.c -lcomctl32 -luser32 -lgdi32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/command_link_client.c VERBATIM)
                    add_custom_target(command_link_fixture${width} ALL DEPENDS ${command_link_client})
                    add_test(NAME native_command_link_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${command_link_client})
                    set_tests_properties(native_command_link_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(toolbar_customize_client ${CMAKE_CURRENT_BINARY_DIR}/toolbar-customize${width}.exe)
                    add_custom_command(OUTPUT ${toolbar_customize_client}
                        COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                            -o ${toolbar_customize_client} ${LOADER_SOURCES}/toolbar_customize_client.c -lcomctl32 -luser32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/toolbar_customize_client.c VERBATIM)
                    add_custom_target(toolbar_customize_fixture${width} ALL DEPENDS ${toolbar_customize_client})
                    add_test(NAME native_toolbar_customize_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${toolbar_customize_client})
                    set_tests_properties(native_toolbar_customize_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    if(width EQUAL 64)
                        set(chained_unwind_client ${CMAKE_CURRENT_BINARY_DIR}/chained-unwind64.exe)
                        add_custom_command(OUTPUT ${chained_unwind_client}
                            COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                                -o ${chained_unwind_client} ${LOADER_SOURCES}/chained_unwind_client.c -lkernel32 -lntdll
                            DEPENDS ${LOADER_SOURCES}/chained_unwind_client.c VERBATIM)
                        add_custom_target(chained_unwind_fixture ALL DEPENDS ${chained_unwind_client})
                        add_test(NAME native_chained_unwind_x64 COMMAND raven --run-process --execution=native ${chained_unwind_client})
                        set_tests_properties(native_chained_unwind_x64 PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                        # A crash reporter's walk of its own stack with StackWalk64, frame by frame up through its callers.
                        set(stack_walk_client ${CMAKE_CURRENT_BINARY_DIR}/stack-walk64.exe)
                        add_custom_command(OUTPUT ${stack_walk_client}
                            COMMAND ${webservices_compiler} -nostdlib -O2 -fno-optimize-sibling-calls -fno-builtin -fno-stack-protector
                                -Wl,--entry,${webservices_entry},--no-insert-timestamp -o ${stack_walk_client} ${LOADER_SOURCES}/stack_walk_client.c -ldbghelp -lkernel32
                            DEPENDS ${LOADER_SOURCES}/stack_walk_client.c VERBATIM)
                        add_custom_target(stack_walk_fixture ALL DEPENDS ${stack_walk_client})
                        add_test(NAME native_stack_walk_x64 COMMAND raven --run-process --execution=native ${stack_walk_client})
                        set_tests_properties(native_stack_walk_x64 PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                        set(frame_unwind_client ${CMAKE_CURRENT_BINARY_DIR}/frame-unwind64.exe)
                        add_custom_command(OUTPUT ${frame_unwind_client}
                            COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                                -o ${frame_unwind_client} ${LOADER_SOURCES}/frame_unwind_client.c -lkernel32 -lntdll
                            DEPENDS ${LOADER_SOURCES}/frame_unwind_client.c VERBATIM)
                        add_custom_target(frame_unwind_fixture ALL DEPENDS ${frame_unwind_client})
                        add_test(NAME native_frame_unwind_x64 COMMAND raven --run-process --execution=native ${frame_unwind_client})
                        set_tests_properties(native_frame_unwind_x64 PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                        set(fls_exit_client ${CMAKE_CURRENT_BINARY_DIR}/fls-exit64.exe)
                        add_custom_command(OUTPUT ${fls_exit_client}
                            COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                                -o ${fls_exit_client} ${LOADER_SOURCES}/fls_exit_client.c -lkernel32
                            DEPENDS ${LOADER_SOURCES}/fls_exit_client.c VERBATIM)
                        add_custom_target(fls_exit_fixture ALL DEPENDS ${fls_exit_client})
                        add_test(NAME native_fls_exit_x64 COMMAND raven --run-process --execution=native ${fls_exit_client})
                        set_tests_properties(native_fls_exit_x64 PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                        add_test(NAME native_list_served_x64 COMMAND ${CMAKE_COMMAND} -DRAVEN=$<TARGET_FILE:raven> -DPROGRAM=${fls_exit_client}
                            -DLIST=${CMAKE_CURRENT_BINARY_DIR}/served64.txt -P ${LOADER_SOURCES}/list_served.cmake)
                        set_tests_properties(native_list_served_x64 PROPERTIES TIMEOUT 60)
                        set(handler_escape_client ${CMAKE_CURRENT_BINARY_DIR}/handler-escape64.exe)
                        add_custom_command(OUTPUT ${handler_escape_client}
                            COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                                -o ${handler_escape_client} ${LOADER_SOURCES}/handler_escape_client.c -lkernel32
                            DEPENDS ${LOADER_SOURCES}/handler_escape_client.c VERBATIM)
                        add_custom_target(handler_escape_fixture ALL DEPENDS ${handler_escape_client})
                        add_test(NAME native_handler_escape_x64 COMMAND raven --run-process --execution=native ${handler_escape_client})
                        set_tests_properties(native_handler_escape_x64 PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                        set(system_graphics_client ${CMAKE_CURRENT_BINARY_DIR}/system-graphics64.exe)
                        add_custom_command(OUTPUT ${system_graphics_client}
                            COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                                -o ${system_graphics_client} ${LOADER_SOURCES}/system_graphics_client.c -lkernel32
                            DEPENDS ${LOADER_SOURCES}/system_graphics_client.c VERBATIM)
                        add_custom_target(system_graphics_fixture ALL DEPENDS ${system_graphics_client})
                        add_test(NAME native_system_graphics_x64 COMMAND raven --run-process --execution=native ${system_graphics_client})
                        set_tests_properties(native_system_graphics_x64 PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                        set(d2d1_context_client ${CMAKE_CURRENT_BINARY_DIR}/d2d1-context64.exe)
                        add_custom_command(OUTPUT ${d2d1_context_client}
                            COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                                -o ${d2d1_context_client} ${LOADER_SOURCES}/d2d1_context_client.c -lole32 -lkernel32
                            DEPENDS ${LOADER_SOURCES}/d2d1_context_client.c VERBATIM)
                        add_custom_target(d2d1_context_fixture ALL DEPENDS ${d2d1_context_client})
                        add_test(NAME native_d2d1_context_x64 COMMAND raven --run-process --execution=native ${d2d1_context_client})
                        set_tests_properties(native_d2d1_context_x64 PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                        # Effects run their pixel shaders on a Direct3D 11 device, which DXVK gives over a Vulkan driver.
                        set(d2d1_effects_client ${CMAKE_CURRENT_BINARY_DIR}/d2d1-effects64.exe)
                        add_custom_command(OUTPUT ${d2d1_effects_client}
                            COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                                -o ${d2d1_effects_client} ${LOADER_SOURCES}/d2d1_effects_client.c -lole32 -lkernel32
                            DEPENDS ${LOADER_SOURCES}/d2d1_effects_client.c VERBATIM)
                        add_custom_target(d2d1_effects_fixture ALL DEPENDS ${d2d1_effects_client})
                        if(RAVEN_DXVK_PE64_DIR AND EXISTS ${RAVEN_DXVK_PE64_DIR}/d3d11.dll)
                            set(d2d1_effects_environment RAVEN_D3D_DIRECTORY=${RAVEN_DXVK_PE64_DIR})
                            if(RAVEN_LAVAPIPE_ICD)
                                list(APPEND d2d1_effects_environment VK_DRIVER_FILES=${RAVEN_LAVAPIPE_ICD})
                            endif()
                            add_test(NAME native_d2d1_effects_x64 COMMAND raven --run-process --execution=native ${d2d1_effects_client})
                            set_tests_properties(native_d2d1_effects_x64 PROPERTIES TIMEOUT 120 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                                ENVIRONMENT "${d2d1_effects_environment}")
                        endif()
                    endif()
                    # mlang comes with the installer components, whose import library the client links against.
                    if(width EQUAL 64)
                        set(mlang_dir ${RAVEN_INSTALLER_COMPONENT_DIR})
                    else()
                        set(mlang_dir ${RAVEN_INSTALLER32_COMPONENT_DIR})
                    endif()
                    if(mlang_dir AND EXISTS ${mlang_dir}/libmlang.a)
                        set(mlang_client ${CMAKE_CURRENT_BINARY_DIR}/mlang-japanese${width}.exe)
                        add_custom_command(OUTPUT ${mlang_client}
                            COMMAND ${webservices_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${webservices_entry},--no-insert-timestamp
                                -o ${mlang_client} ${LOADER_SOURCES}/mlang_client.c ${mlang_dir}/libmlang.a -lkernel32
                            DEPENDS ${LOADER_SOURCES}/mlang_client.c VERBATIM)
                        add_custom_target(mlang_japanese_fixture${width} ALL DEPENDS ${mlang_client})
                        add_test(NAME native_mlang_japanese_x${width} COMMAND raven --run-process --execution=native ${mlang_client})
                        set_tests_properties(native_mlang_japanese_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    endif()
                endforeach()
                # d3dcompiler_47.dll for each width: Raven code on the public headers that hands compiles to the runtime's HLSL compiler
                # through ravenhost.dll and reads reflection from the container itself.
                set(d3dcompiler_source ${PROJECT_SOURCE_DIR}/native/guest/raven-d3dcompiler)
                set(d3dcompiler_flags -O2 -Wall -Wno-unused-parameter -ffreestanding -fno-builtin -shared -nostdlib -ffile-prefix-map=${PROJECT_SOURCE_DIR}=raven)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/d3dcompiler_47.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/d3dcompiler_47.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_DLLTOOL} -d ${d3dcompiler_source}/ravenhost64.def -l ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-d3dcompiler64.a
                    COMMAND ${RAVEN_DLLTOOL32} -k -d ${d3dcompiler_source}/ravenhost32.def -l ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-d3dcompiler32.a
                    COMMAND ${RAVEN_MINGW64} ${d3dcompiler_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/d3dcompiler_47.dll
                        ${d3dcompiler_source}/d3dcompiler.c ${d3dcompiler_source}/linker.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c
                        ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-d3dcompiler64.a -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${d3dcompiler_flags} -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/d3dcompiler_47.dll
                        ${d3dcompiler_source}/d3dcompiler.c ${d3dcompiler_source}/linker.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c
                        ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-d3dcompiler32.a -lkernel32 -lgcc
                    DEPENDS ${d3dcompiler_source}/d3dcompiler.c ${d3dcompiler_source}/linker.c ${d3dcompiler_source}/component.h ${d3dcompiler_source}/ravenhost64.def ${d3dcompiler_source}/ravenhost32.def VERBATIM)
                add_custom_target(d3dcompiler_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/d3dcompiler_47.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/d3dcompiler_47.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/d3dcompiler_47.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/d3dcompiler_47.dll)
                foreach(width 64 32)
                    set(d3dcompiler_client ${CMAKE_CURRENT_BINARY_DIR}/d3dcompiler-client${width}.exe)
                    if(width EQUAL 64)
                        set(d3dcompiler_compiler ${RAVEN_MINGW64})
                        set(d3dcompiler_entry raven_entry)
                    else()
                        set(d3dcompiler_compiler ${RAVEN_MINGW32})
                        set(d3dcompiler_entry _raven_entry)
                    endif()
                    add_custom_command(OUTPUT ${d3dcompiler_client}
                        COMMAND ${d3dcompiler_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${d3dcompiler_entry},--no-insert-timestamp
                            -o ${d3dcompiler_client} ${LOADER_SOURCES}/d3dcompiler_client.c -ld3dcompiler_47 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/d3dcompiler_client.c VERBATIM)
                    add_custom_target(d3dcompiler_fixture${width} ALL DEPENDS ${d3dcompiler_client} d3dcompiler_component)
                    add_test(NAME native_d3dcompiler_x${width} COMMAND raven --run-process --execution=native ${d3dcompiler_client})
                    set_tests_properties(native_d3dcompiler_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(linker_client ${CMAKE_CURRENT_BINARY_DIR}/shader-linker-client${width}.exe)
                    add_custom_command(OUTPUT ${linker_client}
                        COMMAND ${d3dcompiler_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${d3dcompiler_entry},--no-insert-timestamp
                            -o ${linker_client} ${LOADER_SOURCES}/shader_linker_client.c -ld3dcompiler_47 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/shader_linker_client.c VERBATIM)
                    add_custom_target(shader_linker_fixture${width} ALL DEPENDS ${linker_client} d3dcompiler_component)
                    add_test(NAME native_shader_linker_x${width} COMMAND raven --run-process --execution=native ${linker_client})
                    set_tests_properties(native_shader_linker_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                endforeach()
                # raven-accprop.dll, the AccPropServices class of oleacc for each width: Raven code on the public headers.
                set(accprop_source ${PROJECT_SOURCE_DIR}/native/guest/raven-accprop)
                set(accprop_flags -O2 -Wall -Wno-unused-parameter -ffreestanding -fno-builtin -shared -nostdlib -ffile-prefix-map=${PROJECT_SOURCE_DIR}=raven)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/raven-accprop.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-accprop.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/raven-accprop.dll
                        ${accprop_source}/accprop.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -loleaut32 -lole32 -luuid -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-accprop.dll
                        ${accprop_source}/accprop.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -loleaut32 -lole32 -luuid -lkernel32 -lgcc
                    DEPENDS ${accprop_source}/accprop.c VERBATIM)
                add_custom_target(accprop_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/raven-accprop.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-accprop.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/raven-accprop.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-accprop.dll)
                # icu.dll with icuuc.dll and icuin.dll forwarding to it, for each width: Raven code on the public documentation and the system's text functions.
                # The 32-bit forwarders have no relocations, and the linker's default base for icuin.dll falls where images cannot be placed: both bases are fixed.
                set(icu_source ${PROJECT_SOURCE_DIR}/native/guest/raven-icu)
                set(icu_files ${icu_source}/dllmain.c ${icu_source}/common.c ${icu_source}/text.c ${icu_source}/breaks.c ${icu_source}/regex.c ${icu_source}/bidi.c
                    ${icu_source}/locale.c ${icu_source}/collation.c ${icu_source}/normalize.c)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/icu.dll ${CMAKE_CURRENT_BINARY_DIR}/icuuc.dll ${CMAKE_CURRENT_BINARY_DIR}/icuin.dll
                        ${CMAKE_CURRENT_BINARY_DIR}/x86/icu.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/icuuc.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/icuin.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/icu.dll
                        ${icu_files} ${icu_source}/icu.def ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/icuuc.dll ${icu_source}/stub.c ${icu_source}/icuuc.def
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/icuin.dll ${icu_source}/stub.c ${icu_source}/icuin.def
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--enable-stdcall-fixup,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/icu.dll
                        ${icu_files} ${icu_source}/icu.def ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--enable-stdcall-fixup,--no-insert-timestamp,--image-base,0x66bc0000 -o ${CMAKE_CURRENT_BINARY_DIR}/x86/icuuc.dll ${icu_source}/stub.c ${icu_source}/icuuc.def
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--enable-stdcall-fixup,--no-insert-timestamp,--image-base,0x66be0000 -o ${CMAKE_CURRENT_BINARY_DIR}/x86/icuin.dll ${icu_source}/stub.c ${icu_source}/icuin.def
                    DEPENDS ${icu_files} ${icu_source}/stub.c ${icu_source}/internal.h ${icu_source}/icu.def ${icu_source}/icuuc.def ${icu_source}/icuin.def VERBATIM)
                add_custom_target(icu_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/icu.dll ${CMAKE_CURRENT_BINARY_DIR}/icuuc.dll ${CMAKE_CURRENT_BINARY_DIR}/icuin.dll
                    ${CMAKE_CURRENT_BINARY_DIR}/x86/icu.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/icuuc.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/icuin.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/icu.dll ${CMAKE_CURRENT_BINARY_DIR}/icuuc.dll ${CMAKE_CURRENT_BINARY_DIR}/icuin.dll
                    ${CMAKE_CURRENT_BINARY_DIR}/x86/icu.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/icuuc.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/icuin.dll)
                # hlink.dll, the flat hyperlink functions for each width: Raven code on the public headers.
                set(hlink_source ${PROJECT_SOURCE_DIR}/native/guest/raven-hlink)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/hlink.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/hlink.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/hlink.dll
                        ${hlink_source}/hlink.c ${hlink_source}/hlink.def ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lole32 -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--enable-stdcall-fixup,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/hlink.dll
                        ${hlink_source}/hlink.c ${hlink_source}/hlink.def ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lole32 -lkernel32 -lgcc
                    DEPENDS ${hlink_source}/hlink.c ${hlink_source}/hlink.def VERBATIM)
                add_custom_target(hlink_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/hlink.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/hlink.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/hlink.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/hlink.dll)
                # raven-d3d11.dll, the d3d11.dll in front of the one the runtime is given, for each width.
                set(d3d11_source ${PROJECT_SOURCE_DIR}/native/guest/raven-d3d11/d3d11.c ${PROJECT_SOURCE_DIR}/native/guest/raven-d3d11/partner.c)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/raven-d3d11.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-d3d11.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,0,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/raven-d3d11.dll
                        ${d3d11_source} -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,0,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-d3d11.dll
                        ${d3d11_source} -lkernel32 -lgcc
                    DEPENDS ${d3d11_source} ${PROJECT_SOURCE_DIR}/native/guest/raven-d3d11/partner.h VERBATIM)
                add_custom_target(d3d11_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/raven-d3d11.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-d3d11.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/raven-d3d11.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-d3d11.dll)
                # raven-dxgi.dll, the dxgi.dll in front of the one the runtime is given, for each width.
                set(dxgi_source ${PROJECT_SOURCE_DIR}/native/guest/raven-dxgi/dxgi.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dxgi/dxgi.def)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/raven-dxgi.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-dxgi.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,0,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/raven-dxgi.dll
                        ${dxgi_source} -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,0,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-dxgi.dll
                        ${dxgi_source} -lkernel32 -lgcc
                    DEPENDS ${dxgi_source} VERBATIM)
                add_custom_target(dxgi_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/raven-dxgi.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-dxgi.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/raven-dxgi.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-dxgi.dll)
                # raven-d3d10_1.dll, Direct3D 10.1 device creation over the d3d10core.dll the runtime is given, for each width.
                set(d3d10_source ${PROJECT_SOURCE_DIR}/native/guest/raven-d3d10)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/raven-d3d10_1.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-d3d10_1.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/raven-d3d10_1.dll
                        ${d3d10_source}/d3d10_1.c -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-d3d10_1.dll
                        ${d3d10_source}/d3d10_1.c -lkernel32 -lgcc
                    DEPENDS ${d3d10_source}/d3d10_1.c VERBATIM)
                add_custom_target(d3d10_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/raven-d3d10_1.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-d3d10_1.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/raven-d3d10_1.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-d3d10_1.dll)
                foreach(width 64 32)
                    set(d3d10_client ${CMAKE_CURRENT_BINARY_DIR}/d3d10-client${width}.exe)
                    if(width EQUAL 64)
                        set(d3d10_compiler ${RAVEN_MINGW64})
                        set(d3d10_entry raven_entry)
                    else()
                        set(d3d10_compiler ${RAVEN_MINGW32})
                        set(d3d10_entry _raven_entry)
                    endif()
                    add_custom_command(OUTPUT ${d3d10_client}
                        COMMAND ${d3d10_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${d3d10_entry},--no-insert-timestamp
                            -o ${d3d10_client} ${LOADER_SOURCES}/d3d10_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/d3d10_client.c VERBATIM)
                    add_custom_target(d3d10_fixture${width} ALL DEPENDS ${d3d10_client} d3d10_component)
                    add_test(NAME native_d3d10_1_x${width} COMMAND raven --run-process --execution=native ${d3d10_client})
                    set_tests_properties(native_d3d10_1_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                endforeach()
                foreach(width 64 32)
                    set(accprop_client ${CMAKE_CURRENT_BINARY_DIR}/accprop-client${width}.exe)
                    if(width EQUAL 64)
                        set(accprop_compiler ${RAVEN_MINGW64})
                        set(accprop_entry raven_entry)
                    else()
                        set(accprop_compiler ${RAVEN_MINGW32})
                        set(accprop_entry _raven_entry)
                    endif()
                    add_custom_command(OUTPUT ${accprop_client}
                        COMMAND ${accprop_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${accprop_entry},--no-insert-timestamp
                            -o ${accprop_client} ${LOADER_SOURCES}/accprop_client.c -loleaut32 -luuid -lkernel32
                        DEPENDS ${LOADER_SOURCES}/accprop_client.c VERBATIM)
                    add_custom_target(accprop_fixture${width} ALL DEPENDS ${accprop_client} accprop_component)
                    add_test(NAME native_accprop_x${width} COMMAND raven --run-process --execution=native ${accprop_client})
                    set_tests_properties(native_accprop_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(icu_client ${CMAKE_CURRENT_BINARY_DIR}/icu-client${width}.exe)
                    add_custom_command(OUTPUT ${icu_client}
                        COMMAND ${accprop_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${accprop_entry},--no-insert-timestamp
                            -o ${icu_client} ${LOADER_SOURCES}/icu_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/icu_client.c VERBATIM)
                    add_custom_target(icu_fixture${width} ALL DEPENDS ${icu_client} icu_component)
                    add_test(NAME native_icu_x${width} COMMAND raven --run-process --execution=native ${icu_client})
                    set_tests_properties(native_icu_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(icu_globalization_client ${CMAKE_CURRENT_BINARY_DIR}/icu-globalization-client${width}.exe)
                    add_custom_command(OUTPUT ${icu_globalization_client}
                        COMMAND ${accprop_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${accprop_entry},--no-insert-timestamp
                            -o ${icu_globalization_client} ${LOADER_SOURCES}/icu_globalization_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/icu_globalization_client.c VERBATIM)
                    add_custom_target(icu_globalization_fixture${width} ALL DEPENDS ${icu_globalization_client} icu_component)
                    add_test(NAME native_icu_globalization_x${width} COMMAND raven --run-process --execution=native ${icu_globalization_client})
                    set_tests_properties(native_icu_globalization_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(hlink_client ${CMAKE_CURRENT_BINARY_DIR}/hlink-client${width}.exe)
                    add_custom_command(OUTPUT ${hlink_client}
                        COMMAND ${accprop_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${accprop_entry},--no-insert-timestamp
                            -o ${hlink_client} ${LOADER_SOURCES}/hlink_client.c -lole32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/hlink_client.c VERBATIM)
                    add_custom_target(hlink_fixture${width} ALL DEPENDS ${hlink_client} hlink_component)
                    add_test(NAME native_hlink_x${width} COMMAND raven --run-process --execution=native ${hlink_client})
                    set_tests_properties(native_hlink_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(stream_client ${CMAKE_CURRENT_BINARY_DIR}/stream-client${width}.exe)
                    add_custom_command(OUTPUT ${stream_client}
                        COMMAND ${accprop_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${accprop_entry},--no-insert-timestamp
                            -o ${stream_client} ${LOADER_SOURCES}/stream_client.c -loleaut32 -luuid -lkernel32
                        DEPENDS ${LOADER_SOURCES}/stream_client.c VERBATIM)
                    add_custom_target(stream_fixture${width} ALL DEPENDS ${stream_client})
                    add_test(NAME native_global_stream_x${width} COMMAND raven --run-process --execution=native ${stream_client})
                    set_tests_properties(native_global_stream_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(errorinfo_client ${CMAKE_CURRENT_BINARY_DIR}/errorinfo-client${width}.exe)
                    add_custom_command(OUTPUT ${errorinfo_client}
                        COMMAND ${accprop_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${accprop_entry},--no-insert-timestamp
                            -o ${errorinfo_client} ${LOADER_SOURCES}/errorinfo_client.c -loleaut32 -luuid -lkernel32
                        DEPENDS ${LOADER_SOURCES}/errorinfo_client.c VERBATIM)
                    add_custom_target(errorinfo_fixture${width} ALL DEPENDS ${errorinfo_client})
                    add_test(NAME native_error_info_x${width} COMMAND raven --run-process --execution=native ${errorinfo_client})
                    set_tests_properties(native_error_info_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(msxml6_client ${CMAKE_CURRENT_BINARY_DIR}/msxml6-client${width}.exe)
                    add_custom_command(OUTPUT ${msxml6_client}
                        COMMAND ${accprop_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${accprop_entry},--no-insert-timestamp
                            -o ${msxml6_client} ${LOADER_SOURCES}/msxml6_client.c -lole32 -loleaut32 -luuid -lkernel32
                        DEPENDS ${LOADER_SOURCES}/msxml6_client.c VERBATIM)
                    add_custom_target(msxml6_fixture${width} ALL DEPENDS ${msxml6_client})
                    add_test(NAME native_msxml6_x${width} COMMAND raven --run-process --execution=native ${msxml6_client})
                    set_tests_properties(native_msxml6_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(xmllite_client ${CMAKE_CURRENT_BINARY_DIR}/xmllite-client${width}.exe)
                    add_custom_command(OUTPUT ${xmllite_client}
                        COMMAND ${accprop_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${accprop_entry},--no-insert-timestamp
                            -o ${xmllite_client} ${LOADER_SOURCES}/xmllite_client.c -lxmllite -lole32 -luuid -lkernel32
                        DEPENDS ${LOADER_SOURCES}/xmllite_client.c VERBATIM)
                    add_custom_target(xmllite_fixture${width} ALL DEPENDS ${xmllite_client})
                    add_test(NAME native_xmllite_x${width} COMMAND raven --run-process --execution=native ${xmllite_client})
                    set_tests_properties(native_xmllite_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(integrity_client ${CMAKE_CURRENT_BINARY_DIR}/integrity-client${width}.exe)
                    add_custom_command(OUTPUT ${integrity_client}
                        COMMAND ${accprop_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${accprop_entry},--no-insert-timestamp
                            -o ${integrity_client} ${LOADER_SOURCES}/integrity_client.c -ladvapi32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/integrity_client.c VERBATIM)
                    add_custom_target(integrity_fixture${width} ALL DEPENDS ${integrity_client})
                    add_test(NAME native_integrity_elevated_x${width} COMMAND raven --run-process --execution=native --elevated ${integrity_client})
                    set_tests_properties(native_integrity_elevated_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    add_test(NAME native_integrity_limited_x${width} COMMAND raven --run-process --execution=native ${integrity_client})
                    set_tests_properties(native_integrity_limited_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 10 ")
                    set(rpc_auth_client ${CMAKE_CURRENT_BINARY_DIR}/rpc-auth-client${width}.exe)
                    add_custom_command(OUTPUT ${rpc_auth_client}
                        COMMAND ${accprop_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${accprop_entry},--no-insert-timestamp
                            -o ${rpc_auth_client} ${LOADER_SOURCES}/rpc_auth_client.c -lrpcrt4 -lsecur32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/rpc_auth_client.c VERBATIM)
                    add_custom_target(rpc_auth_fixture${width} ALL DEPENDS ${rpc_auth_client})
                    add_test(NAME native_rpc_auth_x${width} COMMAND raven --run-process --execution=native ${rpc_auth_client})
                    set_tests_properties(native_rpc_auth_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # A server manager that frees what an [in, out] parameter points to and hands back its own block, through stubs the
                    # interpreter runs, generated from the IDL at build time.
                    if(width EQUAL 64)
                        find_program(RAVEN_WIDL64 x86_64-w64-mingw32-widl)
                        set(rpc_replace_widl ${RAVEN_WIDL64})
                    else()
                        find_program(RAVEN_WIDL32 i686-w64-mingw32-widl)
                        set(rpc_replace_widl ${RAVEN_WIDL32})
                    endif()
                    if(rpc_replace_widl)
                        set(rpc_replace_stubs ${CMAKE_CURRENT_BINARY_DIR}/rpc-replace${width})
                        set(rpc_replace_client ${CMAKE_CURRENT_BINARY_DIR}/rpc-replace-client${width}.exe)
                        add_custom_command(OUTPUT ${rpc_replace_client}
                            COMMAND ${CMAKE_COMMAND} -E make_directory ${rpc_replace_stubs}
                            COMMAND ${CMAKE_COMMAND} -E chdir ${rpc_replace_stubs} ${rpc_replace_widl} -m${width} -Oif --prefix-server=server_
                                -h -c -s -o rpc_replace ${LOADER_SOURCES}/rpc_replace.idl
                            COMMAND ${accprop_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${accprop_entry},--no-insert-timestamp
                                -I${rpc_replace_stubs} -o ${rpc_replace_client} ${LOADER_SOURCES}/rpc_replace_client.c
                                ${rpc_replace_stubs}/rpc_replace_c.c ${rpc_replace_stubs}/rpc_replace_s.c -lrpcrt4 -lkernel32 -lntdll
                            DEPENDS ${LOADER_SOURCES}/rpc_replace.idl ${LOADER_SOURCES}/rpc_replace_client.c VERBATIM)
                        add_custom_target(rpc_replace_fixture${width} ALL DEPENDS ${rpc_replace_client})
                        add_test(NAME native_rpc_replace_x${width} COMMAND raven --run-process --execution=native ${rpc_replace_client})
                        set_tests_properties(native_rpc_replace_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    endif()
                    # The host files the sandbox keeps out of reach, whichever way a program asks for them.
                    set(sandbox_client ${CMAKE_CURRENT_BINARY_DIR}/sandbox-client${width}.exe)
                    add_custom_command(OUTPUT ${sandbox_client}
                        COMMAND ${accprop_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${accprop_entry},--no-insert-timestamp
                            -o ${sandbox_client} ${LOADER_SOURCES}/sandbox_client.c -lshell32 -lws2_32 -ladvapi32 -lntdll -lkernel32
                        DEPENDS ${LOADER_SOURCES}/sandbox_client.c VERBATIM)
                    add_custom_target(sandbox_fixture${width} ALL DEPENDS ${sandbox_client})
                    add_test(NAME native_sandbox_x${width} COMMAND raven --run-process --execution=native ${sandbox_client})
                    set_tests_properties(native_sandbox_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # A prefix with the network taken away.
                    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/offline-prefix${width}/sandbox.conf "network off\n")
                    add_test(NAME native_network_off_x${width} COMMAND raven --run-process --execution=native ${sandbox_client} -- network-off)
                    set_tests_properties(native_network_off_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/offline-prefix${width})
                    # A prefix where a program is registered for a kind of document.
                    add_test(NAME native_associate_x${width} COMMAND raven --run-process --execution=native --timeout-ms=30000 ${sandbox_client} -- associate)
                    set_tests_properties(native_associate_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/associate-prefix${width})
                    set(winmm_client ${CMAKE_CURRENT_BINARY_DIR}/winmm-client${width}.exe)
                    add_custom_command(OUTPUT ${winmm_client}
                        COMMAND ${accprop_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${accprop_entry},--no-insert-timestamp
                            -o ${winmm_client} ${LOADER_SOURCES}/winmm_client.c -lwinmm -lkernel32
                        DEPENDS ${LOADER_SOURCES}/winmm_client.c VERBATIM)
                    add_custom_target(winmm_fixture${width} ALL DEPENDS ${winmm_client} winmm_component)
                    add_test(NAME native_winmm_x${width} COMMAND raven --run-process --execution=native ${winmm_client})
                    set_tests_properties(native_winmm_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(audio_client ${CMAKE_CURRENT_BINARY_DIR}/audio-client${width}.exe)
                    add_custom_command(OUTPUT ${audio_client}
                        COMMAND ${accprop_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${accprop_entry},--no-insert-timestamp
                            -o ${audio_client} ${LOADER_SOURCES}/audio_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/audio_client.c ${PROJECT_SOURCE_DIR}/native/nt/raven_audio.h VERBATIM)
                    add_custom_target(audio_fixture${width} ALL DEPENDS ${audio_client})
                    add_test(NAME native_audio_x${width} COMMAND raven --run-process --execution=native ${audio_client})
                    # The device that plays to nowhere keeps the format's pace on any machine, with or without a sound server.
                    set_tests_properties(native_audio_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT "RAVEN_AUDIO=null")
                    # PulseEvent releases threads of the same process that wait on the event.
                    set(pulse_event_client ${CMAKE_CURRENT_BINARY_DIR}/pulse-event-client${width}.exe)
                    add_custom_command(OUTPUT ${pulse_event_client}
                        COMMAND ${accprop_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${accprop_entry},--no-insert-timestamp
                            -o ${pulse_event_client} ${LOADER_SOURCES}/pulse_event_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/pulse_event_client.c VERBATIM)
                    add_custom_target(pulse_event_fixture${width} ALL DEPENDS ${pulse_event_client})
                    add_test(NAME native_pulse_event_x${width} COMMAND raven --run-process --execution=native ${pulse_event_client})
                    set_tests_properties(native_pulse_event_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # A COM wait in a single-threaded apartment answers sent messages and leaves posted ones queued.
                    set(cowait_client ${CMAKE_CURRENT_BINARY_DIR}/cowait-client${width}.exe)
                    add_custom_command(OUTPUT ${cowait_client}
                        COMMAND ${accprop_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${accprop_entry},--no-insert-timestamp
                            -o ${cowait_client} ${LOADER_SOURCES}/cowait_client.c -lole32 -luser32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/cowait_client.c VERBATIM)
                    add_custom_target(cowait_fixture${width} ALL DEPENDS ${cowait_client})
                    add_test(NAME native_cowait_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${cowait_client})
                    set_tests_properties(native_cowait_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    if(width EQUAL 64)
                        set(timer_queue_client ${CMAKE_CURRENT_BINARY_DIR}/timer-queue-client${width}.exe)
                        add_custom_command(OUTPUT ${timer_queue_client}
                            COMMAND ${accprop_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${accprop_entry},--no-insert-timestamp
                                -o ${timer_queue_client} ${LOADER_SOURCES}/timer_queue_client.c -lkernel32
                            DEPENDS ${LOADER_SOURCES}/timer_queue_client.c VERBATIM)
                        add_custom_target(timer_queue_fixture${width} ALL DEPENDS ${timer_queue_client})
                        add_test(NAME native_timer_queue_x${width} COMMAND raven --run-process --execution=native ${timer_queue_client})
                        set_tests_properties(native_timer_queue_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                        set(threadpool_timer_client ${CMAKE_CURRENT_BINARY_DIR}/threadpool-timer-client${width}.exe)
                        add_custom_command(OUTPUT ${threadpool_timer_client}
                            COMMAND ${accprop_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${accprop_entry},--no-insert-timestamp
                                -o ${threadpool_timer_client} ${LOADER_SOURCES}/threadpool_timer_client.c -lkernel32
                            DEPENDS ${LOADER_SOURCES}/threadpool_timer_client.c VERBATIM)
                        add_custom_target(threadpool_timer_fixture${width} ALL DEPENDS ${threadpool_timer_client})
                        add_test(NAME native_threadpool_timer_x${width} COMMAND raven --run-process --execution=native ${threadpool_timer_client})
                        set_tests_properties(native_threadpool_timer_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                        set(color_profile_client ${CMAKE_CURRENT_BINARY_DIR}/color-profile-client${width}.exe)
                        add_custom_command(OUTPUT ${color_profile_client}
                            COMMAND ${accprop_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${accprop_entry},--no-insert-timestamp
                                -o ${color_profile_client} ${LOADER_SOURCES}/color_profile_client.c -lmscms -lkernel32
                            DEPENDS ${LOADER_SOURCES}/color_profile_client.c VERBATIM)
                        add_custom_target(color_profile_fixture${width} ALL DEPENDS ${color_profile_client})
                        add_test(NAME native_color_profile_x${width} COMMAND raven --run-process --execution=native ${color_profile_client})
                        set_tests_properties(native_color_profile_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                        # The system services a point-of-sale program uses around a sale.
                        set(point_of_sale_client ${CMAKE_CURRENT_BINARY_DIR}/point-of-sale-client${width}.exe)
                        add_custom_command(OUTPUT ${point_of_sale_client}
                            COMMAND ${accprop_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${accprop_entry},--no-insert-timestamp
                                -o ${point_of_sale_client} ${LOADER_SOURCES}/point_of_sale_client.c -lwinspool -lwinmm -lrasapi32 -ladvapi32 -lws2_32 -lole32 -luuid -luser32 -lkernel32
                            DEPENDS ${LOADER_SOURCES}/point_of_sale_client.c VERBATIM)
                        add_custom_target(point_of_sale_fixture${width} ALL DEPENDS ${point_of_sale_client})
                        add_test(NAME native_point_of_sale_x${width} COMMAND raven --run-process --execution=native ${point_of_sale_client})
                        set_tests_properties(native_point_of_sale_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                        set(restart_client ${CMAKE_CURRENT_BINARY_DIR}/restart-manager-client${width}.exe)
                        add_custom_command(OUTPUT ${restart_client}
                            COMMAND ${accprop_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${accprop_entry},--no-insert-timestamp
                                -o ${restart_client} ${LOADER_SOURCES}/restart_manager_client.c -lrstrtmgr -lkernel32
                            DEPENDS ${LOADER_SOURCES}/restart_manager_client.c VERBATIM)
                        add_custom_target(restart_manager_fixture${width} ALL DEPENDS ${restart_client})
                        add_test(NAME native_restart_manager_x${width} COMMAND raven --run-process --execution=native ${restart_client})
                        set_tests_properties(native_restart_manager_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    endif()
                endforeach()
                # raven-deployment.dll, the PackageManager class of the Windows Runtime for each width: Raven code on the public headers.
                set(deployment_source ${PROJECT_SOURCE_DIR}/native/guest/raven-deployment)
                set(winrt_source ${PROJECT_SOURCE_DIR}/native/guest/raven-winrt)
                set(deployment_sources ${deployment_source}/deployment.c ${deployment_source}/install.c
                    ${winrt_source}/winrt.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c)
                set(deployment_libraries -lruntimeobject -lole32 -lshlwapi -lkernel32 -lgcc)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/raven-deployment.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-deployment.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/raven-deployment.dll
                        ${deployment_sources} ${deployment_libraries}
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-deployment.dll
                        ${deployment_sources} ${deployment_libraries}
                    DEPENDS ${deployment_sources} ${winrt_source}/winrt.h ${winrt_source}/foundation.h
                        ${PROJECT_SOURCE_DIR}/native/guest/raven-appx/appxpackaging.h VERBATIM)
                add_custom_target(deployment_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/raven-deployment.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-deployment.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/raven-deployment.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-deployment.dll)
                # Windows.UI.Xaml.dll, UWP's XAML framework, for each width: faces over microsoft-ui-xaml (scripts/provision-xaml.py), which
                # scripts/generate-uwp-xaml.py writes from Windows.winmd and the Microsoft.UI.Xaml.winmd that build wrote, with the list of the
                # classes the prefix's registry gives to it. microsoft-ui-xaml's binaries ship in raven-xaml beside it. The file is named in lower
                # case, as the loader looks for the runtime's components.
                set(RAVEN_METADATA_DIR "" CACHE PATH "Directory holding the metadata scripts/provision-metadata.py downloads")
                set(RAVEN_XAML_COMPONENT_DIR "" CACHE PATH "Directory holding microsoft-ui-xaml built by scripts/provision-xaml.py --arch x64")
                set(RAVEN_XAML32_COMPONENT_DIR "" CACHE PATH "Directory holding microsoft-ui-xaml built by scripts/provision-xaml.py --arch x86")
                if(RAVEN_METADATA_DIR AND RAVEN_XAML_COMPONENT_DIR AND RAVEN_XAML32_COMPONENT_DIR)
                    set(xaml_source ${PROJECT_SOURCE_DIR}/native/guest/raven-xaml)
                    set(xaml_generated ${CMAKE_CURRENT_BINARY_DIR}/raven-xaml)
                    set(xaml_classes ${CMAKE_CURRENT_BINARY_DIR}/winrt-classes/Windows.UI.Xaml.dll.classes)
                    add_custom_command(OUTPUT ${xaml_generated}/faces.c ${xaml_classes}
                        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/scripts/generate-uwp-xaml.py --windows ${RAVEN_METADATA_DIR}/Windows.winmd
                            --microsoft ${RAVEN_XAML_COMPONENT_DIR}/Microsoft.UI.Xaml.winmd ${RAVEN_METADATA_DIR}/Microsoft.UI.winmd --output ${xaml_generated}
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/winrt-classes
                        COMMAND ${CMAKE_COMMAND} -E copy ${xaml_generated}/Windows.UI.Xaml.dll.classes ${xaml_classes}
                        DEPENDS ${PROJECT_SOURCE_DIR}/scripts/generate-uwp-xaml.py ${PROJECT_SOURCE_DIR}/scripts/winmd.py VERBATIM)
                    set(xaml_sources ${xaml_source}/xaml.c ${xaml_source}/face.c ${xaml_source}/manual.c ${xaml_generated}/faces.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c)
                    set(xaml_libraries -lruntimeobject -luser32 -lkernel32 -lgcc)
                    add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/windows.ui.xaml.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/windows.ui.xaml.dll
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                        COMMAND ${RAVEN_MINGW64} ${accprop_flags} -I${xaml_source} -Wl,--entry,DllMain,--gc-sections,--no-insert-timestamp
                            -o ${CMAKE_CURRENT_BINARY_DIR}/windows.ui.xaml.dll ${xaml_sources} ${xaml_libraries}
                        COMMAND ${RAVEN_MINGW32} ${accprop_flags} -I${xaml_source} -Wl,--entry,_DllMain@12,--kill-at,--gc-sections,--no-insert-timestamp
                            -o ${CMAKE_CURRENT_BINARY_DIR}/x86/windows.ui.xaml.dll ${xaml_sources} ${xaml_libraries}
                        DEPENDS ${xaml_sources} ${xaml_source}/face.h VERBATIM)
                    set(xaml_outputs ${CMAKE_CURRENT_BINARY_DIR}/windows.ui.xaml.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/windows.ui.xaml.dll ${xaml_classes})
                    foreach(width 64 32)
                        set(xaml_component ${RAVEN_XAML_COMPONENT_DIR})
                        set(xaml_target ${CMAKE_CURRENT_BINARY_DIR}/raven-xaml)
                        if(width EQUAL 32)
                            set(xaml_component ${RAVEN_XAML32_COMPONENT_DIR})
                            set(xaml_target ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-xaml)
                        endif()
                        # WinUIEdit.dll, which the text boxes load from beside microsoft-ui-xaml: Raven's rich edit under that name.
                        set(winuiedit_compiler ${RAVEN_MINGW64})
                        set(winuiedit_flags)
                        if(width EQUAL 32)
                            set(winuiedit_compiler ${RAVEN_MINGW32})
                            set(winuiedit_flags -Wl,--kill-at)
                        endif()
                        add_custom_command(OUTPUT ${xaml_target}/WinUIEdit.dll
                            COMMAND ${CMAKE_COMMAND} -E make_directory ${xaml_target}
                            COMMAND ${winuiedit_compiler} -shared -nostdlib ${winuiedit_flags} -Wl,--entry,0,--no-insert-timestamp -o ${xaml_target}/WinUIEdit.dll
                                ${PROJECT_SOURCE_DIR}/native/guest/raven-winuiedit/winuiedit.c ${PROJECT_SOURCE_DIR}/native/guest/raven-winuiedit/winuiedit.def
                            DEPENDS ${PROJECT_SOURCE_DIR}/native/guest/raven-winuiedit/winuiedit.c ${PROJECT_SOURCE_DIR}/native/guest/raven-winuiedit/winuiedit.def
                            VERBATIM)
                        list(APPEND xaml_outputs ${xaml_target}/WinUIEdit.dll)
                        file(GLOB xaml_binaries LIST_DIRECTORIES false RELATIVE ${xaml_component}/bin/native ${xaml_component}/bin/native/*)
                        foreach(binary IN LISTS xaml_binaries)
                            add_custom_command(OUTPUT ${xaml_target}/${binary}
                                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${xaml_component}/bin/native/${binary} ${xaml_target}/${binary}
                                DEPENDS ${xaml_component}/bin/native/${binary} VERBATIM)
                            list(APPEND xaml_outputs ${xaml_target}/${binary})
                        endforeach()
                    endforeach()
                    add_custom_target(xaml_component ALL DEPENDS ${xaml_outputs})
                    set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${xaml_outputs})
                    # A UWP XAML app as Visual Studio's blank template writes one, in C: Application.Start, OnLaunched, Window.Current and a page
                    # of a TextBlock, a Button, a TextBox and a ListView, which it checks once layout has run.
                    foreach(width 64 32)
                        set(uwp_xaml_compiler ${RAVEN_MINGW64})
                        set(uwp_xaml_entry raven_entry)
                        set(uwp_xaml_dxvk ${RAVEN_DXVK_PE64_DIR})
                        if(width EQUAL 32)
                            set(uwp_xaml_compiler ${RAVEN_MINGW32})
                            set(uwp_xaml_entry _raven_entry)
                            set(uwp_xaml_dxvk ${RAVEN_DXVK_PE32_DIR})
                        endif()
                        # microsoft-ui-xaml draws with Direct3D 11, which DXVK gives over a Vulkan driver.
                        if(NOT uwp_xaml_dxvk OR NOT EXISTS ${uwp_xaml_dxvk}/d3d11.dll)
                            continue()
                        endif()
                        set(uwp_xaml_environment RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/uwp-xaml-prefix${width} RAVEN_TRACE_DEBUG=1 RAVEN_TRACE_DWRITE=1
                            RAVEN_D3D_DIRECTORY=${uwp_xaml_dxvk})
                        if(RAVEN_LAVAPIPE_ICD)
                            list(APPEND uwp_xaml_environment VK_DRIVER_FILES=${RAVEN_LAVAPIPE_ICD})
                        endif()
                        set(uwp_xaml_client ${CMAKE_CURRENT_BINARY_DIR}/uwp-xaml-client${width}.exe)
                        add_custom_command(OUTPUT ${uwp_xaml_client}
                            COMMAND ${uwp_xaml_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${uwp_xaml_entry},--no-insert-timestamp
                                -o ${uwp_xaml_client} ${LOADER_SOURCES}/uwp_xaml_client.c -lruntimeobject -lkernel32 -lgcc
                            DEPENDS ${LOADER_SOURCES}/uwp_xaml_client.c ${LOADER_SOURCES}/uwp_xaml.h VERBATIM)
                        add_custom_target(uwp_xaml_fixture${width} ALL DEPENDS ${uwp_xaml_client} xaml_component twinapi_component)
                        add_test(NAME native_uwp_xaml_x${width} COMMAND raven --run-process --execution=native --timeout-ms=60000 ${uwp_xaml_client})
                        # Disabled until a XAML window draws its controls: WinUI still fails fast with E_FAIL while it starts.
                        set_tests_properties(native_uwp_xaml_x${width} PROPERTIES TIMEOUT 90 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                            ENVIRONMENT "${uwp_xaml_environment}" DISABLED TRUE)
                    endforeach()
                endif()
                # raven-web.dll, the HTTP classes of the Windows Runtime (Windows.Web.Http, its Headers and Filters) and Windows.Foundation.Uri,
                # for each width: Raven code over WinINet, on the C declarations scripts/generate-winrt-header.py writes from Microsoft's
                # published metadata (native/guest/raven-web/windows.web.http.h and native/guest/raven-winrt/foundation.h).
                set(web_source ${PROJECT_SOURCE_DIR}/native/guest/raven-web)
                set(web_sources ${web_source}/http.c ${web_source}/headers.c ${web_source}/content.c ${web_source}/transport.c ${web_source}/uri.c
                    ${winrt_source}/winrt.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c)
                set(web_libraries -lruntimeobject -lwininet -lurlmon -lole32 -loleaut32 -lkernel32 -lgcc)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/raven-web.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-web.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--gc-sections,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/raven-web.dll ${web_sources} ${web_libraries}
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--kill-at,--gc-sections,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-web.dll ${web_sources} ${web_libraries}
                    DEPENDS ${web_sources} ${web_source}/web.h ${winrt_source}/winrt.h ${winrt_source}/foundation.h ${web_source}/windows.web.http.h VERBATIM)
                add_custom_target(web_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/raven-web.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-web.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/raven-web.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-web.dll)
                foreach(width 64 32)
                    set(web_client ${CMAKE_CURRENT_BINARY_DIR}/web-client${width}.exe)
                    if(width EQUAL 64)
                        set(web_compiler ${RAVEN_MINGW64})
                        set(web_entry raven_entry)
                    else()
                        set(web_compiler ${RAVEN_MINGW32})
                        set(web_entry _raven_entry)
                    endif()
                    add_custom_command(OUTPUT ${web_client}
                        COMMAND ${web_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -I${web_source}
                            -Wl,--entry,${web_entry},--no-insert-timestamp -o ${web_client} ${LOADER_SOURCES}/web_client.c
                            ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lruntimeobject -lws2_32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/web_client.c ${winrt_source}/foundation.h ${web_source}/windows.web.http.h VERBATIM)
                    add_custom_target(web_fixture${width} ALL DEPENDS ${web_client} web_component)
                    add_test(NAME native_web_http_x${width} COMMAND raven --run-process --execution=native ${web_client})
                    set_tests_properties(native_web_http_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                endforeach()
                # raven-uisettings.dll, the UISettings class of the Windows Runtime for each width: Raven code on the public headers.
                set(uisettings_source ${PROJECT_SOURCE_DIR}/native/guest/raven-uisettings)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/raven-uisettings.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-uisettings.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/raven-uisettings.dll
                        ${uisettings_source}/uisettings.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lruntimeobject -luser32 -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-uisettings.dll
                        ${uisettings_source}/uisettings.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lruntimeobject -luser32 -lkernel32 -lgcc
                    DEPENDS ${uisettings_source}/uisettings.c VERBATIM)
                add_custom_target(uisettings_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/raven-uisettings.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-uisettings.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/raven-uisettings.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-uisettings.dll)
                set(uisettings_client ${CMAKE_CURRENT_BINARY_DIR}/uisettings-client64.exe)
                add_custom_command(OUTPUT ${uisettings_client}
                    COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,raven_entry,--no-insert-timestamp
                        -o ${uisettings_client} ${LOADER_SOURCES}/uisettings_client.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -luser32 -lkernel32 -lgcc
                    DEPENDS ${LOADER_SOURCES}/uisettings_client.c VERBATIM)
                add_custom_target(uisettings_fixture ALL DEPENDS ${uisettings_client} uisettings_component)
                add_test(NAME native_uisettings_x64 COMMAND raven --run-process --execution=native ${uisettings_client})
                set_tests_properties(native_uisettings_x64 PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                set(bcp47langs_source ${PROJECT_SOURCE_DIR}/native/guest/raven-bcp47langs/bcp47langs.c)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/bcp47langs.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/bcp47langs.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,0,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/bcp47langs.dll
                        ${bcp47langs_source} -lruntimeobject -lkernel32
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,0,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/bcp47langs.dll
                        ${bcp47langs_source} -lruntimeobject -lkernel32
                    DEPENDS ${bcp47langs_source} VERBATIM)
                add_custom_target(bcp47langs_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/bcp47langs.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/bcp47langs.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/bcp47langs.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/bcp47langs.dll)
                # Microsoft.Internal.FrameworkUdk.dll and Microsoft.UI.Windowing.Core.dll, the system services Microsoft.UI.Xaml imports by name.
                set(frameworkudk_sources ${PROJECT_SOURCE_DIR}/native/guest/raven-frameworkudk/frameworkudk.c ${PROJECT_SOURCE_DIR}/native/guest/raven-frameworkudk/frameworkudk.def)
                set(windowing_core_source ${PROJECT_SOURCE_DIR}/native/guest/raven-frameworkudk/windowing_core.c)
                set(frameworkudk_outputs ${CMAKE_CURRENT_BINARY_DIR}/microsoft.internal.frameworkudk.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/microsoft.internal.frameworkudk.dll
                    ${CMAKE_CURRENT_BINARY_DIR}/microsoft.ui.windowing.core.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/microsoft.ui.windowing.core.dll)
                add_custom_command(OUTPUT ${frameworkudk_outputs}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,0,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/microsoft.internal.frameworkudk.dll
                        ${frameworkudk_sources} -luser32 -lkernel32
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,0,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/microsoft.internal.frameworkudk.dll
                        ${frameworkudk_sources} -luser32 -lkernel32
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,0,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/microsoft.ui.windowing.core.dll
                        ${windowing_core_source} -lkernel32
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,0,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/microsoft.ui.windowing.core.dll
                        ${windowing_core_source} -lkernel32
                    DEPENDS ${frameworkudk_sources} ${windowing_core_source} VERBATIM)
                add_custom_target(frameworkudk_component ALL DEPENDS ${frameworkudk_outputs})
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${frameworkudk_outputs})
                # ninput.dll, the interaction contexts that turn pointer frames into taps and manipulations, for each width.
                set(ninput_source ${PROJECT_SOURCE_DIR}/native/guest/raven-ninput/ninput.c)
                # The calls ninput.dll exports only by number.
                set(ninput_numbers ${PROJECT_SOURCE_DIR}/native/guest/raven-ninput/ninput.def)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/ninput.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/ninput.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,0,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/ninput.dll
                        ${ninput_source} ${ninput_numbers} ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -luser32 -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,0,--kill-at,--enable-stdcall-fixup,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/ninput.dll
                        ${ninput_source} ${ninput_numbers} ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -luser32 -lkernel32 -lgcc
                    DEPENDS ${ninput_source} ${ninput_numbers} VERBATIM)
                add_custom_target(ninput_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/ninput.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/ninput.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/ninput.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/ninput.dll)
                # bcp47mrm.dll, the language tag checks of the resource loader, for each width: Raven code on RFC 5646.
                set(bcp47mrm_source ${PROJECT_SOURCE_DIR}/native/guest/raven-bcp47mrm/bcp47mrm.c)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/bcp47mrm.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/bcp47mrm.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,0,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/bcp47mrm.dll
                        ${bcp47mrm_source} -lkernel32
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,0,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/bcp47mrm.dll
                        ${bcp47mrm_source} -lkernel32
                    DEPENDS ${bcp47mrm_source} VERBATIM)
                add_custom_target(bcp47mrm_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/bcp47mrm.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/bcp47mrm.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/bcp47mrm.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/bcp47mrm.dll)
                # dcomp.dll, the visual layer of Windows.UI.Composition and the compositor clock for each width: Raven code on the public headers.
                set(composition_source ${PROJECT_SOURCE_DIR}/native/guest/raven-composition)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/dcomp.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/dcomp.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/dcomp.dll
                        ${composition_source}/composition.c ${composition_source}/dcomp64.def
                        ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lruntimeobject -lole32 -lgdi32 -lmsimg32
                        -luser32 -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/dcomp.dll
                        ${composition_source}/composition.c ${composition_source}/dcomp32.def
                        ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lruntimeobject -lole32 -lgdi32 -lmsimg32
                        -luser32 -lkernel32 -lgcc
                    DEPENDS ${composition_source}/composition.c ${composition_source}/composition_tables.h ${composition_source}/composition_interfaces.h
                        ${composition_source}/microsoft_identities.h
                        ${composition_source}/device.c ${composition_source}/easing.c ${composition_source}/surface.c ${composition_source}/visual.c ${composition_source}/private.c ${composition_source}/dcomp64.def ${composition_source}/dcomp32.def
                        VERBATIM)
                # dcompi.dll, where the Windows App SDK keeps Microsoft.UI.Composition: its compositor is dcomp.dll's.
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/dcompi.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/dcompi.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW64} -shared -nostdlib -Wl,--entry,0,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/dcompi.dll
                        ${composition_source}/dcompi.def
                    COMMAND ${RAVEN_MINGW32} -shared -nostdlib -Wl,--entry,0,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/dcompi.dll
                        ${composition_source}/dcompi.def
                    DEPENDS ${composition_source}/dcompi.def VERBATIM)
                add_custom_target(composition_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/dcomp.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/dcomp.dll
                    ${CMAKE_CURRENT_BINARY_DIR}/dcompi.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/dcompi.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/dcomp.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/dcomp.dll
                    ${CMAKE_CURRENT_BINARY_DIR}/dcompi.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/dcompi.dll)
                foreach(width 64 32)
                    set(composition_client ${CMAKE_CURRENT_BINARY_DIR}/composition-client${width}.exe)
                    if(width EQUAL 64)
                        set(composition_compiler ${RAVEN_MINGW64})
                        set(composition_entry raven_entry)
                    else()
                        set(composition_compiler ${RAVEN_MINGW32})
                        set(composition_entry _raven_entry)
                    endif()
                    add_custom_command(OUTPUT ${composition_client}
                        COMMAND ${composition_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${composition_entry},--no-insert-timestamp
                            -o ${composition_client} ${LOADER_SOURCES}/composition_client.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c
                            -lgdi32 -luser32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/composition_client.c ${composition_source}/composition_interfaces.h VERBATIM)
                    add_custom_target(composition_fixture${width} ALL DEPENDS ${composition_client} composition_component)
                    add_test(NAME native_composition_x${width} COMMAND raven --run-process --execution=native ${composition_client})
                    set_tests_properties(native_composition_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/composition-x${width}-prefix)
                    # Microsoft.UI.Composition through dcompi.dll, as Microsoft.UI.Xaml reaches it.
                    set(microsoft_composition_client ${CMAKE_CURRENT_BINARY_DIR}/microsoft-composition-client${width}.exe)
                    add_custom_command(OUTPUT ${microsoft_composition_client}
                        COMMAND ${composition_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${composition_entry},--no-insert-timestamp
                            -o ${microsoft_composition_client} ${LOADER_SOURCES}/microsoft_composition_client.c -lruntimeobject -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/microsoft_composition_client.c VERBATIM)
                    add_custom_target(microsoft_composition_fixture${width} ALL DEPENDS ${microsoft_composition_client} composition_component)
                    add_test(NAME native_microsoft_composition_x${width} COMMAND raven --run-process --execution=native ${microsoft_composition_client})
                    set_tests_properties(native_microsoft_composition_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/microsoft-composition-x${width}-prefix)
                    # The visual sizes set through the interface Windows does not document, and the size relative to the parent's when drawn.
                    set(composition_sizes_client ${CMAKE_CURRENT_BINARY_DIR}/composition-sizes${width}.exe)
                    add_custom_command(OUTPUT ${composition_sizes_client}
                        COMMAND ${composition_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${composition_entry},--no-insert-timestamp
                            -o ${composition_sizes_client} ${LOADER_SOURCES}/composition_sizes_client.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c
                            -lgdi32 -luser32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/composition_sizes_client.c ${composition_source}/composition_interfaces.h VERBATIM)
                    add_custom_target(composition_sizes_fixture${width} ALL DEPENDS ${composition_sizes_client} composition_component)
                    add_test(NAME native_composition_sizes_x${width} COMMAND raven --run-process --execution=native ${composition_sizes_client})
                    set_tests_properties(native_composition_sizes_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/composition-sizes-x${width}-prefix)
                    set(shared_visual_client ${CMAKE_CURRENT_BINARY_DIR}/composition-shared-visual${width}.exe)
                    add_custom_command(OUTPUT ${shared_visual_client}
                        COMMAND ${composition_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${composition_entry},--no-insert-timestamp
                            -o ${shared_visual_client} ${LOADER_SOURCES}/composition_shared_visual.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/composition_shared_visual.c VERBATIM)
                    add_custom_target(composition_shared_visual_fixture${width} ALL DEPENDS ${shared_visual_client} composition_component)
                    add_test(NAME native_composition_shared_visual_x${width} COMMAND raven --run-process --execution=native ${shared_visual_client})
                    set_tests_properties(native_composition_shared_visual_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/composition-shared-visual-x${width}-prefix)
                    set(dcomp_device_client ${CMAKE_CURRENT_BINARY_DIR}/dcomp-device${width}.exe)
                    add_custom_command(OUTPUT ${dcomp_device_client}
                        COMMAND ${composition_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${composition_entry},--no-insert-timestamp
                            -o ${dcomp_device_client} ${LOADER_SOURCES}/dcomp_device_client.c -luser32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/dcomp_device_client.c VERBATIM)
                    add_custom_target(dcomp_device_fixture${width} ALL DEPENDS ${dcomp_device_client} composition_component)
                    add_test(NAME native_dcomp_device_x${width} COMMAND raven --run-process --execution=native ${dcomp_device_client})
                    set_tests_properties(native_dcomp_device_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/dcomp-device-x${width}-prefix)
                    set(dcomp_private_client ${CMAKE_CURRENT_BINARY_DIR}/dcomp-private${width}.exe)
                    add_custom_command(OUTPUT ${dcomp_private_client}
                        COMMAND ${composition_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${composition_entry},--no-insert-timestamp
                            -o ${dcomp_private_client} ${LOADER_SOURCES}/dcomp_private_client.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/dcomp_private_client.c VERBATIM)
                    add_custom_target(dcomp_private_fixture${width} ALL DEPENDS ${dcomp_private_client} composition_component)
                    add_test(NAME native_dcomp_private_x${width} COMMAND raven --run-process --execution=native ${dcomp_private_client})
                    set_tests_properties(native_dcomp_private_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/dcomp-private-x${width}-prefix)
                endforeach()
                # A swap chain of half floats shown by a visual, through DXVK over a Vulkan driver.
                set(composition_swapchain_client ${CMAKE_CURRENT_BINARY_DIR}/composition-swapchain64.exe)
                add_custom_command(OUTPUT ${composition_swapchain_client}
                    COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,raven_entry,--no-insert-timestamp
                        -o ${composition_swapchain_client} ${LOADER_SOURCES}/composition_swapchain_client.c
                        ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lgdi32 -luser32 -lkernel32 -lgcc
                    DEPENDS ${LOADER_SOURCES}/composition_swapchain_client.c ${composition_source}/composition_interfaces.h VERBATIM)
                add_custom_target(composition_swapchain_fixture ALL DEPENDS ${composition_swapchain_client} composition_component)
                if(RAVEN_DXVK_PE64_DIR AND EXISTS ${RAVEN_DXVK_PE64_DIR}/d3d11.dll)
                    set(composition_swapchain_environment RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/composition-swapchain-x64-prefix
                        RAVEN_D3D_DIRECTORY=${RAVEN_DXVK_PE64_DIR})
                    if(RAVEN_LAVAPIPE_ICD)
                        list(APPEND composition_swapchain_environment VK_DRIVER_FILES=${RAVEN_LAVAPIPE_ICD})
                    endif()
                    add_test(NAME native_composition_swapchain_x64 COMMAND raven --run-process --execution=native ${composition_swapchain_client})
                    set_tests_properties(native_composition_swapchain_x64 PROPERTIES TIMEOUT 120 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT "${composition_swapchain_environment}")
                endif()
                # A DirectComposition surface drawn through Direct3D and shown as a visual's content, through DXVK over a Vulkan driver.
                set(dcomp_surface_client ${CMAKE_CURRENT_BINARY_DIR}/dcomp-surface64.exe)
                add_custom_command(OUTPUT ${dcomp_surface_client}
                    COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,raven_entry,--no-insert-timestamp
                        -o ${dcomp_surface_client} ${LOADER_SOURCES}/dcomp_surface_client.c -lgdi32 -luser32 -lkernel32 -lgcc
                    DEPENDS ${LOADER_SOURCES}/dcomp_surface_client.c VERBATIM)
                add_custom_target(dcomp_surface_fixture ALL DEPENDS ${dcomp_surface_client} composition_component)
                if(RAVEN_DXVK_PE64_DIR AND EXISTS ${RAVEN_DXVK_PE64_DIR}/d3d11.dll)
                    set(dcomp_surface_environment RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/dcomp-surface-x64-prefix RAVEN_D3D_DIRECTORY=${RAVEN_DXVK_PE64_DIR})
                    if(RAVEN_LAVAPIPE_ICD)
                        list(APPEND dcomp_surface_environment VK_DRIVER_FILES=${RAVEN_LAVAPIPE_ICD})
                    endif()
                    add_test(NAME native_dcomp_surface_x64 COMMAND raven --run-process --execution=native ${dcomp_surface_client})
                    set_tests_properties(native_dcomp_surface_x64 PROPERTIES TIMEOUT 120 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT "${dcomp_surface_environment}")
                endif()
                # A texture one device shares with another by an NT handle and by a global one, through DXVK over a Vulkan driver.
                foreach(width 64 32)
                    if(width EQUAL 64)
                        set(shared_compiler ${RAVEN_MINGW64})
                        set(shared_entry raven_entry)
                        set(shared_dxvk ${RAVEN_DXVK_PE64_DIR})
                    else()
                        set(shared_compiler ${RAVEN_MINGW32})
                        set(shared_entry _raven_entry)
                        set(shared_dxvk ${RAVEN_DXVK_PE32_DIR})
                    endif()
                    if(NOT shared_dxvk OR NOT EXISTS ${shared_dxvk}/d3d11.dll)
                        continue()
                    endif()
                    set(shared_client ${CMAKE_CURRENT_BINARY_DIR}/d3d11-shared${width}.exe)
                    add_custom_command(OUTPUT ${shared_client}
                        COMMAND ${shared_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${shared_entry},--no-insert-timestamp
                            -o ${shared_client} ${LOADER_SOURCES}/d3d11_shared_client.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/d3d11_shared_client.c VERBATIM)
                    add_custom_target(d3d11_shared_fixture${width} ALL DEPENDS ${shared_client})
                    set(shared_environment RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/d3d11-shared-x${width}-prefix RAVEN_D3D_DIRECTORY=${shared_dxvk})
                    if(RAVEN_LAVAPIPE_ICD)
                        list(APPEND shared_environment VK_DRIVER_FILES=${RAVEN_LAVAPIPE_ICD})
                    endif()
                    add_test(NAME native_d3d11_shared_x${width} COMMAND raven --run-process --execution=native ${shared_client})
                    set_tests_properties(native_d3d11_shared_x${width} PROPERTIES TIMEOUT 120 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT "${shared_environment}")
                    set(partner_client ${CMAKE_CURRENT_BINARY_DIR}/d3d11-partner${width}.exe)
                    add_custom_command(OUTPUT ${partner_client}
                        COMMAND ${shared_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${shared_entry},--no-insert-timestamp
                            -o ${partner_client} ${LOADER_SOURCES}/d3d11_partner_client.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/d3d11_partner_client.c VERBATIM)
                    add_custom_target(d3d11_partner_fixture${width} ALL DEPENDS ${partner_client})
                    add_test(NAME native_d3d11_partner_x${width} COMMAND raven --run-process --execution=native ${partner_client})
                    set_tests_properties(native_d3d11_partner_x${width} PROPERTIES TIMEOUT 120 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT "${shared_environment}")
                    # The event a DXGI factory sets when the adapters change, which Raven's dxgi.dll adds to the one it is given.
                    set(adapters_client ${CMAKE_CURRENT_BINARY_DIR}/dxgi-adapters-changed${width}.exe)
                    add_custom_command(OUTPUT ${adapters_client}
                        COMMAND ${shared_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${shared_entry},--no-insert-timestamp
                            -o ${adapters_client} ${LOADER_SOURCES}/dxgi_adapters_changed_client.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/dxgi_adapters_changed_client.c VERBATIM)
                    add_custom_target(dxgi_adapters_changed_fixture${width} ALL DEPENDS ${adapters_client} dxgi_component)
                    add_test(NAME native_dxgi_adapters_changed_x${width} COMMAND raven --run-process --execution=native ${adapters_client})
                    set_tests_properties(native_dxgi_adapters_changed_x${width} PROPERTIES TIMEOUT 120 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT "${shared_environment}")
                    set(composition_client ${CMAKE_CURRENT_BINARY_DIR}/d2d1-composition${width}.exe)
                    add_custom_command(OUTPUT ${composition_client}
                        COMMAND ${shared_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${shared_entry},--no-insert-timestamp
                            -o ${composition_client} ${LOADER_SOURCES}/d2d1_composition_client.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/d2d1_composition_client.c VERBATIM)
                    add_custom_target(d2d1_composition_fixture${width} ALL DEPENDS ${composition_client})
                    add_test(NAME native_d2d1_composition_x${width} COMMAND raven --run-process --execution=native ${composition_client})
                    set_tests_properties(native_d2d1_composition_x${width} PROPERTIES TIMEOUT 120 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT "${shared_environment}")
                endforeach()
                # coremessaging.dll, the dispatcher queues of the Windows Runtime and CreateDispatcherQueueController, for each width: Raven code
                # on the public headers.
                set(coremessaging_source ${PROJECT_SOURCE_DIR}/native/guest/raven-coremessaging)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/coremessaging.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/coremessaging.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/coremessaging.dll
                        ${coremessaging_source}/coremessaging.c ${coremessaging_source}/coreui.c ${PROJECT_SOURCE_DIR}/native/guest/raven-winrt/weak.c
                        ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lruntimeobject -luser32 -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/coremessaging.dll
                        ${coremessaging_source}/coremessaging.c ${coremessaging_source}/coreui.c ${PROJECT_SOURCE_DIR}/native/guest/raven-winrt/weak.c
                        ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lruntimeobject -luser32 -lkernel32 -lgcc
                    DEPENDS ${coremessaging_source}/coremessaging.c ${coremessaging_source}/coreui.c
                        ${PROJECT_SOURCE_DIR}/native/guest/raven-winrt/weak.c ${PROJECT_SOURCE_DIR}/native/guest/raven-winrt/weak.h VERBATIM)
                # CoreMessagingXP.dll, where the Windows App SDK keeps Microsoft.UI.Dispatching: its exports are coremessaging.dll's.
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/coremessagingxp.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/coremessagingxp.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW64} -shared -nostdlib -Wl,--entry,0,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/coremessagingxp.dll
                        ${coremessaging_source}/coremessagingxp.def
                    COMMAND ${RAVEN_MINGW32} -shared -nostdlib -Wl,--entry,0,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/coremessagingxp.dll
                        ${coremessaging_source}/coremessagingxp.def
                    DEPENDS ${coremessaging_source}/coremessagingxp.def VERBATIM)
                add_custom_target(coremessaging_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/coremessaging.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/coremessaging.dll
                    ${CMAKE_CURRENT_BINARY_DIR}/coremessagingxp.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/coremessagingxp.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/coremessaging.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/coremessaging.dll
                    ${CMAKE_CURRENT_BINARY_DIR}/coremessagingxp.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/coremessagingxp.dll)
                foreach(width 64 32)
                    set(coremessaging_client ${CMAKE_CURRENT_BINARY_DIR}/coremessaging-client${width}.exe)
                    if(width EQUAL 64)
                        set(coremessaging_compiler ${RAVEN_MINGW64})
                        set(coremessaging_entry raven_entry)
                    else()
                        set(coremessaging_compiler ${RAVEN_MINGW32})
                        set(coremessaging_entry _raven_entry)
                    endif()
                    add_custom_command(OUTPUT ${coremessaging_client}
                        COMMAND ${coremessaging_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${coremessaging_entry},--no-insert-timestamp
                            -o ${coremessaging_client} ${LOADER_SOURCES}/coremessaging_client.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c
                            -lruntimeobject -luser32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/coremessaging_client.c VERBATIM)
                    add_custom_target(coremessaging_fixture${width} ALL DEPENDS ${coremessaging_client} coremessaging_component)
                    add_test(NAME native_coremessaging_x${width} COMMAND raven --run-process --execution=native ${coremessaging_client})
                    set_tests_properties(native_coremessaging_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(dispatching_client ${CMAKE_CURRENT_BINARY_DIR}/dispatching-client${width}.exe)
                    add_custom_command(OUTPUT ${dispatching_client}
                        COMMAND ${coremessaging_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${coremessaging_entry},--no-insert-timestamp
                            -o ${dispatching_client} ${LOADER_SOURCES}/dispatching_client.c -lruntimeobject -luser32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/dispatching_client.c VERBATIM)
                    add_custom_target(dispatching_fixture${width} ALL DEPENDS ${dispatching_client} coremessaging_component)
                    add_test(NAME native_dispatching_x${width} COMMAND raven --run-process --execution=native ${dispatching_client})
                    set_tests_properties(native_dispatching_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(coreui_client ${CMAKE_CURRENT_BINARY_DIR}/coreui-client${width}.exe)
                    add_custom_command(OUTPUT ${coreui_client}
                        COMMAND ${coremessaging_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${coremessaging_entry},--no-insert-timestamp
                            -o ${coreui_client} ${LOADER_SOURCES}/coreui_client.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/coreui_client.c VERBATIM)
                    add_custom_target(coreui_fixture${width} ALL DEPENDS ${coreui_client} coremessaging_component)
                    add_test(NAME native_coreui_x${width} COMMAND raven --run-process --execution=native ${coreui_client})
                    set_tests_properties(native_coreui_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                endforeach()
                # raven-twinapi.dll, system classes of the Windows Runtime for each width: Raven code on public metadata.
                set(twinapi_source ${PROJECT_SOURCE_DIR}/native/guest/raven-twinapi)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/raven-twinapi.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-twinapi.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_DLLTOOL} -d ${twinapi_source}/ravenhost64.def -l ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-twinapi64.a
                    COMMAND ${RAVEN_DLLTOOL32} -k -d ${twinapi_source}/ravenhost32.def -l ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-twinapi32.a
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/raven-twinapi.dll
                        ${twinapi_source}/twinapi.c ${twinapi_source}/object.c ${twinapi_source}/core_window.c ${twinapi_source}/package.c
                        ${twinapi_source}/value.c ${twinapi_source}/map.c ${twinapi_source}/settings.c ${twinapi_source}/storage.c ${twinapi_source}/data.c ${twinapi_source}/streams.c ${twinapi_source}/known.c ${twinapi_source}/pickers.c ${twinapi_source}/launcher.c ${twinapi_source}/clipboard.c ${twinapi_source}/popups.c ${twinapi_source}/view.c ${twinapi_source}/crypto.c ${twinapi_source}/threading.c ${twinapi_source}/accesscache.c ${twinapi_source}/datetime.c ${twinapi_source}/calendar.c ${twinapi_source}/region.c ${twinapi_source}/drag_drop.c ${twinapi_source}/json.c ${twinapi_source}/xml.c ${twinapi_source}/notifications.c ${twinapi_source}/pri.c ${twinapi_source}/resources.c ${twinapi_source}/core.c ${twinapi_source}/input_site.c ${winrt_source}/winrt.c ${winrt_source}/stream.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-twinapi64.a -lruntimeobject -liphlpapi -lbcrypt -lshell32 -loleaut32 -lole32 -ladvapi32 -luser32 -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-twinapi.dll
                        ${twinapi_source}/twinapi.c ${twinapi_source}/object.c ${twinapi_source}/core_window.c ${twinapi_source}/package.c
                        ${twinapi_source}/value.c ${twinapi_source}/map.c ${twinapi_source}/settings.c ${twinapi_source}/storage.c ${twinapi_source}/data.c ${twinapi_source}/streams.c ${twinapi_source}/known.c ${twinapi_source}/pickers.c ${twinapi_source}/launcher.c ${twinapi_source}/clipboard.c ${twinapi_source}/popups.c ${twinapi_source}/view.c ${twinapi_source}/crypto.c ${twinapi_source}/threading.c ${twinapi_source}/accesscache.c ${twinapi_source}/datetime.c ${twinapi_source}/calendar.c ${twinapi_source}/region.c ${twinapi_source}/drag_drop.c ${twinapi_source}/json.c ${twinapi_source}/xml.c ${twinapi_source}/notifications.c ${twinapi_source}/pri.c ${twinapi_source}/resources.c ${twinapi_source}/core.c ${twinapi_source}/input_site.c ${winrt_source}/winrt.c ${winrt_source}/stream.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-twinapi32.a -lruntimeobject -liphlpapi -lbcrypt -lshell32 -loleaut32 -lole32 -ladvapi32 -luser32 -lkernel32 -lgcc
                    DEPENDS ${twinapi_source}/twinapi.c ${twinapi_source}/object.c ${twinapi_source}/object.h ${twinapi_source}/core_window.c ${twinapi_source}/package.c
                        ${twinapi_source}/value.c ${twinapi_source}/map.c ${twinapi_source}/settings.c ${twinapi_source}/storage.c ${twinapi_source}/data.c ${twinapi_source}/streams.c ${twinapi_source}/known.c ${twinapi_source}/pickers.c ${twinapi_source}/launcher.c ${twinapi_source}/clipboard.c ${twinapi_source}/popups.c ${twinapi_source}/view.c ${twinapi_source}/crypto.c ${twinapi_source}/threading.c ${twinapi_source}/accesscache.c ${twinapi_source}/datetime.c ${twinapi_source}/calendar.c ${twinapi_source}/region.c ${twinapi_source}/drag_drop.c ${PROJECT_SOURCE_DIR}/native/nt/geo_regions.inc ${twinapi_source}/json.c ${twinapi_source}/xml.c ${twinapi_source}/notifications.c ${twinapi_source}/pri.c ${twinapi_source}/resources.c ${twinapi_source}/core.c ${twinapi_source}/mrt.c ${twinapi_source}/input_site.c
                        ${twinapi_source}/ravenhost64.def ${twinapi_source}/ravenhost32.def
                        ${winrt_source}/winrt.c ${winrt_source}/stream.c ${winrt_source}/winrt.h ${winrt_source}/foundation.h VERBATIM)
                add_custom_target(twinapi_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/raven-twinapi.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-twinapi.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/raven-twinapi.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-twinapi.dll)
                foreach(width 64 32)
                    set(twinapi_client ${CMAKE_CURRENT_BINARY_DIR}/twinapi-client${width}.exe)
                    if(width EQUAL 64)
                        set(twinapi_compiler ${RAVEN_MINGW64})
                        set(twinapi_entry raven_entry)
                    else()
                        set(twinapi_compiler ${RAVEN_MINGW32})
                        set(twinapi_entry _raven_entry)
                    endif()
                    add_custom_command(OUTPUT ${twinapi_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${twinapi_client} ${LOADER_SOURCES}/twinapi_client.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lole32 -lruntimeobject -lshlwapi -ladvapi32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/twinapi_client.c VERBATIM)
                    add_custom_target(twinapi_fixture${width} ALL DEPENDS ${twinapi_client} twinapi_component)
                    add_test(NAME native_twinapi_x${width} COMMAND raven --run-process --execution=native ${twinapi_client})
                    set_tests_properties(native_twinapi_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # Files and folders of the Windows Runtime: StorageFolder, StorageFile, FileIO and Buffer over a folder of its own.
                    set(storage_client ${CMAKE_CURRENT_BINARY_DIR}/storage-client${width}.exe)
                    add_custom_command(OUTPUT ${storage_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${storage_client} ${LOADER_SOURCES}/storage_client.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lole32 -lruntimeobject -luser32 -ladvapi32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/storage_client.c VERBATIM)
                    add_custom_target(storage_fixture${width} ALL DEPENDS ${storage_client} twinapi_component)
                    add_test(NAME native_storage_x${width} COMMAND raven --run-process --execution=native ${storage_client})
                    set_tests_properties(native_storage_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # Windows.ApplicationModel.DataTransfer: a package on the clipboard and back, text from Win32, HTML and ContentChanged.
                    set(data_transfer_client ${CMAKE_CURRENT_BINARY_DIR}/data-transfer-client${width}.exe)
                    add_custom_command(OUTPUT ${data_transfer_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${data_transfer_client} ${LOADER_SOURCES}/data_transfer_client.c -lruntimeobject -luser32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/data_transfer_client.c VERBATIM)
                    add_custom_target(data_transfer_fixture${width} ALL DEPENDS ${data_transfer_client} twinapi_component)
                    add_test(NAME native_data_transfer_x${width} COMMAND raven --run-process --execution=native ${data_transfer_client})
                    set_tests_properties(native_data_transfer_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # Windows.System.Threading: work items with their actions, priorities and failures, and single and periodic timers.
                    set(threading_client ${CMAKE_CURRENT_BINARY_DIR}/threading-client${width}.exe)
                    add_custom_command(OUTPUT ${threading_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${threading_client} ${LOADER_SOURCES}/threading_client.c -lruntimeobject -lole32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/threading_client.c VERBATIM)
                    add_custom_target(threading_fixture${width} ALL DEPENDS ${threading_client} twinapi_component)
                    add_test(NAME native_threading_x${width} COMMAND raven --run-process --execution=native ${threading_client})
                    set_tests_properties(native_threading_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # Windows.Globalization.DateTimeFormatting: the standard formatters, templates, patterns, a context and other digits.
                    set(datetime_client ${CMAKE_CURRENT_BINARY_DIR}/datetime-client${width}.exe)
                    add_custom_command(OUTPUT ${datetime_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${datetime_client} ${LOADER_SOURCES}/datetime_client.c -lruntimeobject -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/datetime_client.c VERBATIM)
                    add_custom_target(datetime_fixture${width} ALL DEPENDS ${datetime_client} twinapi_component)
                    add_test(NAME native_datetime_x${width} COMMAND raven --run-process --execution=native ${datetime_client})
                    set_tests_properties(native_datetime_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # The input site of a content island and its activation configuration, whose two policies are kept as they are set.
                    set(input_site_client ${CMAKE_CURRENT_BINARY_DIR}/input-site-client${width}.exe)
                    add_custom_command(OUTPUT ${input_site_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${input_site_client} ${LOADER_SOURCES}/input_site_client.c -lruntimeobject -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/input_site_client.c VERBATIM)
                    add_custom_target(input_site_fixture${width} ALL DEPENDS ${input_site_client} twinapi_component)
                    add_test(NAME native_input_site_x${width} COMMAND raven --run-process --execution=native ${input_site_client})
                    set_tests_properties(native_input_site_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # Windows Runtime strings shared with C++/WinRT and windows-rs: the layout with its count, copies that count, the program's own.
                    set(hstring_client ${CMAKE_CURRENT_BINARY_DIR}/hstring-client${width}.exe)
                    add_custom_command(OUTPUT ${hstring_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${hstring_client} ${LOADER_SOURCES}/hstring_client.c -lruntimeobject -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/hstring_client.c VERBATIM)
                    add_custom_target(hstring_fixture${width} ALL DEPENDS ${hstring_client})
                    add_test(NAME native_hstring_x${width} COMMAND raven --run-process --execution=native ${hstring_client})
                    set_tests_properties(native_hstring_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # GetGeoInfoEx and Windows.Globalization.GeographicRegion: the home region and regions by code, their codes, names and currencies.
                    set(region_client ${CMAKE_CURRENT_BINARY_DIR}/region-client${width}.exe)
                    add_custom_command(OUTPUT ${region_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${region_client} ${LOADER_SOURCES}/region_client.c -lruntimeobject -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/region_client.c VERBATIM)
                    add_custom_target(region_fixture${width} ALL DEPENDS ${region_client} twinapi_component)
                    add_test(NAME native_region_x${width} COMMAND raven --run-process --execution=native ${region_client})
                    set_tests_properties(native_region_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # CoreDragDropManager of a desktop window: one per window, its handlers and its flag, and a handle that is no window.
                    set(drag_drop_manager_client ${CMAKE_CURRENT_BINARY_DIR}/drag-drop-manager${width}.exe)
                    add_custom_command(OUTPUT ${drag_drop_manager_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${drag_drop_manager_client} ${LOADER_SOURCES}/drag_drop_manager_client.c -lruntimeobject -luser32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/drag_drop_manager_client.c VERBATIM)
                    add_custom_target(drag_drop_manager_fixture${width} ALL DEPENDS ${drag_drop_manager_client} twinapi_component)
                    add_test(NAME native_drag_drop_manager_x${width} COMMAND raven --run-process --execution=native ${drag_drop_manager_client})
                    set_tests_properties(native_drag_drop_manager_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # COM's memory streams for a window program that imports only the Windows Runtime and user32 and loads ole32 later.
                    set(late_stream_client ${CMAKE_CURRENT_BINARY_DIR}/late-stream${width}.exe)
                    add_custom_command(OUTPUT ${late_stream_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${late_stream_client} ${LOADER_SOURCES}/late_stream_client.c -lruntimeobject -luser32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/late_stream_client.c VERBATIM)
                    add_custom_target(late_stream_fixture${width} ALL DEPENDS ${late_stream_client})
                    add_test(NAME native_late_stream_x${width} COMMAND raven --run-process --execution=native ${late_stream_client})
                    set_tests_properties(native_late_stream_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # Windows Runtime strings built in place: buffers handed out, promoted, refused and freed.
                    set(hstring_buffer_client ${CMAKE_CURRENT_BINARY_DIR}/hstring-buffer${width}.exe)
                    add_custom_command(OUTPUT ${hstring_buffer_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${hstring_buffer_client} ${LOADER_SOURCES}/hstring_buffer_client.c -lruntimeobject -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/hstring_buffer_client.c VERBATIM)
                    add_custom_target(hstring_buffer_fixture${width} ALL DEPENDS ${hstring_buffer_client})
                    add_test(NAME native_hstring_buffer_x${width} COMMAND raven --run-process --execution=native ${hstring_buffer_client})
                    set_tests_properties(native_hstring_buffer_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # Windows Runtime strings made from others: concatenated, cut, trimmed and with text replaced.
                    set(hstring_edit_client ${CMAKE_CURRENT_BINARY_DIR}/hstring-edit${width}.exe)
                    add_custom_command(OUTPUT ${hstring_edit_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${hstring_edit_client} ${LOADER_SOURCES}/hstring_edit_client.c -lruntimeobject -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/hstring_edit_client.c VERBATIM)
                    add_custom_target(hstring_edit_fixture${width} ALL DEPENDS ${hstring_edit_client})
                    add_test(NAME native_hstring_edit_x${width} COMMAND raven --run-process --execution=native ${hstring_edit_client})
                    set_tests_properties(native_hstring_edit_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # The Direct2D factory's interface Windows does not document, which the Windows App SDK's compositor asks for.
                    set(d2d1_private_client ${CMAKE_CURRENT_BINARY_DIR}/d2d1-private${width}.exe)
                    add_custom_command(OUTPUT ${d2d1_private_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${d2d1_private_client} ${LOADER_SOURCES}/d2d1_private_client.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/d2d1_private_client.c VERBATIM)
                    add_custom_target(d2d1_private_fixture${width} ALL DEPENDS ${d2d1_private_client})
                    add_test(NAME native_d2d1_private_x${width} COMMAND raven --run-process --execution=native ${d2d1_private_client})
                    set_tests_properties(native_d2d1_private_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # d2d1.dll's functions by the numbers the SDK's import library gives them.
                    set(d2d1_ordinals_client ${CMAKE_CURRENT_BINARY_DIR}/d2d1-ordinals${width}.exe)
                    add_custom_command(OUTPUT ${d2d1_ordinals_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${d2d1_ordinals_client} ${LOADER_SOURCES}/d2d1_ordinals_client.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/d2d1_ordinals_client.c VERBATIM)
                    add_custom_target(d2d1_ordinals_fixture${width} ALL DEPENDS ${d2d1_ordinals_client})
                    add_test(NAME native_d2d1_ordinals_x${width} COMMAND raven --run-process --execution=native ${d2d1_ordinals_client})
                    set_tests_properties(native_d2d1_ordinals_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # ninput.dll's calls by number: where inertia leaves a context, and its pointer's velocity.
                    set(ninput_ordinals_client ${CMAKE_CURRENT_BINARY_DIR}/ninput-ordinals${width}.exe)
                    add_custom_command(OUTPUT ${ninput_ordinals_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${ninput_ordinals_client} ${LOADER_SOURCES}/ninput_ordinals_client.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/ninput_ordinals_client.c VERBATIM)
                    add_custom_target(ninput_ordinals_fixture${width} ALL DEPENDS ${ninput_ordinals_client})
                    add_test(NAME native_ninput_ordinals_x${width} COMMAND raven --run-process --execution=native ${ninput_ordinals_client})
                    set_tests_properties(native_ninput_ordinals_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # The Windows Runtime's error of a thread: originated, handed out once, put back, cleared, with a language's exception.
                    set(restricted_error_client ${CMAKE_CURRENT_BINARY_DIR}/restricted-error${width}.exe)
                    add_custom_command(OUTPUT ${restricted_error_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${restricted_error_client} ${LOADER_SOURCES}/restricted_error_client.c -lruntimeobject -loleaut32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/restricted_error_client.c VERBATIM)
                    add_custom_target(restricted_error_fixture${width} ALL DEPENDS ${restricted_error_client})
                    add_test(NAME native_restricted_error_x${width} COMMAND raven --run-process --execution=native ${restricted_error_client})
                    set_tests_properties(native_restricted_error_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # Windows.Globalization.Calendar: fields, names, adding, setting, both clocks, other digits, copies and the zones.
                    set(calendar_client ${CMAKE_CURRENT_BINARY_DIR}/calendar-client${width}.exe)
                    add_custom_command(OUTPUT ${calendar_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${calendar_client} ${LOADER_SOURCES}/calendar_client.c -lruntimeobject -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/calendar_client.c VERBATIM)
                    add_custom_target(calendar_fixture${width} ALL DEPENDS ${calendar_client} twinapi_component)
                    add_test(NAME native_calendar_x${width} COMMAND raven --run-process --execution=native ${calendar_client})
                    set_tests_properties(native_calendar_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # Windows.ApplicationModel.Resources.ResourceLoader over a resources.pri written beside the program: languages, the ways a
                    # map keeps its values, loaders by name and for the view, ms-resource URIs.
                    set(resources_folder ${CMAKE_CURRENT_BINARY_DIR}/resources${width})
                    set(resources_client ${resources_folder}/resources-client.exe)
                    add_custom_command(OUTPUT ${resources_client} ${resources_folder}/resources.pri
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${resources_folder}
                        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/scripts/generate-pri-fixture.py ${resources_folder}/resources.pri
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${resources_client} ${LOADER_SOURCES}/resources_client.c -lruntimeobject -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/resources_client.c ${PROJECT_SOURCE_DIR}/scripts/generate-pri-fixture.py VERBATIM)
                    add_custom_target(resources_fixture${width} ALL DEPENDS ${resources_client} twinapi_component)
                    add_test(NAME native_resources_x${width} COMMAND raven --run-process --execution=native ${resources_client})
                    set_tests_properties(native_resources_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # Windows.ApplicationModel.Resources.Core over the same index: maps and subtrees, named resources, candidates and their
                    # qualifiers, contexts the app changes and watches, global values, files of the package for each scale, embedded data.
                    set(manager_folder ${CMAKE_CURRENT_BINARY_DIR}/resource-manager${width})
                    set(manager_client ${manager_folder}/resource-manager-client.exe)
                    add_custom_command(OUTPUT ${manager_client} ${manager_folder}/resources.pri
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${manager_folder}
                        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/scripts/generate-pri-fixture.py ${manager_folder}/resources.pri
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${manager_client} ${LOADER_SOURCES}/resource_manager_client.c -lruntimeobject -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/resource_manager_client.c ${PROJECT_SOURCE_DIR}/scripts/generate-pri-fixture.py VERBATIM)
                    add_custom_target(resource_manager_fixture${width} ALL DEPENDS ${manager_client} twinapi_component)
                    add_test(NAME native_resource_manager_x${width} COMMAND raven --run-process --execution=native ${manager_client})
                    set_tests_properties(native_resource_manager_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # Microsoft.Windows.ApplicationModel.Resources, which Microsoft.UI.Xaml reads its resources through, over the same index.
                    set(mrt_folder ${CMAKE_CURRENT_BINARY_DIR}/mrt-resources${width})
                    set(mrt_client ${mrt_folder}/mrt-resources-client.exe)
                    add_custom_command(OUTPUT ${mrt_client} ${mrt_folder}/resources.pri
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${mrt_folder}
                        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/scripts/generate-pri-fixture.py ${mrt_folder}/resources.pri
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${mrt_client} ${LOADER_SOURCES}/mrt_resources_client.c -lruntimeobject -lole32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/mrt_resources_client.c ${PROJECT_SOURCE_DIR}/scripts/generate-pri-fixture.py VERBATIM)
                    add_custom_target(mrt_resources_fixture${width} ALL DEPENDS ${mrt_client} twinapi_component)
                    add_test(NAME native_mrt_resources_x${width} COMMAND raven --run-process --execution=native ${mrt_client})
                    set_tests_properties(native_mrt_resources_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # Windows.Security.Cryptography: buffer conversions, hashes, an HMAC and AES against published test vectors.
                    set(crypto_client ${CMAKE_CURRENT_BINARY_DIR}/crypto-client${width}.exe)
                    add_custom_command(OUTPUT ${crypto_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${crypto_client} ${LOADER_SOURCES}/crypto_client.c -lruntimeobject -lole32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/crypto_client.c VERBATIM)
                    add_custom_target(crypto_fixture${width} ALL DEPENDS ${crypto_client} twinapi_component)
                    add_test(NAME native_crypto_x${width} COMMAND raven --run-process --execution=native ${crypto_client})
                    set_tests_properties(native_crypto_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # Windows.Data.Json: a document parsed, read and written back, values and numbers, refused text, a built object and array.
                    set(json_client ${CMAKE_CURRENT_BINARY_DIR}/json-client${width}.exe)
                    add_custom_command(OUTPUT ${json_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${json_client} ${LOADER_SOURCES}/json_client.c -lruntimeobject -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/json_client.c VERBATIM)
                    add_custom_target(json_fixture${width} ALL DEPENDS ${json_client} twinapi_component)
                    add_test(NAME native_json_x${width} COMMAND raven --run-process --execution=native ${json_client})
                    set_tests_properties(native_json_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # Windows.Data.Xml.Dom: a document read through its nodes and XPath, nodes built and changed, load settings, a file loaded and saved;
                    # over the msxml3.dll of the installer components.
                    if(TARGET installer_components_${width})
                        set(xml_client ${CMAKE_CURRENT_BINARY_DIR}/xml-client${width}.exe)
                        add_custom_command(OUTPUT ${xml_client}
                            COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                                -o ${xml_client} ${LOADER_SOURCES}/xml_client.c -lruntimeobject -lkernel32 -lgcc
                            DEPENDS ${LOADER_SOURCES}/xml_client.c VERBATIM)
                        add_custom_target(xml_fixture${width} ALL DEPENDS ${xml_client} twinapi_component installer_components_${width})
                        add_test(NAME native_xml_x${width} COMMAND raven --run-process --execution=native ${xml_client})
                        set_tests_properties(native_xml_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                        # Windows.UI.Notifications: templates, toasts shown as notifications of the desktop, one with no popup.
                        set(toast_client ${CMAKE_CURRENT_BINARY_DIR}/toast-client${width}.exe)
                        add_custom_command(OUTPUT ${toast_client}
                            COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                                -o ${toast_client} ${LOADER_SOURCES}/toast_client.c -lruntimeobject -lkernel32 -lgcc
                            DEPENDS ${LOADER_SOURCES}/toast_client.c VERBATIM)
                        add_custom_target(toast_fixture${width} ALL DEPENDS ${toast_client} twinapi_component installer_components_${width})
                        add_test(NAME native_toast_x${width} COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-notification.py
                            $<TARGET_FILE:raven> ${toast_client} ${CMAKE_CURRENT_BINARY_DIR}/toast-work${width} toast)
                        set_tests_properties(native_toast_x${width} PROPERTIES TIMEOUT 90)
                    endif()
                    # Windows.UI.Popups: commands, a MessageDialog chosen from and canceled, and a PopupMenu closed with EndMenu.
                    set(popups_client ${CMAKE_CURRENT_BINARY_DIR}/popups-client${width}.exe)
                    add_custom_command(OUTPUT ${popups_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${popups_client} ${LOADER_SOURCES}/popups_client.c -lruntimeobject -luser32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/popups_client.c VERBATIM)
                    add_custom_target(popups_fixture${width} ALL DEPENDS ${popups_client} twinapi_component)
                    add_test(NAME native_popups_x${width} COMMAND raven --run-process --execution=native ${popups_client})
                    set_tests_properties(native_popups_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # The Windows Runtime's fail fast, looked up by name as WinUI 3 does, ends the process with a stowed exception.
                    set(fail_fast_context_client ${CMAKE_CURRENT_BINARY_DIR}/fail-fast-context-client${width}.exe)
                    add_custom_command(OUTPUT ${fail_fast_context_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${fail_fast_context_client} ${LOADER_SOURCES}/fail_fast_context_client.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/fail_fast_context_client.c VERBATIM)
                    add_custom_target(fail_fast_context_fixture${width} ALL DEPENDS ${fail_fast_context_client} twinapi_component)
                    add_test(NAME native_fail_fast_context_x${width} COMMAND raven --run-process --execution=native ${fail_fast_context_client})
                    set_tests_properties(native_fail_fast_context_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "fail fast exception c000027b ")
                    # RoGetAgileReference: a reference resolved on another thread, and the arguments it refuses.
                    set(agile_reference_client ${CMAKE_CURRENT_BINARY_DIR}/agile-reference-client${width}.exe)
                    add_custom_command(OUTPUT ${agile_reference_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${agile_reference_client} ${LOADER_SOURCES}/agile_reference_client.c -lole32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/agile_reference_client.c VERBATIM)
                    add_custom_target(agile_reference_fixture${width} ALL DEPENDS ${agile_reference_client} twinapi_component)
                    add_test(NAME native_agile_reference_x${width} COMMAND raven --run-process --execution=native ${agile_reference_client})
                    set_tests_properties(native_agile_reference_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # Windows.System.Launcher: an address and a file opened with the program registered for them, which is the client itself.
                    set(system_launcher_client ${CMAKE_CURRENT_BINARY_DIR}/system-launcher-client${width}.exe)
                    add_custom_command(OUTPUT ${system_launcher_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${system_launcher_client} ${LOADER_SOURCES}/system_launcher_client.c -lruntimeobject -ladvapi32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/system_launcher_client.c VERBATIM)
                    add_custom_target(system_launcher_fixture${width} ALL DEPENDS ${system_launcher_client} twinapi_component)
                    add_test(NAME native_system_launcher_x${width} COMMAND raven --run-process --execution=native ${system_launcher_client})
                    set_tests_properties(native_system_launcher_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/system-launcher-prefix${width})
                    # An app of the Windows Runtime run by CoreApplication.Run, with its core window, dispatcher and events.
                    set(core_window_client ${CMAKE_CURRENT_BINARY_DIR}/core-window-client${width}.exe)
                    add_custom_command(OUTPUT ${core_window_client}
                        COMMAND ${twinapi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${twinapi_entry},--no-insert-timestamp
                            -o ${core_window_client} ${LOADER_SOURCES}/core_window_client.c -lruntimeobject -luser32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/core_window_client.c VERBATIM)
                    add_custom_target(core_window_fixture${width} ALL DEPENDS ${core_window_client} twinapi_component)
                    add_test(NAME native_core_window_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${core_window_client})
                    set_tests_properties(native_core_window_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                endforeach()
                foreach(width 64 32)
                    set(deployment_client ${CMAKE_CURRENT_BINARY_DIR}/deployment-client${width}.exe)
                    if(width EQUAL 64)
                        set(deployment_compiler ${RAVEN_MINGW64})
                        set(deployment_entry raven_entry)
                    else()
                        set(deployment_compiler ${RAVEN_MINGW32})
                        set(deployment_entry _raven_entry)
                    endif()
                    add_custom_command(OUTPUT ${deployment_client}
                        COMMAND ${deployment_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${deployment_entry},--no-insert-timestamp
                            -o ${deployment_client} ${LOADER_SOURCES}/deployment_client.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -loleaut32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/deployment_client.c VERBATIM)
                    add_custom_target(deployment_fixture${width} ALL DEPENDS ${deployment_client} deployment_component)
                    add_test(NAME native_deployment_x${width} COMMAND raven --run-process --execution=native ${deployment_client})
                    set_tests_properties(native_deployment_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # A program importing only the Windows Runtime's activation, through runtimeobject's API sets.
                    set(winrt_import_client ${CMAKE_CURRENT_BINARY_DIR}/winrt-import-client${width}.exe)
                    add_custom_command(OUTPUT ${winrt_import_client}
                        COMMAND ${deployment_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${deployment_entry},--no-insert-timestamp
                            -o ${winrt_import_client} ${LOADER_SOURCES}/winrt_import_client.c -lruntimeobject -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/winrt_import_client.c VERBATIM)
                    add_custom_target(winrt_import_fixture${width} ALL DEPENDS ${winrt_import_client} deployment_component)
                    add_test(NAME native_winrt_activation_imports_x${width} COMMAND raven --run-process --execution=native ${winrt_import_client})
                    set_tests_properties(native_winrt_activation_imports_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                endforeach()
                # raven-netlist.dll, the NetworkListManager class of netprofm for each width: Raven code on the public headers.
                set(netlist_source ${PROJECT_SOURCE_DIR}/native/guest/raven-netlist)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/raven-netlist.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-netlist.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/raven-netlist.dll
                        ${netlist_source}/netlist.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -loleaut32 -liphlpapi -luuid -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-netlist.dll
                        ${netlist_source}/netlist.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -loleaut32 -liphlpapi -luuid -lkernel32 -lgcc
                    DEPENDS ${netlist_source}/netlist.c VERBATIM)
                add_custom_target(netlist_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/raven-netlist.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-netlist.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/raven-netlist.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-netlist.dll)
                foreach(width 64 32)
                    set(netlist_client ${CMAKE_CURRENT_BINARY_DIR}/netlist-client${width}.exe)
                    if(width EQUAL 64)
                        set(netlist_compiler ${RAVEN_MINGW64})
                        set(netlist_entry raven_entry)
                    else()
                        set(netlist_compiler ${RAVEN_MINGW32})
                        set(netlist_entry _raven_entry)
                    endif()
                    add_custom_command(OUTPUT ${netlist_client}
                        COMMAND ${netlist_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${netlist_entry},--no-insert-timestamp
                            -o ${netlist_client} ${LOADER_SOURCES}/netlist_client.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -loleaut32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/netlist_client.c VERBATIM)
                    add_custom_target(netlist_fixture${width} ALL DEPENDS ${netlist_client} netlist_component)
                    add_test(NAME native_netlist_x${width} COMMAND raven --run-process --execution=native ${netlist_client})
                    # A machine without an address beyond loopback answers 30, disconnected, which is as correct.
                    set_tests_properties(native_netlist_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned (0|30) ")
                endforeach()
                # raven-bits.dll, the background transfer manager of BITS for each width: Raven code on the public headers that downloads
                # through WinHTTP. Its trace of methods nobody wrote goes to the runtime through ravenhost.dll.
                set(bits_source ${PROJECT_SOURCE_DIR}/native/guest/raven-bits)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/raven-bits.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-bits.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_DLLTOOL} -d ${taskschd_source}/ravenhost64.def -l ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-bits64.a
                    COMMAND ${RAVEN_DLLTOOL32} -k -d ${taskschd_source}/ravenhost32.def -l ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-bits32.a
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/raven-bits.dll
                        ${bits_source}/bits.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-bits64.a
                        -lwinhttp -lole32 -ladvapi32 -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-bits.dll
                        ${bits_source}/bits.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-bits32.a
                        -lwinhttp -lole32 -ladvapi32 -lkernel32 -lgcc
                    DEPENDS ${bits_source}/bits.c ${taskschd_source}/ravenhost64.def ${taskschd_source}/ravenhost32.def VERBATIM)
                add_custom_target(bits_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/raven-bits.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-bits.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/raven-bits.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-bits.dll)
                foreach(width 64 32)
                    set(bits_client ${CMAKE_CURRENT_BINARY_DIR}/bits-client${width}.exe)
                    if(width EQUAL 64)
                        set(bits_compiler ${RAVEN_MINGW64})
                        set(bits_entry raven_entry)
                    else()
                        set(bits_compiler ${RAVEN_MINGW32})
                        set(bits_entry _raven_entry)
                    endif()
                    add_custom_command(OUTPUT ${bits_client}
                        COMMAND ${bits_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${bits_entry},--no-insert-timestamp
                            -o ${bits_client} ${LOADER_SOURCES}/bits_client.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c
                            -lole32 -lws2_32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/bits_client.c VERBATIM)
                    add_custom_target(bits_fixture${width} ALL DEPENDS ${bits_client} bits_component)
                    add_test(NAME native_bits_x${width} COMMAND raven --run-process --execution=native ${bits_client})
                    set_tests_properties(native_bits_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                endforeach()
                # raven-wmi.dll, the object path parser of wmiutils and the locator of wbemprox with the classes of root\cimv2, for each
                # width: Raven code on the public headers.
                set(wmi_source ${PROJECT_SOURCE_DIR}/native/guest/raven-wmi)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/raven-wmi.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-wmi.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_DLLTOOL} -d ${taskschd_source}/ravenhost64.def -l ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-wmi64.a
                    COMMAND ${RAVEN_DLLTOOL32} -k -d ${taskschd_source}/ravenhost32.def -l ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-wmi32.a
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/raven-wmi.dll
                        ${wmi_source}/wmi.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-wmi64.a
                        -loleaut32 -lole32 -ladvapi32 -luser32 -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-wmi.dll
                        ${wmi_source}/wmi.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-wmi32.a
                        -loleaut32 -lole32 -ladvapi32 -luser32 -lkernel32 -lgcc
                    DEPENDS ${wmi_source}/wmi.c ${taskschd_source}/ravenhost64.def ${taskschd_source}/ravenhost32.def VERBATIM)
                add_custom_target(wmi_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/raven-wmi.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-wmi.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/raven-wmi.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-wmi.dll)
                foreach(width 64 32)
                    set(wmi_client ${CMAKE_CURRENT_BINARY_DIR}/wmi-client${width}.exe)
                    if(width EQUAL 64)
                        set(wmi_compiler ${RAVEN_MINGW64})
                        set(wmi_entry raven_entry)
                    else()
                        set(wmi_compiler ${RAVEN_MINGW32})
                        set(wmi_entry _raven_entry)
                    endif()
                    add_custom_command(OUTPUT ${wmi_client}
                        COMMAND ${wmi_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${wmi_entry},--no-insert-timestamp
                            -o ${wmi_client} ${LOADER_SOURCES}/wmi_client.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c
                            -loleaut32 -lole32 -luser32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/wmi_client.c VERBATIM)
                    add_custom_target(wmi_fixture${width} ALL DEPENDS ${wmi_client} wmi_component)
                    add_test(NAME native_wmi_x${width} COMMAND raven --run-process --execution=native ${wmi_client})
                    set_tests_properties(native_wmi_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                endforeach()
                # raven-webengine.dll, the page engine of the runtime's web controls, and raven-cefhost.exe, its subprocess, built when
                # RAVEN_CEF_DIRECTORY names the output of scripts/provision-cef.py: the Chromium Embedded Framework's runtime stands
                # beside them in the runtime's cef folder.
                set(webengine_source ${PROJECT_SOURCE_DIR}/native/guest/raven-webengine)
                set(RAVEN_CEF_DIRECTORY "" CACHE PATH "Directory holding the CEF build provisioned by scripts/provision-cef.py")
                if(RAVEN_CEF_DIRECTORY)
                    if(NOT EXISTS "${RAVEN_CEF_DIRECTORY}/runtime/libcef.dll")
                        message(FATAL_ERROR "RAVEN_CEF_DIRECTORY must be the output of scripts/provision-cef.py")
                    endif()
                    set(cef_flags -DCEF_API_VERSION=15600 -I${RAVEN_CEF_DIRECTORY})
                    set(cef_folder ${CMAKE_CURRENT_BINARY_DIR}/cef)
                    file(GLOB cef_runtime RELATIVE ${RAVEN_CEF_DIRECTORY}/runtime ${RAVEN_CEF_DIRECTORY}/runtime/*)
                    set(cef_links "")
                    foreach(entry ${cef_runtime})
                        list(APPEND cef_links COMMAND ${CMAKE_COMMAND} -E create_symlink ${RAVEN_CEF_DIRECTORY}/runtime/${entry} ${cef_folder}/${entry})
                    endforeach()
                    add_custom_command(OUTPUT ${cef_folder}/raven-cefhost.exe
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${cef_folder}
                        ${cef_links}
                        COMMAND ${RAVEN_MINGW64} -O1 -municode -mwindows ${cef_flags} -Wl,--no-insert-timestamp
                            -o ${cef_folder}/raven-cefhost.exe ${webengine_source}/cefhost.c ${RAVEN_CEF_DIRECTORY}/runtime/libcef.dll
                        DEPENDS ${webengine_source}/cefhost.c ${RAVEN_CEF_DIRECTORY}/runtime/libcef.dll VERBATIM)
                    add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/raven-webengine.dll
                        COMMAND ${RAVEN_DLLTOOL} -d ${taskschd_source}/ravenhost64.def -l ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-webengine64.a
                        COMMAND ${RAVEN_MINGW64} ${accprop_flags} ${cef_flags} -Wl,--entry,DllMain,--no-insert-timestamp
                            -o ${CMAKE_CURRENT_BINARY_DIR}/raven-webengine.dll ${webengine_source}/engine.c ${webengine_source}/external.c
                            ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-webengine64.a
                            -loleaut32 -lole32 -lurlmon -luser32 -lgdi32 -lkernel32 -lgcc
                        DEPENDS ${webengine_source}/engine.c ${webengine_source}/external.c ${webengine_source}/engine_cef.h
                            ${webengine_source}/webengine.h ${taskschd_source}/ravenhost64.def VERBATIM)
                    add_custom_target(webengine_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/raven-webengine.dll ${cef_folder}/raven-cefhost.exe)
                    set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/raven-webengine.dll ${cef_folder}/raven-cefhost.exe)
                endif()
                # EmbeddedBrowserWebView.dll, Raven's WebView2 runtime over the page engine, built when RAVEN_WEBVIEW2_SDK_DIRECTORY names the
                # output of scripts/provision-webview2-sdk.py. It stands where a program's WebView2Loader.dll looks for it, in a folder named
                # after its browser version.
                set(RAVEN_WEBVIEW2_SDK_DIRECTORY "" CACHE PATH "Directory holding the WebView2 SDK headers provisioned by scripts/provision-webview2-sdk.py")
                if(RAVEN_WEBVIEW2_SDK_DIRECTORY)
                    if(NOT EXISTS "${RAVEN_WEBVIEW2_SDK_DIRECTORY}/webview2/include/WebView2.h")
                        message(FATAL_ERROR "RAVEN_WEBVIEW2_SDK_DIRECTORY must be the output of scripts/provision-webview2-sdk.py")
                    endif()
                    set(webview_source ${PROJECT_SOURCE_DIR}/native/guest/raven-webview)
                    set(webview_folder ${CMAKE_CURRENT_BINARY_DIR}/webview/${RAVEN_WEBVIEW_VERSION}/EBWebView/x64)
                    string(REPLACE "." "," webview_numbers ${RAVEN_WEBVIEW_VERSION})
                    add_custom_command(OUTPUT ${webview_folder}/EmbeddedBrowserWebView.dll
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${webview_folder}
                        COMMAND ${RAVEN_WINDRES} -DRAVEN_WEBVIEW_VERSION_TEXT=${RAVEN_WEBVIEW_VERSION} -DRAVEN_WEBVIEW_VERSION_NUMBERS=${webview_numbers}
                            ${webview_source}/webview.rc ${CMAKE_CURRENT_BINARY_DIR}/webview-version.o
                        COMMAND ${RAVEN_DLLTOOL} -d ${taskschd_source}/ravenhost64.def -l ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-webview64.a
                        COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wno-unknown-pragmas -DRAVEN_WEBVIEW_VERSION=L"${RAVEN_WEBVIEW_VERSION}"
                            -I${webview_source}/include -I${RAVEN_WEBVIEW2_SDK_DIRECTORY}/webview2/include -I${webengine_source}
                            -Wl,--entry,DllMain,--no-insert-timestamp -o ${webview_folder}/EmbeddedBrowserWebView.dll ${webview_source}/webview.c
                            ${CMAKE_CURRENT_BINARY_DIR}/webview-version.o ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c
                            ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-webview64.a -lole32 -luser32 -lkernel32 -lgcc
                        DEPENDS ${webview_source}/webview.c ${webview_source}/webview.rc ${webengine_source}/webengine.h ${taskschd_source}/ravenhost64.def
                        VERBATIM)
                    add_custom_target(webview_component ALL DEPENDS ${webview_folder}/EmbeddedBrowserWebView.dll)
                    set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${webview_folder}/EmbeddedBrowserWebView.dll)
                endif()
                # raven-ieframe.dll, the WebBrowser control of ieframe that hosts embed, for each width: Raven code on the public headers.
                # The control draws pages with raven-webengine.dll when the runtime has it.
                set(ieframe_source ${PROJECT_SOURCE_DIR}/native/guest/raven-ieframe)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/raven-ieframe.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-ieframe.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_DLLTOOL} -d ${taskschd_source}/ravenhost64.def -l ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-ieframe64.a
                    COMMAND ${RAVEN_DLLTOOL32} -k -d ${taskschd_source}/ravenhost32.def -l ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-ieframe32.a
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -I${webengine_source} -Wl,--entry,DllMain,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/raven-ieframe.dll ${ieframe_source}/ieframe.c ${ieframe_source}/engine.c
                        ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c
                        ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-ieframe64.a -loleaut32 -lole32 -lurlmon -luser32 -lgdi32 -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -I${webengine_source} -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-ieframe.dll ${ieframe_source}/ieframe.c ${ieframe_source}/engine.c
                        ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c
                        ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-ieframe32.a -loleaut32 -lole32 -lurlmon -luser32 -lgdi32 -lkernel32 -lgcc
                    DEPENDS ${ieframe_source}/ieframe.c ${ieframe_source}/engine.c ${webengine_source}/webengine.h ${taskschd_source}/ravenhost64.def
                        ${taskschd_source}/ravenhost32.def VERBATIM)
                add_custom_target(ieframe_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/raven-ieframe.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-ieframe.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/raven-ieframe.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-ieframe.dll)
                foreach(width 64 32)
                    set(ieframe_client ${CMAKE_CURRENT_BINARY_DIR}/ieframe-client${width}.exe)
                    if(width EQUAL 64)
                        set(ieframe_compiler ${RAVEN_MINGW64})
                        set(ieframe_entry raven_entry)
                    else()
                        set(ieframe_compiler ${RAVEN_MINGW32})
                        set(ieframe_entry _raven_entry)
                    endif()
                    add_custom_command(OUTPUT ${ieframe_client}
                        COMMAND ${ieframe_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${ieframe_entry},--no-insert-timestamp
                            -o ${ieframe_client} ${LOADER_SOURCES}/ieframe_client.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c
                            -loleaut32 -lole32 -luser32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/ieframe_client.c VERBATIM)
                    add_custom_target(ieframe_fixture${width} ALL DEPENDS ${ieframe_client} ieframe_component)
                    add_test(NAME native_ieframe_x${width} COMMAND raven --run-process --execution=native ${ieframe_client})
                    set_tests_properties(native_ieframe_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                endforeach()
                # avrt.dll and mfplat.dll: the multimedia scheduler a media library registers its threads with, and the Media Foundation
                # factories it makes its samples, types and buffers with, for each width; mmdevapi.dll, the audio endpoints and the
                # streams programs play sound with.
                set(media_source ${PROJECT_SOURCE_DIR}/native/guest/raven-media)
                set(media_components ${CMAKE_CURRENT_BINARY_DIR}/avrt.dll ${CMAKE_CURRENT_BINARY_DIR}/mfplat.dll
                    ${CMAKE_CURRENT_BINARY_DIR}/x86/avrt.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/mfplat.dll
                    ${CMAKE_CURRENT_BINARY_DIR}/mmdevapi.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/mmdevapi.dll
                    ${CMAKE_CURRENT_BINARY_DIR}/raven-msacm32.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-msacm32.dll
                    ${CMAKE_CURRENT_BINARY_DIR}/resampledmo.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/resampledmo.dll)
                add_custom_command(OUTPUT ${media_components}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/avrt.dll
                        ${media_source}/avrt.c -lkernel32
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/mfplat.dll
                        ${media_source}/mfplat.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lole32 -luuid -lkernel32
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/avrt.dll
                        ${media_source}/avrt.c -lkernel32
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/mfplat.dll
                        ${media_source}/mfplat.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lole32 -luuid -lkernel32
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/mmdevapi.dll
                        ${media_source}/mmdevapi.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lole32 -lwinmm -luuid -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/mmdevapi.dll
                        ${media_source}/mmdevapi.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lole32 -lwinmm -luuid -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/raven-msacm32.dll
                        ${media_source}/msacm32.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lkernel32
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-msacm32.dll
                        ${media_source}/msacm32.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lkernel32
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/resampledmo.dll
                        ${media_source}/resampledmo.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lmfplat -luuid -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/resampledmo.dll
                        ${media_source}/resampledmo.c ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c -lmfplat -luuid -lkernel32 -lgcc
                    DEPENDS ${media_source}/avrt.c ${media_source}/mfplat.c ${media_source}/mmdevapi.c ${media_source}/msacm32.c ${media_source}/resampledmo.c
                        ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c VERBATIM)
                add_custom_target(media_component ALL DEPENDS ${media_components})
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${media_components})
                # A media library imports both, as cri_ware_unity.dll does; the fixture does too, and asks each one for its answers.
                foreach(width 64 32)
                    set(media_client ${CMAKE_CURRENT_BINARY_DIR}/media-client${width}.exe)
                    if(width EQUAL 64)
                        set(media_compiler ${RAVEN_MINGW64})
                        set(media_entry raven_entry)
                    else()
                        set(media_compiler ${RAVEN_MINGW32})
                        set(media_entry _raven_entry)
                    endif()
                    add_custom_command(OUTPUT ${media_client}
                        COMMAND ${media_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin
                            -Wl,--entry,${media_entry},--no-insert-timestamp
                            -o ${media_client} ${LOADER_SOURCES}/media_client.c -lavrt -lmfplat -lole32 -luuid -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/media_client.c VERBATIM)
                    add_custom_target(media_fixture${width} ALL DEPENDS ${media_client} media_component)
                    add_test(NAME native_media_x${width} COMMAND raven --run-process --execution=native ${media_client})
                    set_tests_properties(native_media_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # msacm32.dll's conversions between PCM and MS ADPCM.
                    set(acm_client ${CMAKE_CURRENT_BINARY_DIR}/acm-client${width}.exe)
                    add_custom_command(OUTPUT ${acm_client}
                        COMMAND ${media_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin
                            -Wl,--entry,${media_entry},--no-insert-timestamp
                            -o ${acm_client} ${LOADER_SOURCES}/acm_client.c -lmsacm32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/acm_client.c VERBATIM)
                    add_custom_target(acm_fixture${width} ALL DEPENDS ${acm_client} media_component)
                    add_test(NAME native_acm_x${width} COMMAND raven --run-process --execution=native ${acm_client})
                    set_tests_properties(native_acm_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                endforeach()
                # What mmdevapi.dll answers to calls out of order and arguments out of range. COM finds its class through raven-shell.dll,
                # which comes with the controls, and a 32-bit program has no wave output for a stream to play through yet.
                if(RAVEN_CONTROLS_COMPONENT_DIR)
                    set(mmdevapi_client ${CMAKE_CURRENT_BINARY_DIR}/mmdevapi-client64.exe)
                    add_custom_command(OUTPUT ${mmdevapi_client}
                        COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -fno-builtin
                            -Wl,--entry,raven_entry,--no-insert-timestamp
                            -o ${mmdevapi_client} ${LOADER_SOURCES}/mmdevapi_client.c -lole32 -luuid -lkernel32
                        DEPENDS ${LOADER_SOURCES}/mmdevapi_client.c VERBATIM)
                    add_custom_target(mmdevapi_fixture64 ALL DEPENDS ${mmdevapi_client} media_component)
                    add_test(NAME native_mmdevapi_x64 COMMAND raven --run-process --execution=native ${mmdevapi_client})
                    set_tests_properties(native_mmdevapi_x64 PROPERTIES TIMEOUT 20 ENVIRONMENT RAVEN_AUDIO=null
                        PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                endif()
                # SendInput: typed keys and mouse buttons reach the program's windows, for each width.
                foreach(width 64 32)
                    set(send_input_compiler ${RAVEN_MINGW64})
                    set(send_input_entry raven_entry)
                    if(width EQUAL 32)
                        set(send_input_compiler ${RAVEN_MINGW32})
                        set(send_input_entry _raven_entry)
                    endif()
                    set(send_input_client ${CMAKE_CURRENT_BINARY_DIR}/send-input${width}.exe)
                    add_custom_command(OUTPUT ${send_input_client}
                        COMMAND ${send_input_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${send_input_entry},--no-insert-timestamp
                            -o ${send_input_client} ${LOADER_SOURCES}/send_input_client.c -luser32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/send_input_client.c VERBATIM)
                    add_custom_target(send_input_fixture${width} ALL DEPENDS ${send_input_client})
                    add_test(NAME native_send_input_x${width} COMMAND raven --run-process --execution=native ${send_input_client})
                    set_tests_properties(native_send_input_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(bcp47mrm_client ${CMAKE_CURRENT_BINARY_DIR}/bcp47mrm${width}.exe)
                    add_custom_command(OUTPUT ${bcp47mrm_client}
                        COMMAND ${send_input_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${send_input_entry},--no-insert-timestamp
                            -o ${bcp47mrm_client} ${LOADER_SOURCES}/bcp47mrm_client.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/bcp47mrm_client.c VERBATIM)
                    add_custom_target(bcp47mrm_fixture${width} ALL DEPENDS ${bcp47mrm_client} bcp47mrm_component)
                    add_test(NAME native_bcp47mrm_x${width} COMMAND raven --run-process --execution=native ${bcp47mrm_client})
                    set_tests_properties(native_bcp47mrm_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(wnf_client ${CMAKE_CURRENT_BINARY_DIR}/wnf${width}.exe)
                    add_custom_command(OUTPUT ${wnf_client}
                        COMMAND ${send_input_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${send_input_entry},--no-insert-timestamp
                            -o ${wnf_client} ${LOADER_SOURCES}/wnf_client.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/wnf_client.c VERBATIM)
                    add_custom_target(wnf_fixture${width} ALL DEPENDS ${wnf_client})
                    add_test(NAME native_wnf_x${width} COMMAND raven --run-process --execution=native ${wnf_client})
                    set_tests_properties(native_wnf_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(ntdll_crt_client ${CMAKE_CURRENT_BINARY_DIR}/ntdll-crt${width}.exe)
                    add_custom_command(OUTPUT ${ntdll_crt_client}
                        COMMAND ${send_input_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${send_input_entry},--no-insert-timestamp
                            -o ${ntdll_crt_client} ${LOADER_SOURCES}/ntdll_crt_client.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/ntdll_crt_client.c VERBATIM)
                    add_custom_target(ntdll_crt_fixture${width} ALL DEPENDS ${ntdll_crt_client})
                    add_test(NAME native_ntdll_crt_x${width} COMMAND raven --run-process --execution=native ${ntdll_crt_client})
                    set_tests_properties(native_ntdll_crt_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(compare_objects_client ${CMAKE_CURRENT_BINARY_DIR}/compare-objects${width}.exe)
                    add_custom_command(OUTPUT ${compare_objects_client}
                        COMMAND ${send_input_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${send_input_entry},--no-insert-timestamp
                            -o ${compare_objects_client} ${LOADER_SOURCES}/compare_objects_client.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/compare_objects_client.c VERBATIM)
                    add_custom_target(compare_objects_fixture${width} ALL DEPENDS ${compare_objects_client})
                    add_test(NAME native_compare_objects_x${width} COMMAND raven --run-process --execution=native ${compare_objects_client})
                    set_tests_properties(native_compare_objects_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(ancestor_client ${CMAKE_CURRENT_BINARY_DIR}/ancestor${width}.exe)
                    add_custom_command(OUTPUT ${ancestor_client}
                        COMMAND ${send_input_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${send_input_entry},--no-insert-timestamp
                            -o ${ancestor_client} ${LOADER_SOURCES}/ancestor_client.c -luser32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/ancestor_client.c VERBATIM)
                    add_custom_target(ancestor_fixture${width} ALL DEPENDS ${ancestor_client})
                    add_test(NAME native_ancestor_x${width} COMMAND raven --run-process --execution=native ${ancestor_client})
                    set_tests_properties(native_ancestor_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(window_band_client ${CMAKE_CURRENT_BINARY_DIR}/window-band${width}.exe)
                    add_custom_command(OUTPUT ${window_band_client}
                        COMMAND ${send_input_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${send_input_entry},--no-insert-timestamp
                            -o ${window_band_client} ${LOADER_SOURCES}/window_band_client.c -luser32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/window_band_client.c VERBATIM)
                    add_custom_target(window_band_fixture${width} ALL DEPENDS ${window_band_client})
                    add_test(NAME native_window_band_x${width} COMMAND raven --run-process --execution=native ${window_band_client})
                    set_tests_properties(native_window_band_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(input_sink_client ${CMAKE_CURRENT_BINARY_DIR}/input-sink${width}.exe)
                    add_custom_command(OUTPUT ${input_sink_client}
                        COMMAND ${send_input_compiler} -nostdlib -O1 -fno-builtin -fno-stack-protector -Wl,--entry,${send_input_entry},--no-insert-timestamp
                            -o ${input_sink_client} ${LOADER_SOURCES}/input_sink_client.c -luser32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/input_sink_client.c VERBATIM)
                    add_custom_target(input_sink_fixture${width} ALL DEPENDS ${input_sink_client})
                    add_test(NAME native_input_sink_x${width} COMMAND raven --run-process --execution=native ${input_sink_client})
                    set_tests_properties(native_input_sink_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(thread_start_order_client ${CMAKE_CURRENT_BINARY_DIR}/thread-start-order${width}.exe)
                    add_custom_command(OUTPUT ${thread_start_order_client}
                        COMMAND ${send_input_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${send_input_entry},--no-insert-timestamp
                            -o ${thread_start_order_client} ${LOADER_SOURCES}/thread_start_order_client.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/thread_start_order_client.c VERBATIM)
                    add_custom_target(thread_start_order_fixture${width} ALL DEPENDS ${thread_start_order_client})
                    add_test(NAME native_thread_start_order_x${width} COMMAND raven --run-process --execution=native ${thread_start_order_client})
                    set_tests_properties(native_thread_start_order_x${width} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    add_test(NAME native_thread_start_order_serial_x${width} COMMAND raven --run-process --execution=native ${thread_start_order_client})
                    set_tests_properties(native_thread_start_order_serial_x${width} PROPERTIES TIMEOUT 60 ENVIRONMENT "RAVEN_SERIAL=1"
                        PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(ninput_client ${CMAKE_CURRENT_BINARY_DIR}/ninput${width}.exe)
                    add_custom_command(OUTPUT ${ninput_client}
                        COMMAND ${send_input_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${send_input_entry},--no-insert-timestamp
                            -o ${ninput_client} ${LOADER_SOURCES}/ninput_client.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/ninput_client.c VERBATIM)
                    add_custom_target(ninput_fixture${width} ALL DEPENDS ${ninput_client} ninput_component)
                    add_test(NAME native_ninput_x${width} COMMAND raven --run-process --execution=native ${ninput_client})
                    set_tests_properties(native_ninput_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(exhaustion_client ${CMAKE_CURRENT_BINARY_DIR}/memory-exhaustion${width}.exe)
                    add_custom_command(OUTPUT ${exhaustion_client}
                        COMMAND ${send_input_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${send_input_entry},--no-insert-timestamp
                            -o ${exhaustion_client} ${LOADER_SOURCES}/memory_exhaustion_client.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/memory_exhaustion_client.c VERBATIM)
                    add_custom_target(memory_exhaustion_fixture${width} ALL DEPENDS ${exhaustion_client})
                    add_test(NAME native_memory_exhaustion_x${width} COMMAND raven --run-process --execution=native ${exhaustion_client})
                    set_tests_properties(native_memory_exhaustion_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "exited with status 3221225495")
                endforeach()
                # WASAPI capture: the input endpoint, its audio client and IAudioCaptureClient, for each width.
                if(RAVEN_CONTROLS_COMPONENT_DIR)
                    foreach(width 64 32)
                        set(capture_compiler ${RAVEN_MINGW64})
                        set(capture_entry raven_entry)
                        if(width EQUAL 32)
                            set(capture_compiler ${RAVEN_MINGW32})
                            set(capture_entry _raven_entry)
                        endif()
                        set(capture_client ${CMAKE_CURRENT_BINARY_DIR}/wasapi-capture${width}.exe)
                        add_custom_command(OUTPUT ${capture_client}
                            COMMAND ${capture_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${capture_entry},--no-insert-timestamp
                                -o ${capture_client} ${LOADER_SOURCES}/wasapi_capture_client.c -lole32 -luuid -lkernel32 -lgcc
                            DEPENDS ${LOADER_SOURCES}/wasapi_capture_client.c VERBATIM)
                        add_custom_target(wasapi_capture_fixture${width} ALL DEPENDS ${capture_client} media_component)
                        add_test(NAME native_wasapi_capture_x${width} COMMAND raven --run-process --execution=native ${capture_client})
                        set_tests_properties(native_wasapi_capture_x${width} PROPERTIES TIMEOUT 30 ENVIRONMENT RAVEN_AUDIO=null
                            PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    endforeach()
                endif()
                # What resampledmo.dll makes of sound at another rate. COM finds its class through raven-shell.dll, as above.
                if(RAVEN_CONTROLS_COMPONENT_DIR)
                    foreach(width 64 32)
                        set(resampler_client ${CMAKE_CURRENT_BINARY_DIR}/resampler-client${width}.exe)
                        if(width EQUAL 64)
                            set(resampler_compiler ${RAVEN_MINGW64})
                            set(resampler_entry raven_entry)
                        else()
                            set(resampler_compiler ${RAVEN_MINGW32})
                            set(resampler_entry _raven_entry)
                        endif()
                        add_custom_command(OUTPUT ${resampler_client}
                            COMMAND ${resampler_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin
                                -Wl,--entry,${resampler_entry},--no-insert-timestamp
                                -o ${resampler_client} ${LOADER_SOURCES}/resampler_client.c -lmfplat -lole32 -luuid -lkernel32 -lgcc
                            DEPENDS ${LOADER_SOURCES}/resampler_client.c VERBATIM)
                        add_custom_target(resampler_fixture${width} ALL DEPENDS ${resampler_client} media_component)
                        add_test(NAME native_resampler_x${width} COMMAND raven --run-process --execution=native ${resampler_client})
                        set_tests_properties(native_resampler_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    endforeach()
                endif()
                # winscard.dll, the smart card interface, for each width: with no card service, every context is refused.
                set(winscard_source ${PROJECT_SOURCE_DIR}/native/guest/raven-winscard)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/winscard.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/winscard.dll
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/x86
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/winscard.dll
                        ${winscard_source}/winscard.c -lkernel32
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x86/winscard.dll ${winscard_source}/winscard.c -lkernel32
                    DEPENDS ${winscard_source}/winscard.c VERBATIM)
                add_custom_target(winscard_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/winscard.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/winscard.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/winscard.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/winscard.dll)
                foreach(width 64 32)
                    set(winscard_client ${CMAKE_CURRENT_BINARY_DIR}/winscard-client${width}.exe)
                    if(width EQUAL 64)
                        set(winscard_compiler ${RAVEN_MINGW64})
                        set(winscard_entry raven_entry)
                    else()
                        set(winscard_compiler ${RAVEN_MINGW32})
                        set(winscard_entry _raven_entry)
                    endif()
                    add_custom_command(OUTPUT ${winscard_client}
                        COMMAND ${winscard_compiler} -O2 -nostdlib -fno-stack-protector -fno-builtin
                            -Wl,--entry,${winscard_entry},--no-insert-timestamp
                            -o ${winscard_client} ${LOADER_SOURCES}/winscard_client.c -lwinscard -lkernel32
                        DEPENDS ${LOADER_SOURCES}/winscard_client.c VERBATIM)
                    add_custom_target(winscard_fixture${width} ALL DEPENDS ${winscard_client} winscard_component)
                    add_test(NAME native_winscard_x${width} COMMAND raven --run-process --execution=native ${winscard_client})
                    set_tests_properties(native_winscard_x${width} PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                endforeach()
                # The import libraries of ravenhost.dll's sound calls, which the guest audio components link against.
                set(winmm_source ${PROJECT_SOURCE_DIR}/native/guest/raven-winmm)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-audio64.a ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-audio32.a
                    COMMAND ${RAVEN_DLLTOOL} -d ${winmm_source}/ravenhost64.def -l ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-audio64.a
                    COMMAND ${RAVEN_DLLTOOL32} -k -d ${winmm_source}/ravenhost32.def -l ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-audio32.a
                    DEPENDS ${winmm_source}/ravenhost64.def ${winmm_source}/ravenhost32.def VERBATIM)
                add_custom_target(audio_imports ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-audio64.a ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-audio32.a)
                # raven-winmm.dll for each width: the timers, wave devices, mixer and PlaySound that winmm.dll forwards, on guest threads
                # over the same streams.
                set(winmm_files ${winmm_source}/main.c ${winmm_source}/timer.c ${winmm_source}/wave.c ${winmm_source}/mixer.c
                    ${winmm_source}/sound.c)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/raven-winmm.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-winmm.dll
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/raven-winmm.dll
                        ${winmm_files} ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c
                        ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-audio64.a -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--kill-at,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-winmm.dll
                        ${winmm_files} ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c
                        ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-audio32.a -lkernel32 -lgcc
                    DEPENDS ${winmm_files} ${winmm_source}/winmm_private.h ${PROJECT_SOURCE_DIR}/native/nt/raven_audio.h audio_imports
                    VERBATIM)
                add_custom_target(winmm_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/raven-winmm.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-winmm.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/raven-winmm.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/raven-winmm.dll)
                # dsound.dll for each width: DirectSound's devices, buffers and capture, mixed by a guest thread into one stream of the engine.
                set(dsound_source ${PROJECT_SOURCE_DIR}/native/guest/raven-dsound)
                set(dsound_files ${dsound_source}/device.c ${dsound_source}/buffer.c ${dsound_source}/mixer.c ${dsound_source}/capture.c)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/dsound.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/dsound.dll
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/dsound.dll
                        ${dsound_source}/dsound.def ${dsound_files} ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c
                        ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-audio64.a -luuid -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--kill-at,--enable-stdcall-fixup,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x86/dsound.dll
                        ${dsound_source}/dsound.def ${dsound_files} ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c
                        ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-audio32.a -luuid -lkernel32 -lgcc
                    DEPENDS ${dsound_files} ${dsound_source}/dsound_private.h ${dsound_source}/dsound.def ${PROJECT_SOURCE_DIR}/native/guest/raven-audio/samples.h
                        ${PROJECT_SOURCE_DIR}/native/nt/raven_audio.h audio_imports
                    VERBATIM)
                add_custom_target(dsound_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/dsound.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/dsound.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/dsound.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/dsound.dll)
                # xaudio2_9.dll for each width: XAudio2 2.9's engine and voices, mixed by a guest thread into one stream of the engine.
                set(xaudio2_source ${PROJECT_SOURCE_DIR}/native/guest/raven-xaudio2)
                set(xaudio2_files ${xaudio2_source}/engine.c ${xaudio2_source}/voice.c ${xaudio2_source}/source.c ${xaudio2_source}/mix.c
                    ${xaudio2_source}/stream.c ${xaudio2_source}/effects.c ${xaudio2_source}/xapo.c ${xaudio2_source}/meter.c
                    ${xaudio2_source}/reverb.c ${xaudio2_source}/fx.c ${xaudio2_source}/x3daudio.c)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/xaudio2_9.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/xaudio2_9.dll
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/xaudio2_9.dll
                        ${xaudio2_source}/xaudio2_9.def ${xaudio2_files} ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c
                        ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-audio64.a -luuid -lole32 -lucrtbase -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--kill-at,--enable-stdcall-fixup,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x86/xaudio2_9.dll
                        ${xaudio2_source}/xaudio2_9.def ${xaudio2_files} ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c
                        ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-audio32.a -luuid -lole32 -lucrtbase -lkernel32 -lgcc
                    DEPENDS ${xaudio2_files} ${xaudio2_source}/xaudio2_private.h ${xaudio2_source}/xaudio2_9.def
                        ${PROJECT_SOURCE_DIR}/native/guest/raven-audio/samples.h ${PROJECT_SOURCE_DIR}/native/nt/raven_audio.h audio_imports
                    VERBATIM)
                add_custom_target(xaudio2_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/xaudio2_9.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/xaudio2_9.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/xaudio2_9.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/xaudio2_9.dll)
                # dinput8.dll for each width: DirectInput 8 with the system mouse and keyboard, read from the runtime's record of the input.
                set(dinput8_source ${PROJECT_SOURCE_DIR}/native/guest/raven-dinput8)
                set(dinput8_files ${dinput8_source}/dinput.c ${dinput8_source}/device.c)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/dinput8.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/dinput8.dll
                    COMMAND ${RAVEN_DLLTOOL} -d ${dinput8_source}/ravenhost64.def -l ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-input64.a
                    COMMAND ${RAVEN_DLLTOOL32} -k -d ${dinput8_source}/ravenhost32.def -l ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-input32.a
                    COMMAND ${RAVEN_MINGW64} ${accprop_flags} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/dinput8.dll
                        ${dinput8_source}/dinput8.def ${dinput8_files} ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c
                        ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-input64.a -luuid -ldxguid -luser32 -lkernel32 -lgcc
                    COMMAND ${RAVEN_MINGW32} ${accprop_flags} -Wl,--entry,_DllMain@12,--kill-at,--enable-stdcall-fixup,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x86/dinput8.dll
                        ${dinput8_source}/dinput8.def ${dinput8_files} ${PROJECT_SOURCE_DIR}/native/guest/raven-dwrite/crt.c
                        ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-input32.a -luuid -ldxguid -luser32 -lkernel32 -lgcc
                    DEPENDS ${dinput8_files} ${dinput8_source}/dinput_private.h ${dinput8_source}/dinput8.def ${dinput8_source}/ravenhost64.def
                        ${dinput8_source}/ravenhost32.def ${PROJECT_SOURCE_DIR}/native/nt/raven_input.h
                    VERBATIM)
                add_custom_target(dinput8_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/dinput8.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/dinput8.dll)
                set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/dinput8.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/dinput8.dll)
                if(XKBCOMMON_FOUND)
                    # The host types and moves the mouse once the fixture is ready; the fixture reads it all through DirectInput.
                    add_executable(dinput_test desktop/dinput_test.cpp)
                    target_link_libraries(dinput_test PRIVATE raven_cpu)
                    foreach(width 64 32)
                        if(width EQUAL 64)
                            set(dinput_compiler ${RAVEN_MINGW64})
                            set(dinput_entry raven_entry)
                            set(dinput_component ${CMAKE_CURRENT_BINARY_DIR}/dinput8.dll)
                        else()
                            set(dinput_compiler ${RAVEN_MINGW32})
                            set(dinput_entry _raven_entry)
                            set(dinput_component ${CMAKE_CURRENT_BINARY_DIR}/x86/dinput8.dll)
                        endif()
                        set(dinput_client ${CMAKE_CURRENT_BINARY_DIR}/dinput-client${width}.exe)
                        add_custom_command(OUTPUT ${dinput_client}
                            COMMAND ${dinput_compiler} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${dinput_entry},--no-insert-timestamp
                                -o ${dinput_client} ${LOADER_SOURCES}/dinput_client.c -ldinput8 -ldxguid -luser32 -lkernel32 -lgcc
                            DEPENDS ${LOADER_SOURCES}/dinput_client.c VERBATIM)
                        add_custom_target(dinput_fixture${width} ALL DEPENDS ${dinput_client} dinput8_component)
                        add_dependencies(dinput_test dinput_fixture${width} raven-bootstrap)
                        add_test(NAME native_dinput_x${width} COMMAND dinput_test $<TARGET_FILE:raven-bootstrap> ${dinput_client} ${dinput_component})
                        set_tests_properties(native_dinput_x${width} PROPERTIES TIMEOUT 20)
                    endforeach()
                endif()
                # The fixture plays and records on the null device, so the pace of its buffers is the engine's alone.
                foreach(width 64 32)
                    if(width EQUAL 64)
                        set(audio_compiler ${RAVEN_MINGW64})
                        set(audio_entry raven_entry)
                    else()
                        set(audio_compiler ${RAVEN_MINGW32})
                        set(audio_entry _raven_entry)
                    endif()
                    set(wave_client ${CMAKE_CURRENT_BINARY_DIR}/wave-client${width}.exe)
                    add_custom_command(OUTPUT ${wave_client}
                        COMMAND ${audio_compiler} -O1 -nostdlib -fno-stack-protector -fno-builtin
                            -Wl,--entry,${audio_entry},--no-insert-timestamp
                            -o ${wave_client} ${LOADER_SOURCES}/wave_client.c -lwinmm -luser32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/wave_client.c VERBATIM)
                    add_custom_target(wave_fixture${width} ALL DEPENDS ${wave_client} winmm_component)
                    # In a folder of its own: the build tree beside the runtime holds the component as dsound.dll, which counts as the program's.
                    set(dsound_client ${CMAKE_CURRENT_BINARY_DIR}/dsound-x${width}/client.exe)
                    add_custom_command(OUTPUT ${dsound_client}
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/dsound-x${width}
                        COMMAND ${audio_compiler} -O1 -nostdlib -fno-stack-protector -fno-builtin
                            -Wl,--entry,${audio_entry},--no-insert-timestamp
                            -o ${dsound_client} ${LOADER_SOURCES}/dsound_client.c -ldsound -lole32 -luser32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/dsound_client.c VERBATIM)
                    add_custom_target(dsound_fixture${width} ALL DEPENDS ${dsound_client} dsound_component)
                    # XAudio2 2.9: its engine, mastering voice and a source voice that plays two buffers with its callbacks.
                    set(xaudio2_client ${CMAKE_CURRENT_BINARY_DIR}/xaudio2-x${width}/client.exe)
                    add_custom_command(OUTPUT ${xaudio2_client}
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/xaudio2-x${width}
                        COMMAND ${audio_compiler} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${audio_entry},--no-insert-timestamp
                            -o ${xaudio2_client} ${LOADER_SOURCES}/xaudio2_client.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/xaudio2_client.c VERBATIM)
                    add_custom_target(xaudio2_fixture${width} ALL DEPENDS ${xaudio2_client} xaudio2_component)
                    add_test(NAME native_xaudio2_x${width} COMMAND raven --run-process --execution=native ${xaudio2_client})
                    set_tests_properties(native_xaudio2_x${width} PROPERTIES TIMEOUT 30 ENVIRONMENT RAVEN_AUDIO=null
                        PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # XAudio2 2.9 source voices of Microsoft ADPCM: the formats taken and refused, and a buffer of whole blocks played to its end.
                    set(xaudio2_adpcm_client ${CMAKE_CURRENT_BINARY_DIR}/xaudio2-x${width}/adpcm-client.exe)
                    add_custom_command(OUTPUT ${xaudio2_adpcm_client}
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/xaudio2-x${width}
                        COMMAND ${audio_compiler} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${audio_entry},--no-insert-timestamp
                            -o ${xaudio2_adpcm_client} ${LOADER_SOURCES}/xaudio2_adpcm_client.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/xaudio2_adpcm_client.c VERBATIM)
                    add_custom_target(xaudio2_adpcm_fixture${width} ALL DEPENDS ${xaudio2_adpcm_client} xaudio2_component)
                    add_test(NAME native_xaudio2_adpcm_x${width} COMMAND raven --run-process --execution=native ${xaudio2_adpcm_client})
                    set_tests_properties(native_xaudio2_adpcm_x${width} PROPERTIES TIMEOUT 30 ENVIRONMENT RAVEN_AUDIO=null
                        PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # XAudio2 2.9 effect chains of the program's own XAPOs: locked, run in place or not, parameters, enabling and lifetime.
                    set(xaudio2_effects_client ${CMAKE_CURRENT_BINARY_DIR}/xaudio2-x${width}/effects-client.exe)
                    add_custom_command(OUTPUT ${xaudio2_effects_client}
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/xaudio2-x${width}
                        COMMAND ${audio_compiler} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${audio_entry},--no-insert-timestamp
                            -o ${xaudio2_effects_client} ${LOADER_SOURCES}/xaudio2_effects_client.c -lole32 -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/xaudio2_effects_client.c ${LOADER_SOURCES}/test_xapo.h VERBATIM)
                    add_custom_target(xaudio2_effects_fixture${width} ALL DEPENDS ${xaudio2_effects_client} xaudio2_component)
                    add_test(NAME native_xaudio2_effects_x${width} COMMAND raven --run-process --execution=native --timeout-ms=20000 ${xaudio2_effects_client})
                    set_tests_properties(native_xaudio2_effects_x${width} PROPERTIES TIMEOUT 30 ENVIRONMENT RAVEN_AUDIO=null
                        PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # XAudio2 2.9's volume meter on source voices of float samples and of Microsoft ADPCM.
                    set(xaudio2_meter_client ${CMAKE_CURRENT_BINARY_DIR}/xaudio2-x${width}/meter-client.exe)
                    add_custom_command(OUTPUT ${xaudio2_meter_client}
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/xaudio2-x${width}
                        COMMAND ${audio_compiler} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${audio_entry},--no-insert-timestamp
                            -o ${xaudio2_meter_client} ${LOADER_SOURCES}/xaudio2_meter_client.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/xaudio2_meter_client.c ${LOADER_SOURCES}/xaudio2fx_types.h VERBATIM)
                    add_custom_target(xaudio2_meter_fixture${width} ALL DEPENDS ${xaudio2_meter_client} xaudio2_component)
                    add_test(NAME native_xaudio2_meter_x${width} COMMAND raven --run-process --execution=native ${xaudio2_meter_client})
                    set_tests_properties(native_xaudio2_meter_x${width} PROPERTIES TIMEOUT 30 ENVIRONMENT RAVEN_AUDIO=null
                        PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # XAudio2 2.9's reverb: parameters, formats, its tail and its dry sound.
                    set(xaudio2_reverb_client ${CMAKE_CURRENT_BINARY_DIR}/xaudio2-x${width}/reverb-client.exe)
                    add_custom_command(OUTPUT ${xaudio2_reverb_client}
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/xaudio2-x${width}
                        COMMAND ${audio_compiler} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${audio_entry},--no-insert-timestamp
                            -o ${xaudio2_reverb_client} ${LOADER_SOURCES}/xaudio2_reverb_client.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/xaudio2_reverb_client.c ${LOADER_SOURCES}/xaudio2fx_types.h VERBATIM)
                    add_custom_target(xaudio2_reverb_fixture${width} ALL DEPENDS ${xaudio2_reverb_client} xaudio2_component)
                    add_test(NAME native_xaudio2_reverb_x${width} COMMAND raven --run-process --execution=native ${xaudio2_reverb_client})
                    set_tests_properties(native_xaudio2_reverb_x${width} PROPERTIES TIMEOUT 30 ENVIRONMENT RAVEN_AUDIO=null
                        PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # CreateFX: the effects of xapofx.h by their classes, with their defaults and parameters.
                    set(xaudio2_fx_client ${CMAKE_CURRENT_BINARY_DIR}/xaudio2-x${width}/fx-client.exe)
                    add_custom_command(OUTPUT ${xaudio2_fx_client}
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/xaudio2-x${width}
                        COMMAND ${audio_compiler} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${audio_entry},--no-insert-timestamp
                            -o ${xaudio2_fx_client} ${LOADER_SOURCES}/xaudio2_fx_client.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/xaudio2_fx_client.c ${LOADER_SOURCES}/xaudio2fx_types.h VERBATIM)
                    add_custom_target(xaudio2_fx_fixture${width} ALL DEPENDS ${xaudio2_fx_client} xaudio2_component)
                    add_test(NAME native_xaudio2_fx_x${width} COMMAND raven --run-process --execution=native ${xaudio2_fx_client})
                    set_tests_properties(native_xaudio2_fx_x${width} PROPERTIES TIMEOUT 30 ENVIRONMENT RAVEN_AUDIO=null
                        PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # xWMA, decoded by GStreamer's libav plugin on the host: registered only where that decoder is installed.
                    if(NOT DEFINED RAVEN_WMA_DECODER)
                        find_program(RAVEN_GST_INSPECT gst-inspect-1.0)
                        set(RAVEN_WMA_DECODER OFF)
                        if(RAVEN_GST_INSPECT)
                            execute_process(COMMAND ${RAVEN_GST_INSPECT} avdec_wmav2 RESULT_VARIABLE wma_missing OUTPUT_QUIET ERROR_QUIET)
                            if(wma_missing EQUAL 0)
                                set(RAVEN_WMA_DECODER ON)
                            endif()
                        endif()
                    endif()
                    if(RAVEN_WMA_DECODER)
                        set(xaudio2_xwma_client ${CMAKE_CURRENT_BINARY_DIR}/xaudio2-x${width}/xwma-client.exe)
                        add_custom_command(OUTPUT ${xaudio2_xwma_client}
                            COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/xaudio2-x${width}
                            COMMAND ${audio_compiler} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${audio_entry},--no-insert-timestamp
                                -o ${xaudio2_xwma_client} ${LOADER_SOURCES}/xaudio2_xwma_client.c -lkernel32 -lgcc
                            DEPENDS ${LOADER_SOURCES}/xaudio2_xwma_client.c ${LOADER_SOURCES}/xaudio2fx_types.h VERBATIM)
                        add_custom_target(xaudio2_xwma_fixture${width} ALL DEPENDS ${xaudio2_xwma_client} xaudio2_component)
                        string(REPLACE "/" "\\" xwma_tone "Z:${LOADER_SOURCES}/xwma_tone.bin")
                        add_test(NAME native_xaudio2_xwma_x${width} COMMAND raven --run-process --execution=native ${xaudio2_xwma_client} -- ${xwma_tone})
                        set_tests_properties(native_xaudio2_xwma_x${width} PROPERTIES TIMEOUT 30 ENVIRONMENT RAVEN_AUDIO=null
                            PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    endif()
                    # X3DAudio: panning, distance, delay and Doppler of an emitter around a listener.
                    set(x3daudio_client ${CMAKE_CURRENT_BINARY_DIR}/xaudio2-x${width}/x3daudio-client.exe)
                    add_custom_command(OUTPUT ${x3daudio_client}
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/xaudio2-x${width}
                        COMMAND ${audio_compiler} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,${audio_entry},--no-insert-timestamp
                            -o ${x3daudio_client} ${LOADER_SOURCES}/x3daudio_client.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/x3daudio_client.c VERBATIM)
                    add_custom_target(x3daudio_fixture${width} ALL DEPENDS ${x3daudio_client} xaudio2_component)
                    add_test(NAME native_x3daudio_x${width} COMMAND raven --run-process --execution=native ${x3daudio_client})
                    set_tests_properties(native_x3daudio_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    set(dsound_load_dir ${CMAKE_CURRENT_BINARY_DIR}/dsound-load-x${width})
                    set(dsound_local_dir ${CMAKE_CURRENT_BINARY_DIR}/dsound-local-x${width})
                    set(dsound_load_client ${dsound_load_dir}/dsound-load-client.exe)
                    set(dsound_local_client ${dsound_local_dir}/dsound-local-client.exe)
                    set(dsound_local_stub ${dsound_local_dir}/dsound.dll)
                    if(width EQUAL 32)
                        set(dsound_stub_flags -Wl,--kill-at)
                        set(dsound_stub_entry _DllMain@12)
                    else()
                        set(dsound_stub_flags)
                        set(dsound_stub_entry DllMain)
                    endif()
                    add_custom_command(OUTPUT ${dsound_load_client} ${dsound_local_client} ${dsound_local_stub}
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${dsound_load_dir} ${dsound_local_dir}
                        COMMAND ${audio_compiler} -O1 -nostdlib -fno-stack-protector -fno-builtin
                            -Wl,--entry,${audio_entry},--no-insert-timestamp
                            -o ${dsound_load_client} ${LOADER_SOURCES}/dsound_load_client.c -lkernel32 -lgcc
                        COMMAND ${audio_compiler} -O1 -nostdlib -fno-stack-protector -fno-builtin -DEXPECT_LOCAL_DSOUND
                            -Wl,--entry,${audio_entry},--no-insert-timestamp
                            -o ${dsound_local_client} ${LOADER_SOURCES}/dsound_load_client.c -ldsound -lkernel32 -lgcc
                        COMMAND ${audio_compiler} -O1 -nostdlib -fno-stack-protector -fno-builtin -shared
                            -Wl,--entry,${dsound_stub_entry},--no-insert-timestamp ${dsound_stub_flags}
                            -o ${dsound_local_stub} ${LOADER_SOURCES}/dsound_local_stub.c -lkernel32 -lgcc
                        DEPENDS ${LOADER_SOURCES}/dsound_load_client.c ${LOADER_SOURCES}/dsound_local_stub.c VERBATIM)
                    add_custom_target(dsound_load_fixture${width} ALL
                        DEPENDS ${dsound_load_client} ${dsound_local_client} ${dsound_local_stub})
                    add_test(NAME native_wave_x${width} COMMAND raven --run-process --execution=native ${wave_client})
                    set_tests_properties(native_wave_x${width} PROPERTIES TIMEOUT 30 ENVIRONMENT RAVEN_AUDIO=null
                        PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    add_test(NAME native_dsound_load_x${width} COMMAND raven --run-process --execution=native ${dsound_load_client})
                    set_tests_properties(native_dsound_load_x${width} PROPERTIES TIMEOUT 30
                        PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    add_test(NAME native_dsound_local_x${width} COMMAND raven --run-process --execution=native ${dsound_local_client})
                    set_tests_properties(native_dsound_local_x${width} PROPERTIES TIMEOUT 30 ENVIRONMENT RAVEN_AUDIO=null
                        PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    # COM finds the class through raven-shell.dll, which comes with the controls.
                    if(width EQUAL 64)
                        set(dsound_shell "${RAVEN_CONTROLS_COMPONENT_DIR}")
                    else()
                        set(dsound_shell "${RAVEN_CONTROLS32_COMPONENT_DIR}")
                    endif()
                    if(dsound_shell)
                        add_test(NAME native_dsound_x${width} COMMAND raven --run-process --execution=native ${dsound_client})
                        set_tests_properties(native_dsound_x${width} PROPERTIES TIMEOUT 30 ENVIRONMENT RAVEN_AUDIO=null
                            PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                    endif()
                endforeach()
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86-ucrt-client.exe
                    COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector -fno-builtin
                        -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x86-ucrt-client.exe ${LOADER_SOURCES}/x86_ucrt_client.c -lkernel32
                    DEPENDS ${LOADER_SOURCES}/x86_ucrt_client.c VERBATIM)
                add_custom_target(x86_ucrt_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/x86-ucrt-client.exe x86_ucrt_component)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86-ucrt-vc2022.exe
                    COMMAND ${RAVEN_MINGW32} -O1 -nostdlib -fno-stack-protector -fno-builtin
                        -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x86-ucrt-vc2022.exe ${LOADER_SOURCES}/ucrt_vc2022_client.c -lkernel32
                    DEPENDS ${LOADER_SOURCES}/ucrt_vc2022_client.c VERBATIM)
                add_custom_target(x86_ucrt_vc2022_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/x86-ucrt-vc2022.exe x86_ucrt_component)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86-ucrt-time.exe
                    COMMAND ${RAVEN_MINGW32} -O1 -nostdlib -fno-stack-protector -fno-builtin
                        -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x86-ucrt-time.exe ${LOADER_SOURCES}/ucrt_time_client.c -lkernel32
                    DEPENDS ${LOADER_SOURCES}/ucrt_time_client.c VERBATIM)
                add_custom_target(x86_ucrt_time_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/x86-ucrt-time.exe x86_ucrt_component)
                if(TARGET vulkan_thunk32_generated)
                    add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86-vulkan-client.exe
                        COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector -fno-builtin
                            -Wl,--entry,_raven_entry,--no-insert-timestamp
                            -o ${CMAKE_CURRENT_BINARY_DIR}/x86-vulkan-client.exe ${LOADER_SOURCES}/x86_vulkan_client.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/x86_vulkan_client.c VERBATIM)
                    add_custom_target(x86_vulkan_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/x86-vulkan-client.exe)
                    # The loader's own messages say why no driver answers when the instance cannot be made.
                    add_test(NAME native_x86_vulkan_compute COMMAND ${CMAKE_COMMAND} -E env VK_DRIVER_FILES=${RAVEN_LAVAPIPE_ICD}
                        VK_LOADER_DEBUG=error,warn,driver
                        $<TARGET_FILE:raven> --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/x86-vulkan-client.exe)
                    set_tests_properties(native_x86_vulkan_compute PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                endif()
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86-load-client.exe
                    COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector -fno-builtin
                        -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x86-load-client.exe ${LOADER_SOURCES}/x86_load_client.c -lkernel32
                    DEPENDS ${LOADER_SOURCES}/x86_load_client.c VERBATIM)
                add_custom_target(x86_load_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/x86-load-client.exe)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86-missing-import.dll
                    COMMAND ${RAVEN_DLLTOOL32} -d ${LOADER_SOURCES}/missing_dependency.def
                        -l ${CMAKE_CURRENT_BINARY_DIR}/x86-missing-dependency.a
                    COMMAND ${RAVEN_MINGW32} -shared -nostdlib -O2 -Wl,--entry,0,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x86-missing-import.dll ${LOADER_SOURCES}/missing_import.c
                        ${CMAKE_CURRENT_BINARY_DIR}/x86-missing-dependency.a
                    DEPENDS ${LOADER_SOURCES}/missing_dependency.def ${LOADER_SOURCES}/missing_import.c VERBATIM)
                add_custom_target(x86_missing_import_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/x86-missing-import.dll)
                string(REPLACE "/" "\\" X86_MISSING_IMPORT "Z:${CMAKE_CURRENT_BINARY_DIR}/x86-missing-import.dll")
                add_test(NAME native_x86_missing_import_trace COMMAND raven --run-process --execution=native
                    ${CMAKE_CURRENT_BINARY_DIR}/x86-load-client.exe -- ${X86_MISSING_IMPORT})
                set_tests_properties(native_x86_missing_import_trace PROPERTIES TIMEOUT 20 ENVIRONMENT RAVEN_TRACE_X86=1
                    PASS_REGULAR_EXPRESSION "raven_missing_dependency[.]dll!RavenMissingImport")
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x64-missing-import.dll ${CMAKE_CURRENT_BINARY_DIR}/x64-load-client.exe
                    COMMAND ${RAVEN_DLLTOOL} -d ${LOADER_SOURCES}/missing_dependency.def
                        -l ${CMAKE_CURRENT_BINARY_DIR}/x64-missing-dependency.a
                    COMMAND ${RAVEN_MINGW64} -shared -nostdlib -O2 -Wl,--entry,0,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x64-missing-import.dll ${LOADER_SOURCES}/missing_import.c
                        ${CMAKE_CURRENT_BINARY_DIR}/x64-missing-dependency.a
                    COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,raven_entry,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/x64-load-client.exe ${LOADER_SOURCES}/x86_load_client.c -lkernel32
                    DEPENDS ${LOADER_SOURCES}/missing_dependency.def ${LOADER_SOURCES}/missing_import.c
                        ${LOADER_SOURCES}/x86_load_client.c VERBATIM)
                add_custom_target(x64_missing_import_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/x64-missing-import.dll
                    ${CMAKE_CURRENT_BINARY_DIR}/x64-load-client.exe)
                string(REPLACE "/" "\\" X64_MISSING_IMPORT "Z:${CMAKE_CURRENT_BINARY_DIR}/x64-missing-import.dll")
                add_test(NAME native_x64_missing_import_trace COMMAND raven --run-process --execution=native
                    ${CMAKE_CURRENT_BINARY_DIR}/x64-load-client.exe -- ${X64_MISSING_IMPORT})
                set_tests_properties(native_x64_missing_import_trace PROPERTIES TIMEOUT 20 ENVIRONMENT RAVEN_TRACE_FAIL=1
                    PASS_REGULAR_EXPRESSION "raven_missing_dependency[.]dll!RavenMissingImport")
                set(RAVEN_DXVK_PE32_DIR "" CACHE PATH "Directory holding the 32-bit DXVK libraries (d3d9.dll)")
                if(RAVEN_DXVK_PE32_DIR AND EXISTS "${RAVEN_DXVK_PE32_DIR}/d3d9.dll")
                    string(REPLACE "/" "\\" X86_DXVK_D3D9 "Z:${RAVEN_DXVK_PE32_DIR}/d3d9.dll")
                    add_test(NAME native_x86_dxvk_d3d9_load COMMAND raven --run-process --execution=native
                        ${CMAKE_CURRENT_BINARY_DIR}/x86-load-client.exe -- ${X86_DXVK_D3D9})
                    set_tests_properties(native_x86_dxvk_d3d9_load PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                endif()
                add_test(NAME native_x86_ucrt COMMAND raven --run-process --execution=native
                    ${CMAKE_CURRENT_BINARY_DIR}/x86-ucrt-client.exe)
                set_tests_properties(native_x86_ucrt PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                add_test(NAME native_ucrt_vc2022_x86 COMMAND raven --run-process --execution=native
                    ${CMAKE_CURRENT_BINARY_DIR}/x86-ucrt-vc2022.exe)
                set_tests_properties(native_ucrt_vc2022_x86 PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/ucrt-vc2022-prefix32)
                add_test(NAME native_ucrt_time_x86 COMMAND raven --run-process --execution=native
                    ${CMAKE_CURRENT_BINARY_DIR}/x86-ucrt-time.exe)
                set_tests_properties(native_ucrt_time_x86 PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/ucrt-time-prefix32)
                add_test(NAME native_x86_d3d9_objects COMMAND raven --run-process --execution=native
                    ${CMAKE_CURRENT_BINARY_DIR}/x86-d3d9-client.exe)
                set_tests_properties(native_x86_d3d9_objects PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                add_test(NAME native_x86_kernel_cli COMMAND raven --run-process --execution=native
                    ${CMAKE_CURRENT_BINARY_DIR}/x86-kernel-client.exe)
                set_tests_properties(native_x86_kernel_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                # The desktop contracts below are width-neutral; each fixture is the same source the x64 runtime qualifies.
                set(X86_DESKTOP_CLIENTS default window_text coordinate focus message)
                foreach(CLIENT ${X86_DESKTOP_CLIENTS})
                    add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86-desktop-${CLIENT}.exe
                        COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector -fno-builtin
                            -Wl,--entry,_raven_entry,--no-insert-timestamp
                            -o ${CMAKE_CURRENT_BINARY_DIR}/x86-desktop-${CLIENT}.exe
                            ${LOADER_SOURCES}/${CLIENT}_client.c -lkernel32 -luser32 -lgdi32
                        DEPENDS ${LOADER_SOURCES}/${CLIENT}_client.c VERBATIM)
                    list(APPEND X86_DESKTOP_EXECUTABLES ${CMAKE_CURRENT_BINARY_DIR}/x86-desktop-${CLIENT}.exe)
                    add_test(NAME native_x86_desktop_${CLIENT} COMMAND raven --run-process --execution=native
                        ${CMAKE_CURRENT_BINARY_DIR}/x86-desktop-${CLIENT}.exe)
                    set_tests_properties(native_x86_desktop_${CLIENT} PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                endforeach()
                add_custom_target(x86_desktop_fixtures ALL DEPENDS ${X86_DESKTOP_EXECUTABLES})
                foreach(PHASE 1 2)
                    add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/x86-registry-${PHASE}.exe
                        COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector -fno-builtin -DRAVEN_PHASE=${PHASE}
                            -Wl,--entry,_raven_entry,--no-insert-timestamp
                            -o ${CMAKE_CURRENT_BINARY_DIR}/x86-registry-${PHASE}.exe ${LOADER_SOURCES}/x86_registry_client.c -ladvapi32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/x86_registry_client.c VERBATIM)
                endforeach()
                add_custom_target(x86_registry_fixtures ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/x86-registry-1.exe ${CMAKE_CURRENT_BINARY_DIR}/x86-registry-2.exe)
                add_test(NAME native_x86_registry COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-x86-registry.py
                    $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/x86-registry-1.exe ${CMAKE_CURRENT_BINARY_DIR}/x86-registry-2.exe
                    ${CMAKE_CURRENT_BINARY_DIR}/registry-prefix)
                set_tests_properties(native_x86_registry PROPERTIES TIMEOUT 40)
                # Full application workflow: needs the Wayland presentation backend, the text engine and a headless compositor.
                find_program(RAVEN_LABWC labwc)
                find_program(RAVEN_GRIM grim)
                find_program(RAVEN_WLRCTL wlrctl)
                find_program(RAVEN_WLR_RANDR wlr-randr)
                # Screenshot analysis needs Pillow; take the first interpreter that provides it.
                set(RAVEN_PIL_PYTHON "")
                foreach(CANDIDATE ${Python3_EXECUTABLE} /usr/bin/python3)
                    if(NOT RAVEN_PIL_PYTHON AND EXISTS ${CANDIDATE})
                        execute_process(COMMAND ${CANDIDATE} -c "import PIL" RESULT_VARIABLE CANDIDATE_RESULT OUTPUT_QUIET ERROR_QUIET)
                        if(CANDIDATE_RESULT EQUAL 0)
                            set(RAVEN_PIL_PYTHON ${CANDIDATE})
                        endif()
                    endif()
                endforeach()
                # The experimental X11 desktop is checked on an isolated Xvfb server with Openbox; xdotool drives and probes it.
                find_program(RAVEN_XVFB Xvfb)
                find_program(RAVEN_OPENBOX openbox)
                find_program(RAVEN_XDOTOOL xdotool)
                set(RAVEN_X11_TESTS OFF)
                if(XCB_CLIENT_FOUND AND RAVEN_XVFB AND RAVEN_OPENBOX AND RAVEN_XDOTOOL AND RAVEN_PIL_PYTHON)
                    set(RAVEN_X11_TESTS ON)
                endif()
                if(TARGET raven_wayland AND RAVEN_SKIA_LIBRARY AND RAVEN_LABWC AND RAVEN_GRIM AND RAVEN_WLRCTL AND RAVEN_PIL_PYTHON
                   AND EXISTS "${RAVEN_MINESWEEPER}")
                    add_test(NAME native_minesweeper_workflow COMMAND ${RAVEN_PIL_PYTHON}
                        ${PROJECT_SOURCE_DIR}/scripts/native-minesweeper.py $<TARGET_FILE:raven>
                        "${RAVEN_MINESWEEPER}" ${CMAKE_CURRENT_BINARY_DIR}/minesweeper-evidence)
                    set_tests_properties(native_minesweeper_workflow PROPERTIES TIMEOUT 240 RESOURCE_LOCK raven_compositor)
                elseif(NOT EXISTS "${RAVEN_MINESWEEPER}")
                    add_test(NAME native_minesweeper_workflow COMMAND ${CMAKE_COMMAND} -E echo
                        "SKIP: set RAVEN_MINESWEEPER to a user-supplied Minesweeper executable")
                    set_tests_properties(native_minesweeper_workflow PROPERTIES SKIP_REGULAR_EXPRESSION "SKIP:")
                endif()
                # Notepad++ across three fresh processes needs the guest controls component, keyboard input and a clipboard reader as well.
                find_program(RAVEN_WTYPE wtype)
                find_program(RAVEN_WLPASTE wl-paste)
                if(TARGET raven_wayland AND RAVEN_SKIA_LIBRARY AND RAVEN_LABWC AND RAVEN_GRIM AND RAVEN_WLRCTL AND RAVEN_WTYPE AND RAVEN_WLPASTE
                   AND RAVEN_PIL_PYTHON AND RAVEN_CONTROLS_COMPONENT_DIR AND EXISTS ${RAVEN_TESTDATA_DIR}/npp/notepad++.exe)
                    add_test(NAME native_notepadpp_workflow COMMAND ${RAVEN_PIL_PYTHON}
                        ${PROJECT_SOURCE_DIR}/scripts/native-npp.py $<TARGET_FILE:raven>
                        ${RAVEN_TESTDATA_DIR}/npp ${CMAKE_CURRENT_BINARY_DIR}/notepadpp-evidence)
                    set_tests_properties(native_notepadpp_workflow PROPERTIES TIMEOUT 1200 RESOURCE_LOCK raven_compositor)
                endif()
                # The compositor maximizes and restores a window with its own shortcut; the program hears SC_MAXIMIZE and SC_RESTORE.
                if(TARGET raven_wayland AND TARGET frame_restore_fixture AND RAVEN_LABWC AND RAVEN_WLRCTL AND RAVEN_WTYPE)
                    add_test(NAME native_host_maximize COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-host-maximize.py
                        $<TARGET_FILE:raven> ${FRAME_RESTORE_FIXTURE} ${CMAKE_CURRENT_BINARY_DIR}/host-maximize)
                    set_tests_properties(native_host_maximize PROPERTIES TIMEOUT 90 RESOURCE_LOCK raven_compositor)
                endif()
                # A maximized window that places its sizing border past the edges of the work area shows, and takes a click where it shows.
                if(TARGET raven_wayland AND TARGET maximized_border_fixture AND RAVEN_LABWC AND RAVEN_WLRCTL AND RAVEN_GRIM)
                    add_test(NAME native_maximized_border COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-maximized-border.py
                        $<TARGET_FILE:raven> ${MAXIMIZED_BORDER_FIXTURE} ${CMAKE_CURRENT_BINARY_DIR}/maximized-border)
                    set_tests_properties(native_maximized_border PROPERTIES TIMEOUT 90)
                endif()
                if(TARGET raven_wayland AND TARGET maximized_border32_fixture AND RAVEN_LABWC AND RAVEN_WLRCTL AND RAVEN_GRIM)
                    add_test(NAME native_maximized_border_x32 COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-maximized-border.py
                        $<TARGET_FILE:raven> ${MAXIMIZED_BORDER32_FIXTURE} ${CMAKE_CURRENT_BINARY_DIR}/maximized-border-x32)
                    set_tests_properties(native_maximized_border_x32 PROPERTIES TIMEOUT 90)
                endif()
                # One present to a hidden window, whose swap chain the Vulkan bridge keeps, and to a shown one, whose swap chain the driver keeps.
                if(TARGET raven_wayland AND TARGET vulkan_hidden_present64_fixture AND RAVEN_LABWC)
                    add_test(NAME native_vulkan_mixed_present_x64 COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-vulkan-mixed-present.py
                        $<TARGET_FILE:raven> ${VULKAN_FIXTURES}/hidden-present64.exe ${CMAKE_CURRENT_BINARY_DIR}/vulkan-mixed-present)
                    set_tests_properties(native_vulkan_mixed_present_x64 PROPERTIES TIMEOUT 60 ENVIRONMENT "${RAVEN_PRESENT_VALIDATION}")
                endif()
                # A host file picked in the file dialog: the program may read what it opened and write what it saved, nothing more.
                if(TARGET raven_wayland AND TARGET picker_fixture AND RAVEN_CONTROLS_COMPONENT_DIR AND RAVEN_LABWC AND RAVEN_WLRCTL AND RAVEN_WTYPE)
                    add_test(NAME native_file_picker COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-picker.py
                        $<TARGET_FILE:raven> ${PICKER_FIXTURE} ${CMAKE_CURRENT_BINARY_DIR}/file-picker)
                    set_tests_properties(native_file_picker PROPERTIES TIMEOUT 240 RESOURCE_LOCK raven_compositor)
                endif()
                find_program(RAVEN_XCLIP xclip)
                if(RAVEN_X11_TESTS AND RAVEN_SKIA_LIBRARY AND RAVEN_XCLIP AND RAVEN_CONTROLS_COMPONENT_DIR AND EXISTS ${RAVEN_TESTDATA_DIR}/npp/notepad++.exe)
                    add_test(NAME native_x11_notepadpp_workflow COMMAND ${RAVEN_PIL_PYTHON}
                        ${PROJECT_SOURCE_DIR}/scripts/native-npp.py $<TARGET_FILE:raven>
                        ${RAVEN_TESTDATA_DIR}/npp ${CMAKE_CURRENT_BINARY_DIR}/x11-notepadpp-evidence x11)
                    set_tests_properties(native_x11_notepadpp_workflow PROPERTIES TIMEOUT 1200)
                endif()
                # The Visual C++ 2015-2022 redistributables, downloaded from Microsoft into RAVEN_REDIST_DIRECTORY: installed with their progress
                # window from a fresh prefix, checked from a program, installed again and removed.
                set(RAVEN_REDIST_DIRECTORY "" CACHE PATH "Directory holding vc_redist.x64.exe and vc_redist.x86.exe as Microsoft publishes them")
                # Authenticode on the redistributables as Microsoft signs them, against the roots Windows trusts: each must verify, a changed
                # copy must not.
                if(RAVEN_REDIST_DIRECTORY AND RAVEN_ROOT_CERTIFICATE_DIRECTORY AND EXISTS ${RAVEN_REDIST_DIRECTORY}/vc_redist.x64.exe
                   AND EXISTS ${RAVEN_REDIST_DIRECTORY}/vc2013_x64.exe AND EXISTS ${RAVEN_REDIST_DIRECTORY}/vc2010_x86.exe
                   AND EXISTS ${RAVEN_REDIST_DIRECTORY}/vc2005_x86.exe)
                    add_test(NAME native_authenticode COMMAND authenticode_test ${RAVEN_REDIST_DIRECTORY}/vc_redist.x64.exe
                        ${RAVEN_REDIST_DIRECTORY}/vc2013_x64.exe ${RAVEN_REDIST_DIRECTORY}/vc2010_x86.exe ${RAVEN_REDIST_DIRECTORY}/vc2005_x86.exe)
                    set_tests_properties(native_authenticode PROPERTIES TIMEOUT 120 PASS_REGULAR_EXPRESSION "PASS: signatures verified")
                endif()
                foreach(redist_arch x64 x86)
                    set(redist_folder system32)
                    if(redist_arch STREQUAL x86)
                        set(redist_folder syswow64)
                    endif()
                    if(TARGET raven_wayland AND RAVEN_LABWC AND RAVEN_GRIM AND RAVEN_PIL_PYTHON AND RAVEN_REDIST_DIRECTORY
                       AND EXISTS ${RAVEN_REDIST_DIRECTORY}/vc_redist.${redist_arch}.exe AND TARGET redist_check_fixture_${redist_arch})
                        add_test(NAME native_vcredist_2022_${redist_arch} COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-redist.py
                            $<TARGET_FILE:raven> ${RAVEN_REDIST_DIRECTORY}/vc_redist.${redist_arch}.exe
                            ${CMAKE_CURRENT_BINARY_DIR}/msi-fixtures/${redist_arch}/redist-check.exe ${redist_folder}
                            ${CMAKE_CURRENT_BINARY_DIR}/vcredist-${redist_arch}-evidence)
                        set_tests_properties(native_vcredist_2022_${redist_arch} PROPERTIES TIMEOUT 1800 RESOURCE_LOCK raven_compositor
                            PASS_REGULAR_EXPRESSION "PASS: installed")
                    endif()
                endforeach()
                # The Visual C++ 2005 and 2008 redistributables (vc2005_x86.exe and vc2008_x86.exe in the same directory) in one prefix: each
                # program built against one of the runtimes loads its own from WinSxS, before and after the older package goes over the newer.
                if(TARGET raven_wayland AND RAVEN_LABWC AND RAVEN_GRIM AND RAVEN_PIL_PYTHON AND RAVEN_REDIST_DIRECTORY AND TARGET crt_check_fixture_x86
                   AND EXISTS ${RAVEN_REDIST_DIRECTORY}/vc2005_x86.exe AND EXISTS ${RAVEN_REDIST_DIRECTORY}/vc2008_x86.exe)
                    add_test(NAME native_vcredist_legacy_x86 COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-legacy-redist.py
                        $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/vcredist-legacy-evidence
                        ${RAVEN_REDIST_DIRECTORY}/vc2005_x86.exe ${CMAKE_CURRENT_BINARY_DIR}/msi-fixtures/x86/crt-vc80.exe
                        ${RAVEN_REDIST_DIRECTORY}/vc2008_x86.exe ${CMAKE_CURRENT_BINARY_DIR}/msi-fixtures/x86/crt-vc90.exe)
                    set_tests_properties(native_vcredist_legacy_x86 PROPERTIES TIMEOUT 1800 RESOURCE_LOCK raven_compositor
                        PASS_REGULAR_EXPRESSION "PASS: installed side by side")
                endif()
                # Every Visual C++ redistributable from 2005 to 2022 in both widths (scripts/native-redist-matrix.py): each alone and installed
                # again, then all together oldest first and newest first, with every program built against them running after each step.
                set(matrix_packages vc2005_x86.exe vc2005_x64.exe vc2008_x86.exe vc2008_x64.exe vc2010_x86.exe vc2010_x64.exe vc2012_x86.exe
                    vc2012_x64.exe vc2013_x86.exe vc2013_x64.exe vc_redist.x86.exe vc_redist.x64.exe)
                set(matrix_ready FALSE)
                if(TARGET raven_wayland AND RAVEN_LABWC AND RAVEN_GRIM AND RAVEN_PIL_PYTHON AND RAVEN_REDIST_DIRECTORY AND TARGET crt_check_fixture_x86
                   AND TARGET crt_check_fixture_x64 AND TARGET redist_check_fixture_x86 AND TARGET redist_check_fixture_x64)
                    set(matrix_ready TRUE)
                    foreach(package ${matrix_packages})
                        if(NOT EXISTS ${RAVEN_REDIST_DIRECTORY}/${package})
                            set(matrix_ready FALSE)
                        endif()
                    endforeach()
                endif()
                if(matrix_ready)
                    foreach(package ${matrix_packages})
                        string(REPLACE ".exe" "" package_name ${package})
                        string(REPLACE "." "_" package_name ${package_name})
                        add_test(NAME native_redist_alone_${package_name} COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-redist-matrix.py
                            $<TARGET_FILE:raven> ${RAVEN_REDIST_DIRECTORY} ${CMAKE_CURRENT_BINARY_DIR}/msi-fixtures
                            ${CMAKE_CURRENT_BINARY_DIR}/redist-matrix-evidence/${package_name} alone ${package})
                        set_tests_properties(native_redist_alone_${package_name} PROPERTIES TIMEOUT 1800 RESOURCE_LOCK raven_compositor
                            PASS_REGULAR_EXPRESSION "PASS: ")
                    endforeach()
                    foreach(order forward backward)
                        add_test(NAME native_redist_together_${order} COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-redist-matrix.py
                            $<TARGET_FILE:raven> ${RAVEN_REDIST_DIRECTORY} ${CMAKE_CURRENT_BINARY_DIR}/msi-fixtures
                            ${CMAKE_CURRENT_BINARY_DIR}/redist-matrix-evidence/together-${order} together ${order})
                        set_tests_properties(native_redist_together_${order} PROPERTIES TIMEOUT 7200 RESOURCE_LOCK raven_compositor
                            PASS_REGULAR_EXPRESSION "PASS: ")
                    endforeach()
                endif()
                # The DirectX End-User Runtimes of June 2010 (directx_Jun2010_redist.exe in the same directory), unpacked and installed as a
                # game's setup does (scripts/native-directx-redist.py); a program of each width then uses what they installed.
                if(TARGET raven_wayland AND RAVEN_LABWC AND RAVEN_GRIM AND RAVEN_PIL_PYTHON AND RAVEN_REDIST_DIRECTORY AND RAVEN_MINGW32
                   AND EXISTS ${RAVEN_REDIST_DIRECTORY}/directx_Jun2010_redist.exe)
                    set(directx_fixtures ${CMAKE_CURRENT_BINARY_DIR}/directx-fixtures)
                    add_custom_command(OUTPUT ${directx_fixtures}/directx-check64.exe ${directx_fixtures}/directx-check32.exe
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${directx_fixtures}
                        COMMAND ${RAVEN_MINGW64} -O1 -nostdlib -fno-stack-protector -fno-builtin -mno-stack-arg-probe -Wl,--entry,raven_entry
                            -o ${directx_fixtures}/directx-check64.exe ${LOADER_SOURCES}/directx_check.c -lkernel32
                        COMMAND ${RAVEN_MINGW32} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,_raven_entry
                            -o ${directx_fixtures}/directx-check32.exe ${LOADER_SOURCES}/directx_check.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/directx_check.c VERBATIM)
                    add_custom_target(directx_check_fixtures ALL DEPENDS ${directx_fixtures}/directx-check64.exe ${directx_fixtures}/directx-check32.exe)
                    add_test(NAME native_redist_directx_jun2010 COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-directx-redist.py
                        $<TARGET_FILE:raven> ${RAVEN_REDIST_DIRECTORY}/directx_Jun2010_redist.exe ${directx_fixtures}/directx-check64.exe
                        ${directx_fixtures}/directx-check32.exe ${CMAKE_CURRENT_BINARY_DIR}/directx-redist-evidence)
                    set_tests_properties(native_redist_directx_jun2010 PROPERTIES TIMEOUT 3600 RESOURCE_LOCK raven_compositor
                        PASS_REGULAR_EXPRESSION "PASS: ")
                endif()
                # OpenAL (oalinst.exe in the same directory), installed silent as games run it (scripts/native-openal-redist.py).
                if(TARGET raven_wayland AND RAVEN_LABWC AND RAVEN_GRIM AND RAVEN_PIL_PYTHON AND RAVEN_REDIST_DIRECTORY AND RAVEN_MINGW32
                   AND EXISTS ${RAVEN_REDIST_DIRECTORY}/oalinst.exe)
                    set(openal_fixtures ${CMAKE_CURRENT_BINARY_DIR}/openal-fixtures)
                    add_custom_command(OUTPUT ${openal_fixtures}/openal-check64.exe ${openal_fixtures}/openal-check32.exe
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${openal_fixtures}
                        COMMAND ${RAVEN_MINGW64} -O1 -nostdlib -fno-stack-protector -fno-builtin -mno-stack-arg-probe -Wl,--entry,raven_entry
                            -o ${openal_fixtures}/openal-check64.exe ${LOADER_SOURCES}/openal_check.c -lkernel32
                        COMMAND ${RAVEN_MINGW32} -O1 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,_raven_entry
                            -o ${openal_fixtures}/openal-check32.exe ${LOADER_SOURCES}/openal_check.c -lkernel32
                        DEPENDS ${LOADER_SOURCES}/openal_check.c VERBATIM)
                    add_custom_target(openal_check_fixtures ALL DEPENDS ${openal_fixtures}/openal-check64.exe ${openal_fixtures}/openal-check32.exe)
                    add_test(NAME native_redist_openal COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-openal-redist.py
                        $<TARGET_FILE:raven> ${RAVEN_REDIST_DIRECTORY}/oalinst.exe ${openal_fixtures}/openal-check64.exe
                        ${openal_fixtures}/openal-check32.exe ${CMAKE_CURRENT_BINARY_DIR}/openal-redist-evidence)
                    set_tests_properties(native_redist_openal PROPERTIES TIMEOUT 900 RESOURCE_LOCK raven_compositor PASS_REGULAR_EXPRESSION "PASS: ")
                endif()
                # The .NET Framework 4.8 from Microsoft's offline installer (scripts/native-dotnet.py): the message Windows shows without a
                # runtime, then the framework installed through our msiexec, a console program and a WinForms window built with Mono's mcs, and a WPF
                # window the script compiles against the WPF assemblies the framework installed. With the XNA 4.0 redistributable and the .NET 3.5
                # SP1 package given, XNA is installed and checked, and .NET 3.5 is enabled through dism.exe after Features on Demand asked for it.
                set(RAVEN_NETFX_INSTALLER "" CACHE FILEPATH "ndp48-x86-x64-allos-enu.exe as Microsoft publishes it")
                set(RAVEN_XNA_INSTALLER "" CACHE FILEPATH "xnafx40_redist.msi, the XNA Framework 4.0 redistributable, installed after the framework when given")
                set(RAVEN_NETFX35_PACKAGE "" CACHE FILEPATH "dotnetfx35.exe, the .NET Framework 3.5 SP1 full package, enabled through dism.exe when given")
                find_program(RAVEN_MCS mcs)
                if(TARGET raven_wayland AND RAVEN_LABWC AND RAVEN_GRIM AND RAVEN_WLRCTL AND RAVEN_PIL_PYTHON AND RAVEN_MCS AND RAVEN_NETFX_INSTALLER
                   AND EXISTS ${RAVEN_NETFX_INSTALLER})
                    set(dotnet_fixtures ${CMAKE_CURRENT_BINARY_DIR}/dotnet-fixtures)
                    add_custom_command(OUTPUT ${dotnet_fixtures}/hello64.exe ${dotnet_fixtures}/forms64.exe ${dotnet_fixtures}/xna64.exe ${dotnet_fixtures}/hello20.exe
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${dotnet_fixtures}
                        COMMAND ${RAVEN_MCS} -sdk:4.5 -platform:x64 -out:${dotnet_fixtures}/hello64.exe ${PROJECT_SOURCE_DIR}/testdata/dotnet/hello.cs
                        COMMAND ${RAVEN_MCS} -sdk:4.5 -platform:x64 -target:winexe -r:System.Windows.Forms.dll -r:System.Drawing.dll
                            -out:${dotnet_fixtures}/forms64.exe ${PROJECT_SOURCE_DIR}/testdata/dotnet/forms.cs
                        COMMAND ${RAVEN_MCS} -sdk:4.5 -platform:x64 -out:${dotnet_fixtures}/xna64.exe ${PROJECT_SOURCE_DIR}/testdata/dotnet/xna.cs
                        COMMAND ${RAVEN_MCS} -sdk:2 -platform:x64 -out:${dotnet_fixtures}/hello20.exe ${PROJECT_SOURCE_DIR}/testdata/dotnet/hello.cs
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/dotnet/hello.cs ${PROJECT_SOURCE_DIR}/testdata/dotnet/forms.cs
                            ${PROJECT_SOURCE_DIR}/testdata/dotnet/xna.cs VERBATIM)
                    add_custom_target(dotnet_fixtures ALL DEPENDS ${dotnet_fixtures}/hello64.exe ${dotnet_fixtures}/forms64.exe ${dotnet_fixtures}/xna64.exe
                        ${dotnet_fixtures}/hello20.exe)
                    add_test(NAME native_dotnet_framework48 COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-dotnet.py
                        $<TARGET_FILE:raven> ${RAVEN_NETFX_INSTALLER} ${dotnet_fixtures} ${CMAKE_CURRENT_BINARY_DIR}/dotnet-evidence "${RAVEN_XNA_INSTALLER}" "${RAVEN_NETFX35_PACKAGE}")
                    set_tests_properties(native_dotnet_framework48 PROPERTIES TIMEOUT 7200 RESOURCE_LOCK raven_compositor PASS_REGULAR_EXPRESSION "PASS: ")
                    # The same installer run as bootstrappers run it, through its own Setup.exe, then a console program on what it installed.
                    add_test(NAME native_dotnet_setup48 COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-dotnet-setup.py
                        $<TARGET_FILE:raven> ${RAVEN_NETFX_INSTALLER} ${dotnet_fixtures} ${CMAKE_CURRENT_BINARY_DIR}/dotnet-setup-evidence)
                    set_tests_properties(native_dotnet_setup48 PROPERTIES TIMEOUT 3000 PASS_REGULAR_EXPRESSION "PASS: ")
                endif()
                # VLC 3.0.21 from the installer VideoLAN publishes, checked against its SHA-256 (scripts/native-vlc.py): installed silent in a
                # fresh prefix, then a video opened from its Open dialog, played, paused, seeked, made quieter, shown fullscreen and back.
                set(RAVEN_VLC_INSTALLER "" CACHE FILEPATH "vlc-3.0.21-win64.exe as VideoLAN publishes it")
                if(TARGET raven_wayland AND RAVEN_LABWC AND RAVEN_GRIM AND RAVEN_WLRCTL AND RAVEN_WTYPE AND RAVEN_PIL_PYTHON AND RAVEN_VLC_INSTALLER
                   AND EXISTS ${RAVEN_VLC_INSTALLER})
                    add_test(NAME native_vlc_workflow COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-vlc.py
                        $<TARGET_FILE:raven> ${RAVEN_VLC_INSTALLER} ${CMAKE_CURRENT_BINARY_DIR}/vlc-evidence)
                    set_tests_properties(native_vlc_workflow PROPERTIES TIMEOUT 1200 RESOURCE_LOCK raven_compositor PASS_REGULAR_EXPRESSION "PASS: ")
                endif()
                # 7-Zip 24.09 from the EXE and the MSI Igor Pavlov publishes, checked against their SHA-256 (scripts/native-7zip.py): each
                # installed in a fresh prefix, then archives made and extracted with a password from the file manager, and .7z files given
                # to it from its Options and opened through the shell.
                set(RAVEN_7ZIP_INSTALLER "" CACHE FILEPATH "7z2409-x64.exe as 7-zip.org publishes it")
                set(RAVEN_7ZIP_PACKAGE "" CACHE FILEPATH "7z2409-x64.msi as 7-zip.org publishes it")
                if(TARGET raven_wayland AND RAVEN_LABWC AND RAVEN_GRIM AND RAVEN_WLRCTL AND RAVEN_WTYPE AND RAVEN_PIL_PYTHON AND RAVEN_7ZIP_INSTALLER
                   AND EXISTS "${RAVEN_7ZIP_INSTALLER}" AND RAVEN_7ZIP_PACKAGE AND EXISTS "${RAVEN_7ZIP_PACKAGE}")
                    add_test(NAME native_7zip_workflow COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-7zip.py
                        $<TARGET_FILE:raven> ${RAVEN_7ZIP_INSTALLER} ${RAVEN_7ZIP_PACKAGE} ${CMAKE_CURRENT_BINARY_DIR}/7zip-evidence)
                    set_tests_properties(native_7zip_workflow PROPERTIES TIMEOUT 1200 RESOURCE_LOCK raven_compositor PASS_REGULAR_EXPRESSION "PASS: ")
                endif()
                # KeePass 2.57 as keepass.info publishes it, on the .NET Framework 4.8 from its own offline installer (scripts/native-keepass.py):
                # a database made with a master password, an entry added and edited, its password copied, saved, closed and opened again.
                set(RAVEN_KEEPASS_SETUP "" CACHE FILEPATH "KeePass-2.57-Setup.exe as keepass.info publishes it")
                if(TARGET raven_wayland AND RAVEN_LABWC AND RAVEN_GRIM AND RAVEN_WLRCTL AND RAVEN_WTYPE AND RAVEN_WLPASTE AND RAVEN_PIL_PYTHON
                   AND RAVEN_NETFX_INSTALLER AND EXISTS "${RAVEN_NETFX_INSTALLER}" AND RAVEN_KEEPASS_SETUP AND EXISTS "${RAVEN_KEEPASS_SETUP}")
                    add_test(NAME native_keepass_workflow COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-keepass.py
                        $<TARGET_FILE:raven> ${RAVEN_NETFX_INSTALLER} ${RAVEN_KEEPASS_SETUP} ${CMAKE_CURRENT_BINARY_DIR}/keepass-evidence)
                    set_tests_properties(native_keepass_workflow PROPERTIES TIMEOUT 3600 RESOURCE_LOCK raven_compositor PASS_REGULAR_EXPRESSION "PASS: ")
                endif()
                # paint.net 5.2 as dotPDN publishes it (scripts/native-paintnet.py): installed by its own installer, a stroke drawn with the
                # brush while the mouse is held down along it, saved as PNG, and the pixels of the file read back.
                set(RAVEN_PAINTNET_INSTALLER "" CACHE FILEPATH "paint.net.5.2.install.x64.zip as dotPDN publishes it")
                if(TARGET raven_wayland AND TARGET raven_virtual_pointer AND RAVEN_LABWC AND RAVEN_GRIM AND RAVEN_WLRCTL AND RAVEN_WTYPE
                   AND RAVEN_PIL_PYTHON AND RAVEN_DXVK_PE64_DIR AND EXISTS "${RAVEN_DXVK_PE64_DIR}/d3d11.dll"
                   AND RAVEN_PAINTNET_INSTALLER AND EXISTS "${RAVEN_PAINTNET_INSTALLER}")
                    add_test(NAME native_paintnet_workflow COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-paintnet.py
                        $<TARGET_FILE:raven> ${RAVEN_PAINTNET_INSTALLER} $<TARGET_FILE:raven_virtual_pointer> ${RAVEN_DXVK_PE64_DIR}
                        ${CMAKE_CURRENT_BINARY_DIR}/paintnet-evidence)
                    set_tests_properties(native_paintnet_workflow PROPERTIES TIMEOUT 3600 RESOURCE_LOCK raven_compositor
                        PASS_REGULAR_EXPRESSION "PASS: ")
                endif()
                # Mp3tag 3.36.1 for x64 as mp3tag.de publishes it (scripts/native-mp3tag.py): a folder of MP3 files opened, one title, the
                # artist and album of all three and a cover changed and saved, and the files on the host read back.
                set(RAVEN_MP3TAG_SETUP "" CACHE FILEPATH "mp3tag-v3.36.1-x64-setup.exe as mp3tag.de publishes it")
                if(TARGET raven_wayland AND RAVEN_LABWC AND RAVEN_GRIM AND RAVEN_WLRCTL AND RAVEN_WTYPE AND RAVEN_PIL_PYTHON
                   AND RAVEN_MP3TAG_SETUP AND EXISTS "${RAVEN_MP3TAG_SETUP}")
                    add_test(NAME native_mp3tag_workflow COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-mp3tag.py
                        $<TARGET_FILE:raven> ${RAVEN_MP3TAG_SETUP} ${CMAKE_CURRENT_BINARY_DIR}/mp3tag-evidence)
                    set_tests_properties(native_mp3tag_workflow PROPERTIES TIMEOUT 1200 RESOURCE_LOCK raven_compositor PASS_REGULAR_EXPRESSION "PASS: ")
                endif()
                # A self-contained .NET 8 program, published with the .NET SDK given: the runtime loads its libraries of managed code alone,
                # built for any CPU, and a managed exception and a runtime one are thrown and caught.
                set(RAVEN_DOTNET_SDK "" CACHE FILEPATH "the dotnet command of a .NET 8 SDK, which publishes testdata/dotnet/exceptions for win-x64")
                if(RAVEN_DOTNET_SDK AND EXISTS ${RAVEN_DOTNET_SDK})
                    set(dotnet8_fixture ${CMAKE_CURRENT_BINARY_DIR}/dotnet8-exceptions)
                    add_custom_command(OUTPUT ${dotnet8_fixture}/exceptions.exe
                        COMMAND ${CMAKE_COMMAND} -E env DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1 DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1
                            ${RAVEN_DOTNET_SDK} publish ${PROJECT_SOURCE_DIR}/testdata/dotnet/exceptions/exceptions.csproj -c Release
                            -o ${dotnet8_fixture} -p:BaseIntermediateOutputPath=${dotnet8_fixture}-obj/ -p:BaseOutputPath=${dotnet8_fixture}-bin/
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/dotnet/exceptions/exceptions.csproj ${PROJECT_SOURCE_DIR}/testdata/dotnet/exceptions/Program.cs
                        VERBATIM)
                    add_custom_target(dotnet8_fixture ALL DEPENDS ${dotnet8_fixture}/exceptions.exe)
                    add_test(NAME native_dotnet8_exceptions COMMAND raven --run-process --execution=native --timeout-ms=60000 --stdio=inherit
                        ${dotnet8_fixture}/exceptions.exe)
                    set_tests_properties(native_dotnet8_exceptions PROPERTIES TIMEOUT 90
                        PASS_REGULAR_EXPRESSION "start 8\\.[^\n]* 64-bit\ncaught boom\ncaught index\ndone")
                endif()
                add_test(NAME native_x86_process COMMAND ${Python3_EXECUTABLE}
                    ${PROJECT_SOURCE_DIR}/scripts/native-x86-process.py $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/x86-client.exe)
                set_tests_properties(native_x86_process PROPERTIES TIMEOUT 30)
                set(X86_TESTS native_x86_process native_x86_kernel_cli native_x86_resource_cli)
                foreach(CLIENT ${X86_DESKTOP_CLIENTS})
                    list(APPEND X86_TESTS native_x86_desktop_${CLIENT})
                endforeach()
                # PE32 processes always open a prefix; keep tests out of the user's home directory.
                foreach(NAME ${X86_TESTS})
                    if(TEST ${NAME})
                        set_property(TEST ${NAME} APPEND PROPERTY ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/x86-prefix)
                    endif()
                endforeach()
            endif()
            foreach(STATUS 0 73 256)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/return-${STATUS}.exe
                    COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -DRAVEN_RETURN_STATUS=${STATUS}
                        -Wl,--entry,raven_entry,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/return-${STATUS}.exe ${LOADER_SOURCES}/return_client.c
                    DEPENDS ${LOADER_SOURCES}/return_client.c VERBATIM)
            endforeach()
            add_custom_target(return_fixtures ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/return-0.exe
                ${CMAKE_CURRENT_BINARY_DIR}/return-73.exe ${CMAKE_CURRENT_BINARY_DIR}/return-256.exe)
            add_test(NAME native_process_return_status COMMAND ${Python3_EXECUTABLE}
                ${PROJECT_SOURCE_DIR}/scripts/native-process-status.py $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR})
            set_tests_properties(native_process_return_status PROPERTIES TIMEOUT 30)
            add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/wsprintf.exe
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--no-insert-timestamp
                    -o ${CMAKE_CURRENT_BINARY_DIR}/wsprintf.exe ${LOADER_SOURCES}/wsprintf_client.c -luser32 -lshlwapi -lkernel32 -lgcc
                DEPENDS ${LOADER_SOURCES}/wsprintf_client.c VERBATIM)
            add_custom_target(wsprintf_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/wsprintf.exe)
            add_test(NAME native_wsprintf COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/wsprintf.exe)
            set_tests_properties(native_wsprintf PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/wsprintf-prefix)
            # With the components, the formatting runs in the guest: user32's in raven-user32.dll, shlwapi's in raven-shell.dll.
            if(RAVEN_CONTROLS_COMPONENT_DIR)
                add_test(NAME native_wsprintf_guest_x64 COMMAND raven --run-process --execution=native --stdio=inherit ${CMAKE_CURRENT_BINARY_DIR}/wsprintf.exe -- guest)
                set_tests_properties(native_wsprintf_guest_x64 PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "wsprintf checks passed"
                    ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/wsprintf-prefix)
            endif()
            if(RAVEN_MINGW32 AND RAVEN_CONTROLS32_COMPONENT_DIR)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/wsprintf32.exe
                    COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector
                        -Wl,--entry,_raven_entry,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/wsprintf32.exe ${LOADER_SOURCES}/wsprintf_client.c -luser32 -lshlwapi -lkernel32 -lgcc
                    DEPENDS ${LOADER_SOURCES}/wsprintf_client.c VERBATIM)
                add_custom_target(wsprintf_fixture32 ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/wsprintf32.exe)
                add_test(NAME native_wsprintf_guest_x32 COMMAND raven --run-process --execution=native --stdio=inherit ${CMAKE_CURRENT_BINARY_DIR}/wsprintf32.exe -- guest)
                set_tests_properties(native_wsprintf_guest_x32 PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "wsprintf checks passed"
                    ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/wsprintf-prefix32)
            endif()
            add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/display.exe
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--no-insert-timestamp
                    -o ${CMAKE_CURRENT_BINARY_DIR}/display.exe ${LOADER_SOURCES}/display_client.c -luser32 -lkernel32
                DEPENDS ${LOADER_SOURCES}/display_client.c VERBATIM)
            add_custom_target(display_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/display.exe)
            add_test(NAME native_display_enumeration COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/display.exe)
            set_tests_properties(native_display_enumeration PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/display-prefix)
            add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/clipboard.exe
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--no-insert-timestamp
                    -o ${CMAKE_CURRENT_BINARY_DIR}/clipboard.exe ${LOADER_SOURCES}/clipboard_client.c -lole32 -luser32 -lkernel32
                DEPENDS ${LOADER_SOURCES}/clipboard_client.c VERBATIM)
            add_custom_target(clipboard_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/clipboard.exe)
            add_test(NAME native_clipboard_formats COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/clipboard.exe)
            set_tests_properties(native_clipboard_formats PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/clipboard-prefix)
            add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/legacy_file.exe
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--no-insert-timestamp
                    -o ${CMAKE_CURRENT_BINARY_DIR}/legacy_file.exe ${LOADER_SOURCES}/legacy_file_client.c -lkernel32
                DEPENDS ${LOADER_SOURCES}/legacy_file_client.c VERBATIM)
            add_custom_target(legacy_file_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/legacy_file.exe)
            add_test(NAME native_legacy_file_api COMMAND raven --run-process --execution=native ${CMAKE_CURRENT_BINARY_DIR}/legacy_file.exe)
            set_tests_properties(native_legacy_file_api PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/legacy-file-prefix)
            add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/open_handles.exe
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--no-insert-timestamp
                    -o ${CMAKE_CURRENT_BINARY_DIR}/open_handles.exe ${LOADER_SOURCES}/open_handles_client.c -lkernel32
                DEPENDS ${LOADER_SOURCES}/open_handles_client.c VERBATIM)
            add_custom_target(open_handles_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/open_handles.exe)
            # A session can start programs with a low soft limit on open files; a program keeps as many open as Windows lets it.
            add_test(NAME native_open_handles COMMAND sh -c "ulimit -Sn 256 && exec \"$0\" --run-process --execution=native \"$1\""
                $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/open_handles.exe)
            set_tests_properties(native_open_handles PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/open-handles-prefix)
            set(RAVEN_OPENGL_PE64_DIR "" CACHE PATH "Directory holding Mesa opengl32.dll and its dependencies for 64-bit programs")
            if(HOST_OPENGL_FOUND AND (TARGET raven_wayland OR RAVEN_X11_TESTS))
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/opengl-host.exe
                    COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-builtin -fno-stack-protector
                        -Wl,--entry,raven_entry,--image-base,0x1f4000000,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/opengl-host.exe ${PROJECT_SOURCE_DIR}/testdata/native_cpu/opengl_host_client.c
                        -lopengl32 -lglu32 -lgdi32 -luser32 -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_cpu/opengl_host_client.c VERBATIM)
                add_custom_target(opengl_host_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/opengl-host.exe)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/opengl-hidden-start.exe
                    COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-builtin -fno-stack-protector
                        -Wl,--entry,raven_entry,--image-base,0x1fb000000,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/opengl-hidden-start.exe ${PROJECT_SOURCE_DIR}/testdata/native_cpu/opengl_hidden_start_client.c
                        -lopengl32 -lgdi32 -luser32 -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_cpu/opengl_hidden_start_client.c VERBATIM)
                add_custom_target(opengl_hidden_start_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/opengl-hidden-start.exe)
                if(RAVEN_X11_TESTS)
                    foreach(mode opengl opengl-maximized)
                        add_test(NAME native_x11_${mode} COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-x11.py
                            $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/opengl-host.exe ${mode} ${CMAKE_CURRENT_BINARY_DIR}/x11-${mode})
                        set_tests_properties(native_x11_${mode} PROPERTIES TIMEOUT 60)
                    endforeach()
                endif()
                if(TARGET raven_wayland AND RAVEN_PIL_PYTHON AND RAVEN_LABWC AND RAVEN_GRIM)
                    foreach(mode default parallel parallel_sync parallel_graphics queued)
                        add_test(NAME native_opengl_host_${mode} COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-opengl.py
                            $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/opengl-host.exe native
                            ${CMAKE_CURRENT_BINARY_DIR}/opengl-host-${mode})
                        set_tests_properties(native_opengl_host_${mode} PROPERTIES TIMEOUT 60)
                    endforeach()
                    foreach(elements queued forged offset count)
                        if(elements STREQUAL "queued")
                            set(element_option queued-elements)
                        elseif(elements STREQUAL "forged")
                            set(element_option forged-elements)
                        else()
                            set(element_option bad-element-${elements})
                        endif()
                        add_test(NAME native_opengl_elements_${elements} COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-opengl.py
                            $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/opengl-host.exe native
                            ${CMAKE_CURRENT_BINARY_DIR}/opengl-elements-${elements} ${element_option})
                        set_tests_properties(native_opengl_elements_${elements} PROPERTIES TIMEOUT 60
                            ENVIRONMENT "RAVEN_PARALLEL=1;RAVEN_QUEUED_GRAPHICS=1;RAVEN_QUEUED_OPENGL=1;RAVEN_PROFILE=1")
                    endforeach()
                    set_tests_properties(native_opengl_host_parallel PROPERTIES ENVIRONMENT RAVEN_PARALLEL=1)
                    set_tests_properties(native_opengl_host_parallel_sync PROPERTIES ENVIRONMENT "RAVEN_PARALLEL=1;RAVEN_SYNC_INDEXED_GL=1")
                    set_tests_properties(native_opengl_host_parallel_graphics PROPERTIES ENVIRONMENT "RAVEN_PARALLEL=1;RAVEN_QUEUED_GRAPHICS=1;RAVEN_PROFILE=1")
                    set_tests_properties(native_opengl_host_queued PROPERTIES ENVIRONMENT "RAVEN_PARALLEL=1;RAVEN_QUEUED_GRAPHICS=1;RAVEN_QUEUED_OPENGL=1;RAVEN_PROFILE=1")
                    add_test(NAME native_opengl_host_maximized COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-opengl.py
                        $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/opengl-host.exe native
                        ${CMAKE_CURRENT_BINARY_DIR}/opengl-host-maximized maximize)
                    set_tests_properties(native_opengl_host_maximized PROPERTIES TIMEOUT 60 ENVIRONMENT RAVEN_PARALLEL=1)
                    # A context made current and swapped before its window is shown, then the window shown and maximized: its frames reach
                    # the screen (opengl_hidden_start_client.c).
                    add_test(NAME native_opengl_hidden_start COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-opengl.py
                        $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/opengl-hidden-start.exe native
                        ${CMAKE_CURRENT_BINARY_DIR}/opengl-hidden-start covers)
                    set_tests_properties(native_opengl_hidden_start PROPERTIES TIMEOUT 60)
                    foreach(array color texture delete attribute vao context)
                        add_test(NAME native_opengl_array_${array} COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-opengl.py
                            $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/opengl-host.exe native
                            ${CMAKE_CURRENT_BINARY_DIR}/opengl-array-${array} array-${array})
                        set_tests_properties(native_opengl_array_${array} PROPERTIES TIMEOUT 60 ENVIRONMENT RAVEN_PARALLEL=1)
                    endforeach()
                endif()
            endif()
            set(RAVEN_WAYLAND_SCREEN_TESTS OFF)
            if(TARGET raven_wayland AND RAVEN_PIL_PYTHON AND RAVEN_LABWC AND RAVEN_GRIM AND RAVEN_WLR_RANDR)
                set(RAVEN_WAYLAND_SCREEN_TESTS ON)
            endif()
            if(RAVEN_WAYLAND_SCREEN_TESTS OR RAVEN_X11_TESTS)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/screen-metrics.exe
                    COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-builtin -fno-stack-protector
                        -Wl,--entry,raven_entry,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/screen-metrics.exe ${LOADER_SOURCES}/screen_metrics_client.c
                        -ldwmapi -lgdi32 -luser32 -lkernel32
                    DEPENDS ${LOADER_SOURCES}/screen_metrics_client.c VERBATIM)
                add_custom_target(screen_metrics_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/screen-metrics.exe)
                if(RAVEN_MINGW32)
                    add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/screen-metrics32.exe
                        COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-builtin -fno-stack-protector
                            -Wl,--entry,_raven_entry,--no-insert-timestamp
                            -o ${CMAKE_CURRENT_BINARY_DIR}/screen-metrics32.exe ${LOADER_SOURCES}/screen_metrics_client.c
                            -ldwmapi -lgdi32 -luser32 -lkernel32
                        DEPENDS ${LOADER_SOURCES}/screen_metrics_client.c VERBATIM)
                    add_custom_target(screen_metrics32_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/screen-metrics32.exe)
                endif()
                if(RAVEN_X11_TESTS)
                    add_test(NAME native_x11_metrics COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-x11.py
                        $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/screen-metrics.exe metrics ${CMAKE_CURRENT_BINARY_DIR}/x11-metrics)
                    set_tests_properties(native_x11_metrics PROPERTIES TIMEOUT 60)
                    if(RAVEN_MINGW32)
                        add_test(NAME native_x11_metrics_x32 COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-x11.py
                            $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/screen-metrics32.exe metrics ${CMAKE_CURRENT_BINARY_DIR}/x11-metrics-x32)
                        set_tests_properties(native_x11_metrics_x32 PROPERTIES TIMEOUT 60 ENVIRONMENT RAVEN_PARALLEL=1)
                    endif()
                    # Two monitors side by side, the primary one not at the root's origin: the program sees the primary monitor as the
                    # screen, as on Windows, not the root that spans both.
                    add_executable(x11_monitors_tool desktop/x11_monitors_tool.cpp)
                    target_link_libraries(x11_monitors_tool PRIVATE PkgConfig::XCB_CLIENT)
                    add_test(NAME native_x11_primary_monitor COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-x11.py
                        $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/screen-metrics.exe monitors ${CMAKE_CURRENT_BINARY_DIR}/x11-monitors
                        $<TARGET_FILE:x11_monitors_tool>)
                    set_tests_properties(native_x11_primary_monitor PROPERTIES TIMEOUT 60)
                    # A window shown inside a window of another program, as a plugin's editor shows in its host's (RavenEmbedWindow).
                    if(RAVEN_DLLTOOL)
                        set(EMBED_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/embed-fixtures)
                        add_custom_command(OUTPUT ${EMBED_FIXTURES}/embed.exe
                            COMMAND ${CMAKE_COMMAND} -E make_directory ${EMBED_FIXTURES}
                            COMMAND ${RAVEN_DLLTOOL} -d ${PROJECT_SOURCE_DIR}/native/guest/raven-vsthost/ravenhost64.def -l ${EMBED_FIXTURES}/ravenhost.a
                            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-builtin -fno-stack-protector -Wl,--entry,raven_entry
                                -o ${EMBED_FIXTURES}/embed.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/embed_client.c ${EMBED_FIXTURES}/ravenhost.a
                                -lgdi32 -luser32 -lkernel32
                            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/embed_client.c ${PROJECT_SOURCE_DIR}/native/guest/raven-vsthost/ravenhost64.def
                            VERBATIM)
                        add_custom_target(embed_pe_fixture ALL DEPENDS ${EMBED_FIXTURES}/embed.exe)
                        add_executable(x11_embed_test desktop/x11_embed_test.cpp)
                        target_link_libraries(x11_embed_test PRIVATE PkgConfig::XCB_CLIENT)
                        add_test(NAME native_x11_embed COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-x11-run.py
                            ${CMAKE_CURRENT_BINARY_DIR}/x11-embed $<TARGET_FILE:x11_embed_test> $<TARGET_FILE:raven> ${EMBED_FIXTURES}/embed.exe)
                        set_tests_properties(native_x11_embed PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "embedded: child 200x100 at 0,0, pixel ff0000")
                    endif()
                endif()
            endif()
            if(RAVEN_WAYLAND_SCREEN_TESTS)
                # A layered popup drawn only through UpdateLayeredWindow, with alpha per pixel, as WPF draws its popups and message boxes.
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/layered-window.exe
                    COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-builtin -fno-stack-protector
                        -Wl,--entry,raven_entry,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/layered-window.exe ${LOADER_SOURCES}/layered_window_client.c
                        -ldwmapi -lgdi32 -luser32 -lkernel32
                    DEPENDS ${LOADER_SOURCES}/layered_window_client.c VERBATIM)
                add_custom_target(layered_window_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/layered-window.exe)
                foreach(mode shown hidden blur)
                    add_test(NAME native_layered_window_${mode} COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-layered-window.py
                        $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/layered-window.exe ${CMAKE_CURRENT_BINARY_DIR}/layered-window-${mode} ${mode})
                    set_tests_properties(native_layered_window_${mode} PROPERTIES TIMEOUT 45)
                endforeach()
                foreach(mode normal scaled rotated resize dark frames colored)
                    add_test(NAME native_screen_metrics_${mode} COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-screen-metrics.py
                        $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/screen-metrics.exe ${mode}
                        ${CMAKE_CURRENT_BINARY_DIR}/screen-metrics-${mode})
                    set_tests_properties(native_screen_metrics_${mode} PROPERTIES TIMEOUT 45)
                endforeach()
                add_test(NAME native_screen_metrics_parallel COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-screen-metrics.py
                    $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/screen-metrics.exe normal
                    ${CMAKE_CURRENT_BINARY_DIR}/screen-metrics-parallel)
                set_tests_properties(native_screen_metrics_parallel PROPERTIES TIMEOUT 45 ENVIRONMENT RAVEN_PARALLEL=1)
                if(RAVEN_MINGW32)
                    foreach(mode normal resize frames)
                        add_test(NAME native_screen_metrics_x32_${mode} COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-screen-metrics.py
                            $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/screen-metrics32.exe ${mode}
                            ${CMAKE_CURRENT_BINARY_DIR}/screen-metrics-x32-${mode})
                        set_tests_properties(native_screen_metrics_x32_${mode} PROPERTIES TIMEOUT 45 ENVIRONMENT RAVEN_PARALLEL=1)
                    endforeach()
                endif()
            endif()
            if(RAVEN_OPENGL_PE64_DIR AND TARGET vulkan_bridge_test AND TARGET raven_wayland)
                add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/opengl.exe
                    COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -Wl,--entry,raven_entry,--no-insert-timestamp
                        -o ${CMAKE_CURRENT_BINARY_DIR}/opengl.exe ${PROJECT_SOURCE_DIR}/testdata/native_cpu/opengl_client.c
                        -lopengl32 -lgdi32 -luser32 -lkernel32
                    DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_cpu/opengl_client.c VERBATIM)
                add_custom_target(opengl_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/opengl.exe)
                if(RAVEN_PIL_PYTHON AND RAVEN_LABWC AND RAVEN_GRIM)
                    add_test(NAME native_opengl_present COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-opengl.py
                        $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/opengl.exe ${RAVEN_OPENGL_PE64_DIR}
                        ${CMAKE_CURRENT_BINARY_DIR}/opengl-present)
                    set_tests_properties(native_opengl_present PROPERTIES TIMEOUT 60)
                endif()
            endif()
            # The DXVK 64-bit DLLs are provisioned outside the tree (scripts/provision-graphics.py); the test needs a Vulkan driver too.
            set(RAVEN_DXVK_PE64_DIR "" CACHE PATH "Directory holding DXVK d3d11.dll, dxgi.dll and d3d10core.dll for 64-bit programs")
            if(RAVEN_DXVK_PE64_DIR AND EXISTS ${RAVEN_DXVK_PE64_DIR}/d3d11.dll AND TARGET vulkan_bridge_test)
                set(RAVEN_VULKAN_ICD "")
                if(RAVEN_LAVAPIPE_ICD)
                    set(RAVEN_VULKAN_ICD VK_DRIVER_FILES=${RAVEN_LAVAPIPE_ICD})
                endif()
                add_test(NAME native_d3d11_triangle COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11.py
                    $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d11/triangle.exe ${RAVEN_DXVK_PE64_DIR}
                    ${CMAKE_CURRENT_BINARY_DIR}/d3d11-triangle)
                # The software driver's worker threads hold allocations at exit; leak checking still covers everything else.
                set(RAVEN_LSAN LSAN_OPTIONS=suppressions=${PROJECT_SOURCE_DIR}/testdata/lsan.supp)
                set_tests_properties(native_d3d11_triangle PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                # An app of the Windows Runtime presents a Direct3D 11 frame through a swap chain made for its core window.
                if(RAVEN_LABWC AND TARGET twinapi_component)
                    set(core_window_swap_chain_client ${CMAKE_CURRENT_BINARY_DIR}/core-window-swap-chain.exe)
                    add_custom_command(OUTPUT ${core_window_swap_chain_client}
                        COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector -DSWAP_CHAIN -Wl,--entry,raven_entry,--no-insert-timestamp
                            -o ${core_window_swap_chain_client} ${PROJECT_SOURCE_DIR}/testdata/native_loader/core_window_client.c
                            -lruntimeobject -luser32 -lkernel32 -lgcc
                        DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/core_window_client.c VERBATIM)
                    add_custom_target(core_window_swap_chain_fixture ALL DEPENDS ${core_window_swap_chain_client} twinapi_component)
                    add_test(NAME native_core_window_swap_chain COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-wayland-run.py
                        $<TARGET_FILE:raven> ${core_window_swap_chain_client} ${RAVEN_DXVK_PE64_DIR} ${CMAKE_CURRENT_BINARY_DIR}/core-window-swap-chain)
                    set_tests_properties(native_core_window_swap_chain PROPERTIES TIMEOUT 180 RESOURCE_LOCK raven_compositor
                        PASS_REGULAR_EXPRESSION "Native entry returned 0 " ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                endif()
                add_test(NAME native_d3d11_deferred COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11.py
                    $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d11/deferred.exe ${RAVEN_DXVK_PE64_DIR}
                    ${CMAKE_CURRENT_BINARY_DIR}/d3d11-deferred)
                set_tests_properties(native_d3d11_deferred PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                add_test(NAME native_d3d11_geometry COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11-geometry.py
                    $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d11/geometry.exe ${RAVEN_DXVK_PE64_DIR}
                    ${CMAKE_CURRENT_BINARY_DIR}/d3d11-geometry)
                set_tests_properties(native_d3d11_geometry PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                if(EXISTS /dev/dri/renderD128)
                    add_test(NAME native_d3d11_geometry_gpu COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11-geometry.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d11/geometry.exe ${RAVEN_DXVK_PE64_DIR}
                        ${CMAKE_CURRENT_BINARY_DIR}/d3d11-geometry-gpu gpu)
                    set_tests_properties(native_d3d11_geometry_gpu PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_LSAN}")
                endif()
                add_test(NAME native_d3d11_tessellation COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11-tessellation.py
                    $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d11/tessellation.exe ${RAVEN_DXVK_PE64_DIR}
                    ${CMAKE_CURRENT_BINARY_DIR}/d3d11-tessellation)
                set_tests_properties(native_d3d11_tessellation PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                if(EXISTS /dev/dri/renderD128)
                    add_test(NAME native_d3d11_tessellation_gpu COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11-tessellation.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d11/tessellation.exe ${RAVEN_DXVK_PE64_DIR}
                        ${CMAKE_CURRENT_BINARY_DIR}/d3d11-tessellation-gpu gpu)
                    set_tests_properties(native_d3d11_tessellation_gpu PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_LSAN}")
                endif()
                # Direct3D 12 through vkd3d-proton: device creation only (dependency path); needs its own DLL directory.
                set(RAVEN_VKD3D_PE64_DIR "" CACHE PATH "Directory holding vkd3d-proton d3d12.dll and d3d12core.dll for 64-bit programs")
                if(RAVEN_VKD3D_PE64_DIR AND EXISTS ${RAVEN_VKD3D_PE64_DIR}/d3d12core.dll)
                    add_test(NAME native_d3d12_device COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/device.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                        ${CMAKE_CURRENT_BINARY_DIR}/d3d12-device)
                    set_tests_properties(native_d3d12_device PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                    add_test(NAME native_d3d12_fences COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-fences.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/fences.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                        ${CMAKE_CURRENT_BINARY_DIR}/d3d12-fences)
                    set_tests_properties(native_d3d12_fences PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                    add_test(NAME native_d3d12_clear COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-clear.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/clear.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                        ${CMAKE_CURRENT_BINARY_DIR}/d3d12-clear)
                    set_tests_properties(native_d3d12_clear PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                    add_test(NAME native_d3d12_draw COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-draw.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/draw.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                        ${CMAKE_CURRENT_BINARY_DIR}/d3d12-draw)
                    set_tests_properties(native_d3d12_draw PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                    add_test(NAME native_d3d12_bundle COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-bundle.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/bundle.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                        ${CMAKE_CURRENT_BINARY_DIR}/d3d12-bundle)
                    set_tests_properties(native_d3d12_bundle PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                    if(EXISTS /dev/dri/renderD128)
                        add_test(NAME native_d3d12_bundle_gpu COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-bundle.py
                            $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/bundle.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                            ${CMAKE_CURRENT_BINARY_DIR}/d3d12-bundle-gpu gpu)
                        set_tests_properties(native_d3d12_bundle_gpu PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_LSAN}")
                    endif()
                    add_test(NAME native_d3d12_geometry COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-stages.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/geometry12.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                        ${CMAKE_CURRENT_BINARY_DIR}/d3d12-geometry)
                    set_tests_properties(native_d3d12_geometry PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                    if(EXISTS /dev/dri/renderD128)
                        add_test(NAME native_d3d12_geometry_gpu COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-stages.py
                            $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/geometry12.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                            ${CMAKE_CURRENT_BINARY_DIR}/d3d12-geometry-gpu gpu)
                        set_tests_properties(native_d3d12_geometry_gpu PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_LSAN}")
                    endif()
                    add_test(NAME native_d3d12_tessellation COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-stages.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/tessellation12.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                        ${CMAKE_CURRENT_BINARY_DIR}/d3d12-tessellation)
                    set_tests_properties(native_d3d12_tessellation PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                    if(EXISTS /dev/dri/renderD128)
                        add_test(NAME native_d3d12_tessellation_gpu COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-stages.py
                            $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/tessellation12.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                            ${CMAKE_CURRENT_BINARY_DIR}/d3d12-tessellation-gpu gpu)
                        set_tests_properties(native_d3d12_tessellation_gpu PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_LSAN}")
                    endif()
                    # Ray tracing runs on the software driver only (the development machine's GPU offers none); no ray tracing there skips the test.
                    add_test(NAME native_d3d12_raytrace COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-raytrace.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/raytrace.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                        ${CMAKE_CURRENT_BINARY_DIR}/d3d12-raytrace)
                    set_tests_properties(native_d3d12_raytrace PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                    add_test(NAME native_d3d12_rayquery COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-raytrace.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/rayquery.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                        ${CMAKE_CURRENT_BINARY_DIR}/d3d12-rayquery)
                    set_tests_properties(native_d3d12_rayquery PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                    add_test(NAME native_d3d12_rtanyhit COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-raytrace.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/rtanyhit.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                        ${CMAKE_CURRENT_BINARY_DIR}/d3d12-rtanyhit)
                    set_tests_properties(native_d3d12_rtanyhit PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                    add_test(NAME native_d3d12_rtprocedural COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-raytrace.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/rtprocedural.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                        ${CMAKE_CURRENT_BINARY_DIR}/d3d12-rtprocedural)
                    set_tests_properties(native_d3d12_rtprocedural PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                    add_test(NAME native_d3d12_rtscene COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-raytrace.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/rtscene.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                        ${CMAKE_CURRENT_BINARY_DIR}/d3d12-rtscene)
                    set_tests_properties(native_d3d12_rtscene PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                    add_test(NAME native_d3d12_wave COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-wave.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/wave.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                        ${CMAKE_CURRENT_BINARY_DIR}/d3d12-wave)
                    set_tests_properties(native_d3d12_wave PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                    if(EXISTS /dev/dri/renderD128)
                        add_test(NAME native_d3d12_wave_gpu COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-wave.py
                            $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/wave.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                            ${CMAKE_CURRENT_BINARY_DIR}/d3d12-wave-gpu gpu)
                        set_tests_properties(native_d3d12_wave_gpu PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77 ENVIRONMENT "${RAVEN_LSAN}")
                    endif()
                    add_test(NAME native_d3d12_textured COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-textured.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/textured.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                        ${CMAKE_CURRENT_BINARY_DIR}/d3d12-textured)
                    set_tests_properties(native_d3d12_textured PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                    if(EXISTS /dev/dri/renderD128)
                        add_test(NAME native_d3d12_textured_gpu COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-textured.py
                            $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/textured.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                            ${CMAKE_CURRENT_BINARY_DIR}/d3d12-textured-gpu gpu)
                        set_tests_properties(native_d3d12_textured_gpu PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_LSAN}")
                    endif()
                    add_test(NAME native_d3d12_features COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-features.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/features.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                        ${CMAKE_CURRENT_BINARY_DIR}/d3d12-features)
                    set_tests_properties(native_d3d12_features PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                    if(EXISTS /dev/dri/renderD128)
                        add_test(NAME native_d3d12_features_gpu COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-features.py
                            $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/features.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                            ${CMAKE_CURRENT_BINARY_DIR}/d3d12-features-gpu gpu)
                        set_tests_properties(native_d3d12_features_gpu PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_LSAN}")
                    endif()
                    add_test(NAME native_d3d12_compute COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-compute.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/compute.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                        ${CMAKE_CURRENT_BINARY_DIR}/d3d12-compute)
                    set_tests_properties(native_d3d12_compute PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                    if(EXISTS /dev/dri/renderD128)
                        add_test(NAME native_d3d12_compute_gpu COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-compute.py
                            $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/compute.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                            ${CMAKE_CURRENT_BINARY_DIR}/d3d12-compute-gpu gpu)
                        set_tests_properties(native_d3d12_compute_gpu PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_LSAN}")
                    endif()
                    if(EXISTS /dev/dri/renderD128)
                        add_test(NAME native_d3d12_draw_gpu COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-draw.py
                            $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/draw.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                            ${CMAKE_CURRENT_BINARY_DIR}/d3d12-draw-gpu gpu)
                        set_tests_properties(native_d3d12_draw_gpu PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_LSAN}")
                    endif()
                    if(TARGET raven_wayland AND RAVEN_SKIA_LIBRARY AND RAVEN_LABWC AND RAVEN_GRIM AND RAVEN_WLRCTL AND RAVEN_PIL_PYTHON)
                        add_test(NAME native_d3d12_present COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-present.py
                            $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/window12.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                            ${CMAKE_CURRENT_BINARY_DIR}/d3d12-present)
                        set_tests_properties(native_d3d12_present PROPERTIES TIMEOUT 240 RESOURCE_LOCK raven_compositor ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                        if(EXISTS /dev/dri/renderD128)
                            add_test(NAME native_d3d12_present_gpu COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-present.py
                                $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/window12.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                                ${CMAKE_CURRENT_BINARY_DIR}/d3d12-present-gpu gpu)
                            set_tests_properties(native_d3d12_present_gpu PROPERTIES TIMEOUT 240 RESOURCE_LOCK raven_compositor ENVIRONMENT "${RAVEN_LSAN}")
                        endif()
                        add_test(NAME native_d3d12_present_vsync COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-present.py
                            $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/window12_vsync.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                            ${CMAKE_CURRENT_BINARY_DIR}/d3d12-present-vsync)
                        set_tests_properties(native_d3d12_present_vsync PROPERTIES TIMEOUT 240 RESOURCE_LOCK raven_compositor ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                        add_test(NAME native_d3d12_fullscreen COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-fullscreen.py
                            $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/fullscreen12.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                            ${CMAKE_CURRENT_BINARY_DIR}/d3d12-fullscreen)
                        set_tests_properties(native_d3d12_fullscreen PROPERTIES TIMEOUT 900 RESOURCE_LOCK raven_compositor ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                        if(EXISTS /dev/dri/renderD128)
                            add_test(NAME native_d3d12_fullscreen_gpu COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-fullscreen.py
                                $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/fullscreen12.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                                ${CMAKE_CURRENT_BINARY_DIR}/d3d12-fullscreen-gpu gpu)
                            set_tests_properties(native_d3d12_fullscreen_gpu PROPERTIES TIMEOUT 900 RESOURCE_LOCK raven_compositor ENVIRONMENT "${RAVEN_LSAN}")
                        endif()
                    endif()
                    if(EXISTS /dev/dri/renderD128)
                        add_test(NAME native_d3d12_clear_gpu COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12-clear.py
                            $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/clear.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                            ${CMAKE_CURRENT_BINARY_DIR}/d3d12-clear-gpu gpu)
                        set_tests_properties(native_d3d12_clear_gpu PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_LSAN}")
                    endif()
                    if(EXISTS /dev/dri/renderD128)
                        add_test(NAME native_d3d12_device_gpu COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d12.py
                            $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d12/device.exe ${RAVEN_VKD3D_PE64_DIR} ${RAVEN_DXVK_PE64_DIR}
                            ${CMAKE_CURRENT_BINARY_DIR}/d3d12-device-gpu gpu)
                        set_tests_properties(native_d3d12_device_gpu PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_LSAN}")
                    endif()
                endif()
                add_test(NAME native_d3d11_textured COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11-textured.py
                    $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d11/textured.exe ${RAVEN_DXVK_PE64_DIR} ${CMAKE_CURRENT_BINARY_DIR}/d3d11-textured)
                set_tests_properties(native_d3d11_textured PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                if(EXISTS /dev/dri/renderD128)
                    add_test(NAME native_d3d11_textured_gpu COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11-textured.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d11/textured.exe ${RAVEN_DXVK_PE64_DIR} ${CMAKE_CURRENT_BINARY_DIR}/d3d11-textured-gpu gpu)
                    set_tests_properties(native_d3d11_textured_gpu PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_LSAN}")
                endif()
                add_test(NAME native_d3d11_features COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11-features.py
                    $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d11/features.exe ${RAVEN_DXVK_PE64_DIR} ${CMAKE_CURRENT_BINARY_DIR}/d3d11-features)
                set_tests_properties(native_d3d11_features PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                if(EXISTS /dev/dri/renderD128)
                    add_test(NAME native_d3d11_features_gpu COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11-features.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d11/features.exe ${RAVEN_DXVK_PE64_DIR} ${CMAKE_CURRENT_BINARY_DIR}/d3d11-features-gpu gpu)
                    set_tests_properties(native_d3d11_features_gpu PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_LSAN}")
                endif()
                add_test(NAME native_d3d11_compute COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11-compute.py
                    $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d11/compute.exe ${RAVEN_DXVK_PE64_DIR} ${CMAKE_CURRENT_BINARY_DIR}/d3d11-compute)
                set_tests_properties(native_d3d11_compute PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                if(EXISTS /dev/dri/renderD128)
                    add_test(NAME native_d3d11_compute_gpu COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11-compute.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d11/compute.exe ${RAVEN_DXVK_PE64_DIR} ${CMAKE_CURRENT_BINARY_DIR}/d3d11-compute-gpu gpu)
                    set_tests_properties(native_d3d11_compute_gpu PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_LSAN}")
                endif()
                add_test(NAME native_d3d11_msaa COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11-msaa.py
                    $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d11/msaa.exe ${RAVEN_DXVK_PE64_DIR} ${CMAKE_CURRENT_BINARY_DIR}/d3d11-msaa)
                set_tests_properties(native_d3d11_msaa PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                if(EXISTS /dev/dri/renderD128)
                    add_test(NAME native_d3d11_msaa_gpu COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11-msaa.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d11/msaa.exe ${RAVEN_DXVK_PE64_DIR} ${CMAKE_CURRENT_BINARY_DIR}/d3d11-msaa-gpu gpu)
                    set_tests_properties(native_d3d11_msaa_gpu PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_LSAN}")
                endif()
                if(RAVEN_X11_TESTS)
                    add_test(NAME native_x11_d3d11_present COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-x11.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d11/window.exe present ${CMAKE_CURRENT_BINARY_DIR}/x11-d3d11-present ${RAVEN_DXVK_PE64_DIR})
                    set_tests_properties(native_x11_d3d11_present PROPERTIES TIMEOUT 240 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                endif()
                # Presenting to a window also needs the Wayland backend, an isolated compositor and a capture tool.
                if(TARGET raven_wayland AND RAVEN_SKIA_LIBRARY AND RAVEN_LABWC AND RAVEN_GRIM AND RAVEN_WLRCTL AND RAVEN_PIL_PYTHON)
                    add_test(NAME native_d3d11_present COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11-present.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d11/window.exe ${RAVEN_DXVK_PE64_DIR}
                        ${CMAKE_CURRENT_BINARY_DIR}/d3d11-present)
                    set_tests_properties(native_d3d11_present PROPERTIES TIMEOUT 240 RESOURCE_LOCK raven_compositor ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                    add_test(NAME native_d3d11_children COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11-children.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d11/children.exe ${RAVEN_DXVK_PE64_DIR}
                        ${CMAKE_CURRENT_BINARY_DIR}/d3d11-children)
                    set_tests_properties(native_d3d11_children PROPERTIES TIMEOUT 240 RESOURCE_LOCK raven_compositor ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                    if(EXISTS /dev/dri/renderD128)
                        add_test(NAME native_d3d11_present_gpu COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11-present.py
                            $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d11/window.exe ${RAVEN_DXVK_PE64_DIR}
                            ${CMAKE_CURRENT_BINARY_DIR}/d3d11-present-gpu gpu)
                        set_tests_properties(native_d3d11_present_gpu PROPERTIES TIMEOUT 240 RESOURCE_LOCK raven_compositor ENVIRONMENT "${RAVEN_LSAN}")
                    endif()
                    add_test(NAME native_d3d11_fullscreen COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11-fullscreen.py
                        $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d11/fullscreen.exe ${RAVEN_DXVK_PE64_DIR}
                        ${CMAKE_CURRENT_BINARY_DIR}/d3d11-fullscreen)
                    set_tests_properties(native_d3d11_fullscreen PROPERTIES TIMEOUT 900 RESOURCE_LOCK raven_compositor ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                    if(EXISTS /dev/dri/renderD128)
                        add_test(NAME native_d3d11_fullscreen_gpu COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11-fullscreen.py
                            $<TARGET_FILE:raven> ${RAVEN_TESTDATA_DIR}/d3d11/fullscreen.exe ${RAVEN_DXVK_PE64_DIR}
                            ${CMAKE_CURRENT_BINARY_DIR}/d3d11-fullscreen-gpu gpu)
                        set_tests_properties(native_d3d11_fullscreen_gpu PROPERTIES TIMEOUT 900 RESOURCE_LOCK raven_compositor ENVIRONMENT "${RAVEN_LSAN}")
                    endif()
                    # A 32-bit program drawing through 32-bit DXVK, the 32-bit Vulkan loader and the same bridge.
                    if(RAVEN_MINGW32 AND RAVEN_DXVK_PE32_DIR AND EXISTS "${RAVEN_DXVK_PE32_DIR}/d3d9.dll" AND TARGET vulkan_thunk32_generated)
                        add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/d3d9-window.exe
                            COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector -fno-builtin
                                -Wl,--entry,_raven_entry,--no-insert-timestamp
                                -o ${CMAKE_CURRENT_BINARY_DIR}/d3d9-window.exe ${PROJECT_SOURCE_DIR}/testdata/d3d9/window.c -lkernel32 -luser32
                            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/d3d9/window.c VERBATIM)
                        add_custom_target(d3d9_window_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/d3d9-window.exe)
                        add_test(NAME native_d3d9_present COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-d3d9-present.py
                            $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/d3d9-window.exe ${RAVEN_DXVK_PE32_DIR}
                            ${CMAKE_CURRENT_BINARY_DIR}/d3d9-present)
                        set_tests_properties(native_d3d9_present PROPERTIES TIMEOUT 480 RESOURCE_LOCK raven_compositor ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                    endif()
                    # The built-in controls drawn by a 64-bit and a 32-bit build of the same program must be the same picture.
                    if(RAVEN_MINGW32 AND RAVEN_MINGW64 AND RAVEN_CONTROLS_COMPONENT_DIR AND RAVEN_CONTROLS32_COMPONENT_DIR)
                        add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/controls-probe64.exe ${CMAKE_CURRENT_BINARY_DIR}/controls-probe32.exe
                            COMMAND ${RAVEN_MINGW64} -O1 -nostdlib -fno-stack-protector -fno-builtin -mno-stack-arg-probe
                                -Wl,--entry,raven_entry,--image-base,0x1b9000000
                                -o ${CMAKE_CURRENT_BINARY_DIR}/controls-probe64.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/controls_probe.c -lkernel32 -luser32 -lgdi32
                            COMMAND ${RAVEN_MINGW32} -O1 -nostdlib -fno-stack-protector -fno-builtin
                                -Wl,--entry,_raven_entry,--no-insert-timestamp
                                -o ${CMAKE_CURRENT_BINARY_DIR}/controls-probe32.exe ${PROJECT_SOURCE_DIR}/testdata/native_loader/controls_probe.c -lkernel32 -luser32 -lgdi32
                            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/controls_probe.c VERBATIM)
                        add_custom_target(controls_probe_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/controls-probe64.exe ${CMAKE_CURRENT_BINARY_DIR}/controls-probe32.exe)
                        add_test(NAME native_x86_controls_match COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-controls-probe.py
                            $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/controls-probe64.exe ${CMAKE_CURRENT_BINARY_DIR}/controls-probe32.exe
                            ${CMAKE_CURRENT_BINARY_DIR}/controls-match)
                        set_tests_properties(native_x86_controls_match PROPERTIES TIMEOUT 400 RESOURCE_LOCK raven_compositor)
                    endif()
                    # The Direct3D 11 workloads built for 32 bits, through the 32-bit DXVK that sits beside them as the program's own libraries.
                    if(RAVEN_MINGW32 AND RAVEN_DXVK_PE32_DIR AND EXISTS "${RAVEN_DXVK_PE32_DIR}/d3d11.dll" AND TARGET vulkan_thunk32_generated)
                        foreach(workload triangle geometry tessellation window fullscreen)
                            add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/d3d11-${workload}32.exe
                                COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector -fno-builtin
                                    -Wl,--entry,_entry@0,--no-insert-timestamp
                                    -o ${CMAKE_CURRENT_BINARY_DIR}/d3d11-${workload}32.exe ${PROJECT_SOURCE_DIR}/testdata/d3d11/${workload}.c
                                    -ld3d11 -ldxgi -ldxguid -luuid -luser32 -lkernel32
                                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/d3d11/${workload}.c ${PROJECT_SOURCE_DIR}/testdata/d3d11/tri_shaders.h
                                    ${PROJECT_SOURCE_DIR}/testdata/d3d11/gs_shaders.h ${PROJECT_SOURCE_DIR}/testdata/d3d11/tess_shaders.h VERBATIM)
                            add_custom_target(d3d11_${workload}32_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/d3d11-${workload}32.exe)
                        endforeach()
                        add_test(NAME native_x86_d3d11_triangle COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11.py
                            $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/d3d11-triangle32.exe ${RAVEN_DXVK_PE32_DIR}
                            ${CMAKE_CURRENT_BINARY_DIR}/x86-d3d11-triangle)
                        add_test(NAME native_x86_d3d11_geometry COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11-geometry.py
                            $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/d3d11-geometry32.exe ${RAVEN_DXVK_PE32_DIR}
                            ${CMAKE_CURRENT_BINARY_DIR}/x86-d3d11-geometry)
                        add_test(NAME native_x86_d3d11_tessellation COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11-tessellation.py
                            $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/d3d11-tessellation32.exe ${RAVEN_DXVK_PE32_DIR}
                            ${CMAKE_CURRENT_BINARY_DIR}/x86-d3d11-tessellation)
                        set_tests_properties(native_x86_d3d11_triangle native_x86_d3d11_geometry native_x86_d3d11_tessellation
                            PROPERTIES TIMEOUT 300 ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                        # Presentation to a Wayland window needs the isolated compositor.
                        add_test(NAME native_x86_d3d11_present COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11-present.py
                            $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/d3d11-window32.exe ${RAVEN_DXVK_PE32_DIR}
                            ${CMAKE_CURRENT_BINARY_DIR}/x86-d3d11-present)
                        set_tests_properties(native_x86_d3d11_present PROPERTIES TIMEOUT 480 RESOURCE_LOCK raven_compositor ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                        if(EXISTS /dev/dri/renderD128)
                            add_test(NAME native_x86_d3d11_present_gpu COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11-present.py
                                $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/d3d11-window32.exe ${RAVEN_DXVK_PE32_DIR}
                                ${CMAKE_CURRENT_BINARY_DIR}/x86-d3d11-present-gpu gpu)
                            set_tests_properties(native_x86_d3d11_present_gpu PROPERTIES TIMEOUT 480 RESOURCE_LOCK raven_compositor ENVIRONMENT "${RAVEN_LSAN}")
                        endif()
                        add_test(NAME native_x86_d3d11_fullscreen COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-d3d11-fullscreen.py
                            $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/d3d11-fullscreen32.exe ${RAVEN_DXVK_PE32_DIR}
                            ${CMAKE_CURRENT_BINARY_DIR}/x86-d3d11-fullscreen)
                        set_tests_properties(native_x86_d3d11_fullscreen PROPERTIES TIMEOUT 900 RESOURCE_LOCK raven_compositor ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                    endif()
                    # The same workload built for 64 bits, through the 64-bit DXVK.
                    if(RAVEN_MINGW64 AND RAVEN_DXVK_PE64_DIR)
                        add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/d3d9-window64.exe
                            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -fno-builtin
                                -Wl,--entry,raven_entry,--no-insert-timestamp
                                -o ${CMAKE_CURRENT_BINARY_DIR}/d3d9-window64.exe ${PROJECT_SOURCE_DIR}/testdata/d3d9/window.c -lkernel32 -luser32
                            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/d3d9/window.c VERBATIM)
                        add_custom_target(d3d9_window64_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/d3d9-window64.exe)
                        add_test(NAME native_d3d9_present_x64 COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-d3d9-present.py
                            $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/d3d9-window64.exe ${RAVEN_DXVK_PE64_DIR}
                            ${CMAKE_CURRENT_BINARY_DIR}/d3d9-present-x64)
                        set_tests_properties(native_d3d9_present_x64 PROPERTIES TIMEOUT 480 RESOURCE_LOCK raven_compositor ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                        # Direct3D 8 reaches the same Vulkan through DXVK's d3d8.dll, which sits on its Direct3D 9.
                        add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/d3d8-window64.exe
                            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -fno-builtin
                                -Wl,--entry,raven_entry,--no-insert-timestamp
                                -o ${CMAKE_CURRENT_BINARY_DIR}/d3d8-window64.exe ${PROJECT_SOURCE_DIR}/testdata/d3d8/window.c -lkernel32 -luser32
                            DEPENDS ${PROJECT_SOURCE_DIR}/testdata/d3d8/window.c VERBATIM)
                        add_custom_target(d3d8_window64_fixture ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/d3d8-window64.exe)
                        add_test(NAME native_d3d8_present COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-d3d9-present.py
                            $<TARGET_FILE:raven> ${CMAKE_CURRENT_BINARY_DIR}/d3d8-window64.exe ${RAVEN_DXVK_PE64_DIR}
                            ${CMAKE_CURRENT_BINARY_DIR}/d3d8-present)
                        set_tests_properties(native_d3d8_present PROPERTIES TIMEOUT 480 RESOURCE_LOCK raven_compositor ENVIRONMENT "${RAVEN_VULKAN_ICD};${RAVEN_LSAN}")
                    endif()
                endif()
            endif()
        endif()
        set(PARAMETER_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/parameter-fixtures)
        file(MAKE_DIRECTORY ${PARAMETER_FIXTURES})
        add_custom_command(OUTPUT ${PARAMETER_FIXTURES}/parameters.dll ${PARAMETER_FIXTURES}/parameters.a
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -shared -DRAVEN_PARAMETER_DLL
                -Wl,--entry,DllMain,--image-base,0x188000000,--out-implib,${PARAMETER_FIXTURES}/parameters.a
                -o ${PARAMETER_FIXTURES}/parameters.dll ${LOADER_SOURCES}/process_parameters_client.c -lkernel32
            DEPENDS ${LOADER_SOURCES}/process_parameters_client.c VERBATIM)
        add_custom_command(OUTPUT ${PARAMETER_FIXTURES}/parameters.exe
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x189000000
                -o ${PARAMETER_FIXTURES}/parameters.exe ${LOADER_SOURCES}/process_parameters_client.c
                ${PARAMETER_FIXTURES}/parameters.a -lkernel32
            DEPENDS ${LOADER_SOURCES}/process_parameters_client.c ${PARAMETER_FIXTURES}/parameters.a VERBATIM)
        add_custom_target(parameter_pe_fixtures ALL DEPENDS ${PARAMETER_FIXTURES}/parameters.exe ${PARAMETER_FIXTURES}/parameters.dll)
        add_executable(process_parameters_test nt/process_parameters_test.cpp)
        target_link_libraries(process_parameters_test PRIVATE raven_cpu)
        add_dependencies(process_parameters_test parameter_pe_fixtures raven-bootstrap)
        add_test(NAME native_process_parameters COMMAND process_parameters_test $<TARGET_FILE:raven-bootstrap> ${PARAMETER_FIXTURES})
        set_tests_properties(native_process_parameters PROPERTIES TIMEOUT 30)
        find_program(RAVEN_LLD_LINK NAMES lld-link lld-link-21)
        if(RAVEN_LLD_LINK)
            execute_process(COMMAND ${RAVEN_MINGW64} -print-file-name=libkernel32.a
                OUTPUT_VARIABLE RAVEN_KERNEL32_IMPORT OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
            set(DELAY_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/delay-fixtures)
            set(DELAY_HELPER ${LOADER_SOURCES}/delay_helper.c)
            add_custom_command(OUTPUT ${DELAY_FIXTURES}/helper.obj ${DELAY_FIXTURES}/client.obj ${DELAY_FIXTURES}/target.obj
                COMMAND ${CMAKE_COMMAND} -E make_directory ${DELAY_FIXTURES}
                COMMAND ${RAVEN_MINGW64} -O2 -fno-stack-protector -c ${DELAY_HELPER} -o ${DELAY_FIXTURES}/helper.obj
                COMMAND ${RAVEN_MINGW64} -O2 -fno-stack-protector -c ${LOADER_SOURCES}/delay_client.c -o ${DELAY_FIXTURES}/client.obj
                COMMAND ${RAVEN_MINGW64} -O2 -fno-stack-protector -DRAVEN_TLS_DLL -DRAVEN_TLS_DYNAMIC
                    -c ${LOADER_SOURCES}/tls_client.c -o ${DELAY_FIXTURES}/target.obj
                DEPENDS ${DELAY_HELPER} ${LOADER_SOURCES}/delay_client.c ${LOADER_SOURCES}/tls_client.c VERBATIM)
            # The objects are built once, by a target of their own: with Makefiles each target that names them would build them again, in
            # parallel, and one would rewrite target.obj while another links it.
            add_custom_target(delay_objects DEPENDS ${DELAY_FIXTURES}/helper.obj ${DELAY_FIXTURES}/client.obj ${DELAY_FIXTURES}/target.obj)
            add_custom_command(OUTPUT ${DELAY_FIXTURES}/delayed.dll ${DELAY_FIXTURES}/delayed.lib
                COMMAND ${RAVEN_LLD_LINK} /dll /entry:DllMain /nodefaultlib /base:0x190000000
                    /out:${DELAY_FIXTURES}/delayed.dll /implib:${DELAY_FIXTURES}/delayed.lib
                    /def:${LOADER_SOURCES}/delay_target.def ${DELAY_FIXTURES}/target.obj ${RAVEN_KERNEL32_IMPORT}
                DEPENDS ${DELAY_FIXTURES}/target.obj ${LOADER_SOURCES}/delay_target.def VERBATIM)
            add_custom_command(OUTPUT ${DELAY_FIXTURES}/client.exe
                COMMAND ${RAVEN_LLD_LINK} /entry:raven_entry /subsystem:console /nodefaultlib /base:0x192000000
                    /delayload:delayed.dll /out:${DELAY_FIXTURES}/client.exe
                    ${DELAY_FIXTURES}/client.obj ${DELAY_FIXTURES}/helper.obj ${DELAY_FIXTURES}/delayed.lib ${RAVEN_KERNEL32_IMPORT}
                DEPENDS ${DELAY_FIXTURES}/client.obj ${DELAY_FIXTURES}/helper.obj ${DELAY_FIXTURES}/delayed.lib VERBATIM)
            add_custom_target(delay_pe_fixtures ALL DEPENDS ${DELAY_FIXTURES}/client.exe ${DELAY_FIXTURES}/delayed.dll)
            add_dependencies(delay_pe_fixtures delay_objects)
            # A program that delay-loads the setup API gets the component behind it as one that imports it does; its name must not look like an
            # installer's, which gets the component anyway.
            # lld-link delay-loads only through an import library of its own format, written here for the one function the client calls.
            add_custom_command(OUTPUT ${DELAY_FIXTURES}/cabinet-client.exe
                COMMAND ${RAVEN_MINGW64} -O1 -fno-builtin -fno-stack-protector -c ${LOADER_SOURCES}/delay_setupapi_client.c
                    -o ${DELAY_FIXTURES}/cabinet-client.obj
                COMMAND ${RAVEN_LLD_LINK} /lib /machine:x64 /def:${LOADER_SOURCES}/delay_setupapi.def /out:${DELAY_FIXTURES}/setupapi.lib
                COMMAND ${RAVEN_LLD_LINK} /entry:raven_entry /subsystem:console /nodefaultlib /base:0x192000000
                    /delayload:setupapi.dll /out:${DELAY_FIXTURES}/cabinet-client.exe
                    ${DELAY_FIXTURES}/cabinet-client.obj ${DELAY_FIXTURES}/helper.obj ${DELAY_FIXTURES}/setupapi.lib ${RAVEN_KERNEL32_IMPORT}
                DEPENDS ${LOADER_SOURCES}/delay_setupapi_client.c ${LOADER_SOURCES}/delay_setupapi.def ${DELAY_FIXTURES}/helper.obj VERBATIM)
            add_custom_target(delay_setupapi_fixture ALL DEPENDS ${DELAY_FIXTURES}/cabinet-client.exe)
            add_dependencies(delay_setupapi_fixture delay_objects)
            add_test(NAME native_delay_setupapi COMMAND raven --run-process --execution=native ${DELAY_FIXTURES}/cabinet-client.exe)
            set_tests_properties(native_delay_setupapi PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            # A queued copy that fails: skipped by default, fatal when its style forbids skipping.
            set(SETUPAPI_QUEUE_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/setupapi-queue.exe)
            add_custom_command(OUTPUT ${SETUPAPI_QUEUE_CLIENT}
                COMMAND ${RAVEN_MINGW64} -nostdlib -O1 -fno-builtin -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x193000000,--no-insert-timestamp
                    -o ${SETUPAPI_QUEUE_CLIENT} ${PROJECT_SOURCE_DIR}/testdata/native_loader/setupapi_queue_client.c -lsetupapi -lkernel32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_loader/setupapi_queue_client.c VERBATIM)
            add_custom_target(setupapi_queue_fixture ALL DEPENDS ${SETUPAPI_QUEUE_CLIENT})
            add_test(NAME native_setupapi_copy_errors COMMAND raven --run-process --execution=native ${SETUPAPI_QUEUE_CLIENT})
            set_tests_properties(native_setupapi_copy_errors PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            add_executable(delay_loader_test nt/delay_loader_test.cpp)
            target_link_libraries(delay_loader_test PRIVATE raven_cpu)
            add_dependencies(delay_loader_test delay_pe_fixtures raven-bootstrap)
            add_test(NAME native_delay_loader_contract COMMAND delay_loader_test $<TARGET_FILE:raven-bootstrap> ${DELAY_FIXTURES})
            set_tests_properties(native_delay_loader_contract PROPERTIES TIMEOUT 15)
            add_test(NAME native_delay_loader_cli COMMAND raven --run-process --execution=native ${DELAY_FIXTURES}/client.exe)
            set_tests_properties(native_delay_loader_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            # C++ exceptions with the Microsoft compiler's tables against the runtime's msvcrt.dll, in both widths: clang emits them for the
            # Windows targets, lld-link links the program; the 32-bit import library keeps the stdcall decoration of _CxxThrowException.
            find_program(RAVEN_DLLTOOL32 i686-w64-mingw32-dlltool)
            if(RAVEN_CLANG AND RAVEN_MINGW32 AND RAVEN_DLLTOOL32)
                execute_process(COMMAND ${RAVEN_MINGW64} -print-file-name=libmsvcrt.a
                    OUTPUT_VARIABLE RAVEN_MSVCRT_IMPORT OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
                execute_process(COMMAND ${RAVEN_MINGW32} -print-file-name=libkernel32.a
                    OUTPUT_VARIABLE RAVEN_KERNEL32_IMPORT32 OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
                set(CXX_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/cxx-fixtures)
                add_custom_command(OUTPUT ${CXX_FIXTURES}/cxx-exceptions64.exe ${CXX_FIXTURES}/cxx-exceptions32.exe
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${CXX_FIXTURES}
                    COMMAND ${RAVEN_CLANG} --target=x86_64-pc-windows-msvc -O1 -fexceptions -fcxx-exceptions -c
                        ${LOADER_SOURCES}/cxx_exceptions_client.cpp -o ${CXX_FIXTURES}/client64.obj
                    COMMAND ${RAVEN_LLD_LINK} /nologo /entry:raven_entry /subsystem:console /nodefaultlib /out:${CXX_FIXTURES}/cxx-exceptions64.exe
                        ${CXX_FIXTURES}/client64.obj ${RAVEN_MSVCRT_IMPORT} ${RAVEN_KERNEL32_IMPORT}
                    COMMAND ${RAVEN_DLLTOOL32} -k -d ${LOADER_SOURCES}/cxx_msvcrt32.def -l ${CXX_FIXTURES}/msvcrt32.lib
                    COMMAND ${RAVEN_CLANG} --target=i686-pc-windows-msvc -O1 -fexceptions -fcxx-exceptions -c
                        ${LOADER_SOURCES}/cxx_exceptions_client.cpp -o ${CXX_FIXTURES}/client32.obj
                    COMMAND ${RAVEN_LLD_LINK} /nologo /entry:raven_entry /subsystem:console /nodefaultlib /safeseh:no
                        /out:${CXX_FIXTURES}/cxx-exceptions32.exe ${CXX_FIXTURES}/client32.obj ${CXX_FIXTURES}/msvcrt32.lib ${RAVEN_KERNEL32_IMPORT32}
                    DEPENDS ${LOADER_SOURCES}/cxx_exceptions_client.cpp ${LOADER_SOURCES}/cxx_msvcrt32.def VERBATIM)
                add_custom_target(cxx_exception_fixtures ALL DEPENDS ${CXX_FIXTURES}/cxx-exceptions64.exe ${CXX_FIXTURES}/cxx-exceptions32.exe)
                foreach(width 64 32)
                    add_test(NAME native_cxx_exceptions_x${width} COMMAND raven --run-process --execution=native ${CXX_FIXTURES}/cxx-exceptions${width}.exe)
                    set_tests_properties(native_cxx_exceptions_x${width} PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                        ENVIRONMENT RAVEN_PREFIX=${KERNEL_PREFIX})
                endforeach()
            endif()
            # The same through GCC's exceptions, which resume the unwind with a new exception at each frame that has locals to destroy.
            find_program(RAVEN_MINGW64_CXX x86_64-w64-mingw32-g++)
            if(RAVEN_MINGW64_CXX)
                set(GCC_EXCEPTIONS_CLIENT ${CMAKE_CURRENT_BINARY_DIR}/gcc-exceptions.exe)
                add_custom_command(OUTPUT ${GCC_EXCEPTIONS_CLIENT}
                    COMMAND ${RAVEN_MINGW64_CXX} -O1 -static -o ${GCC_EXCEPTIONS_CLIENT} ${LOADER_SOURCES}/gcc_exceptions_client.cpp
                    DEPENDS ${LOADER_SOURCES}/gcc_exceptions_client.cpp VERBATIM)
                add_custom_target(gcc_exceptions_fixture ALL DEPENDS ${GCC_EXCEPTIONS_CLIENT})
                add_test(NAME native_gcc_exceptions COMMAND raven --run-process --execution=native --timeout-ms=60000 ${GCC_EXCEPTIONS_CLIENT})
                set_tests_properties(native_gcc_exceptions PROPERTIES TIMEOUT 90 PASS_REGULAR_EXPRESSION "exited with status 0[^0-9]"
                    ENVIRONMENT RAVEN_PREFIX=${KERNEL_PREFIX})
            endif()
        endif()
        # The VST 3 bridge's Windows side, raven-vsthost.exe, and a Windows plugin to test the bridge with.
        find_program(RAVEN_MINGW64_CXX x86_64-w64-mingw32-g++)
        find_program(RAVEN_DLLTOOL x86_64-w64-mingw32-dlltool)
        if(TARGET raven_vst AND RAVEN_MINGW64_CXX AND RAVEN_DLLTOOL)
            set(vst_host ${CMAKE_CURRENT_BINARY_DIR}/raven-vsthost.exe)
            add_custom_command(OUTPUT ${vst_host}
                COMMAND ${RAVEN_DLLTOOL} -d ${vst_source}/ravenhost64.def -l ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-vst64.a
                COMMAND ${RAVEN_MINGW64_CXX} -std=c++17 -O2 -municode -static -I${RAVEN_VST3_SDK_DIRECTORY} -o ${vst_host}
                    ${vst_source}/host.cpp ${vst_source}/interfaces.cpp ${vst_interfaces} ${CMAKE_CURRENT_BINARY_DIR}/libravenhost-vst64.a -lole32
                DEPENDS ${vst_source}/host.cpp ${vst_source}/interfaces.cpp ${vst_source}/bridge.h ${vst_source}/bridge_objects.h
                    ${vst_source}/ravenhost64.def VERBATIM)
            # The plugin as a bundle, the form a host meets most.
            set(vst_bundle ${CMAKE_CURRENT_BINARY_DIR}/vst-fixtures/RavenGain.vst3)
            add_custom_command(OUTPUT ${vst_bundle}/Contents/x86_64-win/RavenGain.vst3
                COMMAND ${CMAKE_COMMAND} -E make_directory ${vst_bundle}/Contents/x86_64-win
                COMMAND ${RAVEN_MINGW64_CXX} -std=c++17 -O2 -shared -static -I${RAVEN_VST3_SDK_DIRECTORY}
                    -o ${vst_bundle}/Contents/x86_64-win/RavenGain.vst3 ${PROJECT_SOURCE_DIR}/testdata/native_vst/gain_plugin.cpp ${vst_interfaces} -lole32 -lgdi32 -luser32
                DEPENDS ${PROJECT_SOURCE_DIR}/testdata/native_vst/gain_plugin.cpp VERBATIM)
            add_custom_target(vst_bridge ALL DEPENDS ${vst_host} ${vst_bundle}/Contents/x86_64-win/RavenGain.vst3)
            set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${vst_host})
            add_executable(vst_bridge_test vst/bridge_test.cpp ${vst_source}/interfaces.cpp ${vst_interfaces})
            target_include_directories(vst_bridge_test PRIVATE ${RAVEN_VST3_SDK_DIRECTORY} ${CMAKE_CURRENT_SOURCE_DIR})
            target_compile_options(vst_bridge_test PRIVATE -Wno-format)
            target_link_libraries(vst_bridge_test PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
            # The Linux plugin that stands for the test plugin: the module in a bundle of its own, with the settings that name what it runs.
            set(vst_bridged ${CMAKE_CURRENT_BINARY_DIR}/vst-fixtures/RavenGainBridged.vst3)
            add_custom_command(TARGET raven_vst POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E make_directory ${vst_bridged}/Contents/x86_64-linux
                COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:raven_vst> ${vst_bridged}/Contents/x86_64-linux/RavenGainBridged.so VERBATIM)
            file(GENERATE OUTPUT ${vst_bridged}/Contents/Resources/raven-bridge.conf
                CONTENT "plugin=${vst_bundle}\nraven=$<TARGET_FILE:raven>\nhost=${vst_host}\n")
        endif()
        # The host and the plugin import the C runtime, which the controls component brings.
        if(RAVEN_VST3_SDK_DIRECTORY AND RAVEN_MINGW64_CXX AND RAVEN_DLLTOOL AND RAVEN_CONTROLS_COMPONENT_DIR)
            # The plugin is given as the Linux side gives it: a host path granted for reading, by its spelling on Z:.
            string(REPLACE "/" "\\" vst_bundle_windows "Z:${vst_bundle}")
            add_test(NAME native_vst_list COMMAND raven --run-process --execution=native --stdio=inherit --grant-read=${vst_bundle}
                "--command-line=raven-vsthost.exe --list \"${vst_bundle_windows}\"" ${vst_host})
            set_tests_properties(native_vst_list PROPERTIES TIMEOUT 60
                PASS_REGULAR_EXPRESSION "52A7E1C30B4D4F219A6E5C8D17F3B2A4\tAudio Module Class\t\tRaven Gain\n52A7E1C30B4D4F219A6E5C8D17F3B2A5\tComponent Controller Class\t\tRaven Gain Controller\n"
                ENVIRONMENT RAVEN_PREFIX=${KERNEL_PREFIX})
            # A Linux host loads the bridged plugin, which runs the test plugin under Raven: classes, parameters, states and audio blocks.
            add_test(NAME native_vst_bridge COMMAND vst_bridge_test ${vst_bridged}/Contents/x86_64-linux/RavenGainBridged.so 500)
            set_tests_properties(native_vst_bridge PROPERTIES TIMEOUT 60
                PASS_REGULAR_EXPRESSION "first block: 0.500 0.500\ncontroller gain: 0.250\nblocks: 500.*\nbridge: done"
                ENVIRONMENT RAVEN_PREFIX=${KERNEL_PREFIX})
            # The same through a plugin raven --add-vst made, from the files a release ships.
            set(vst_made ${CMAKE_CURRENT_BINARY_DIR}/vst-made)
            add_test(NAME native_vst_bridge_made COMMAND sh -c "rm -rf \"$1\" && \"$2\" --add-vst \"$3\" \"$1\" && \"$4\" \"$1/RavenGain.vst3/Contents/x86_64-linux/RavenGain.so\" 500"
                sh ${vst_made} $<TARGET_FILE:raven> ${vst_bundle} $<TARGET_FILE:vst_bridge_test>)
            set_tests_properties(native_vst_bridge_made PROPERTIES TIMEOUT 60
                PASS_REGULAR_EXPRESSION "first block: 0.500 0.500\ncontroller gain: 0.250\nblocks: 500.*\nbridge: done"
                ENVIRONMENT RAVEN_PREFIX=${KERNEL_PREFIX})
            # The plugin's editor in a window of a Linux host on an isolated X server, with its edits coming back through the host's run loop.
            if(RAVEN_X11_TESTS)
                add_executable(vst_editor_test vst/editor_test.cpp ${vst_source}/interfaces.cpp ${vst_interfaces})
                target_include_directories(vst_editor_test PRIVATE ${RAVEN_VST3_SDK_DIRECTORY} ${CMAKE_CURRENT_SOURCE_DIR})
                target_compile_options(vst_editor_test PRIVATE -Wno-format)
                target_link_libraries(vst_editor_test PRIVATE ${CMAKE_DL_LIBS} Threads::Threads PkgConfig::XCB_CLIENT)
                add_test(NAME native_vst_editor COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-x11-run.py
                    ${CMAKE_CURRENT_BINARY_DIR}/vst-editor $<TARGET_FILE:vst_editor_test> ${vst_bridged}/Contents/x86_64-linux/RavenGainBridged.so)
                set_tests_properties(native_vst_editor PROPERTIES TIMEOUT 120
                    PASS_REGULAR_EXPRESSION "editor: shown in the host's window\nedit: parameter 0 to 0.75, 1 begun, 1 ended\neditor: done"
                    ENVIRONMENT RAVEN_PREFIX=${KERNEL_PREFIX})
            endif()
            # The same on a Wayland host's surface, through the plugin's relay, on an isolated labwc.
            if(TARGET raven_wayland AND WAYLAND_SERVER_FOUND AND RAVEN_LABWC AND RAVEN_GRIM AND RAVEN_WLRCTL AND RAVEN_WLR_RANDR AND RAVEN_PIL_PYTHON)
                add_executable(vst_wayland_editor_test vst/wayland_editor_test.cpp ${vst_source}/interfaces.cpp ${vst_interfaces}
                    ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-client-protocol.h ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-protocol.c)
                target_include_directories(vst_wayland_editor_test PRIVATE ${RAVEN_VST3_SDK_DIRECTORY} ${CMAKE_CURRENT_SOURCE_DIR}
                    ${CMAKE_CURRENT_BINARY_DIR})
                target_compile_options(vst_wayland_editor_test PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wno-format>)
                target_link_libraries(vst_wayland_editor_test PRIVATE ${CMAKE_DL_LIBS} Threads::Threads PkgConfig::WAYLAND_CLIENT)
                add_test(NAME native_vst_wayland_editor COMMAND ${RAVEN_PIL_PYTHON} ${PROJECT_SOURCE_DIR}/scripts/native-wayland-vst-editor.py
                    ${CMAKE_CURRENT_BINARY_DIR}/vst-wayland-editor $<TARGET_FILE:vst_wayland_editor_test>
                    ${vst_bridged}/Contents/x86_64-linux/RavenGainBridged.so)
                set_tests_properties(native_vst_wayland_editor PROPERTIES TIMEOUT 180 RESOURCE_LOCK raven_compositor
                    PASS_REGULAR_EXPRESSION "editor: shown at the corner of the host's window, 300 by 200\nedit: parameter 0 to 0.75, 1 begun, 1 ended\neditor: done"
                    ENVIRONMENT RAVEN_PREFIX=${KERNEL_PREFIX})
            endif()
        endif()
        find_program(RAVEN_WINDRES x86_64-w64-mingw32-windres)
        find_program(RAVEN_MINGW32 i686-w64-mingw32-gcc)
        find_program(RAVEN_WINDRES32 i686-w64-mingw32-windres)
        if(RAVEN_WINDRES)
            set(STRING_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/string-fixtures)
            add_custom_command(OUTPUT ${STRING_FIXTURES}/strings.o
                COMMAND ${CMAKE_COMMAND} -E make_directory ${STRING_FIXTURES}
                COMMAND ${RAVEN_WINDRES} ${LOADER_SOURCES}/string_resources.rc ${STRING_FIXTURES}/strings.o
                DEPENDS ${LOADER_SOURCES}/string_resources.rc VERBATIM)
            add_custom_command(OUTPUT ${STRING_FIXTURES}/client.exe ${STRING_FIXTURES}/strings.dll
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x192000000
                    -o ${STRING_FIXTURES}/client.exe ${LOADER_SOURCES}/string_client.c ${STRING_FIXTURES}/strings.o -lkernel32 -luser32
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -shared -fno-stack-protector
                    -Wl,--entry,0,--image-base,0x190000000
                    -o ${STRING_FIXTURES}/strings.dll ${LOADER_SOURCES}/resource_module.c ${STRING_FIXTURES}/strings.o
                DEPENDS ${STRING_FIXTURES}/strings.o ${LOADER_SOURCES}/string_client.c ${LOADER_SOURCES}/resource_module.c VERBATIM)
            add_custom_target(string_pe_fixtures ALL DEPENDS ${STRING_FIXTURES}/client.exe ${STRING_FIXTURES}/strings.dll)
            add_executable(strings_test desktop/strings_test.cpp)
            target_link_libraries(strings_test PRIVATE raven_cpu)
            add_dependencies(strings_test string_pe_fixtures raven-bootstrap)
            add_test(NAME native_string_resource_contract COMMAND strings_test $<TARGET_FILE:raven-bootstrap> ${STRING_FIXTURES})
            set_tests_properties(native_string_resource_contract PROPERTIES TIMEOUT 15)
            add_test(NAME native_string_resource_cli COMMAND raven --run-process --execution=native ${STRING_FIXTURES}/client.exe)
            set_tests_properties(native_string_resource_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            if(RAVEN_MINGW32 AND RAVEN_WINDRES32)
                add_custom_command(OUTPUT ${STRING_FIXTURES}/x86/pointer.exe
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${STRING_FIXTURES}/x86
                    COMMAND ${RAVEN_WINDRES32} ${LOADER_SOURCES}/string_resources.rc ${STRING_FIXTURES}/x86/strings.o
                    COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector -Wl,--entry,_raven_entry
                        -o ${STRING_FIXTURES}/x86/pointer.exe ${LOADER_SOURCES}/string_pointer_client.c ${STRING_FIXTURES}/x86/strings.o -luser32
                    DEPENDS ${LOADER_SOURCES}/string_resources.rc ${LOADER_SOURCES}/string_pointer_client.c VERBATIM)
                add_custom_target(string_pe32_fixture ALL DEPENDS ${STRING_FIXTURES}/x86/pointer.exe)
                add_test(NAME native_x86_string_pointer_cli COMMAND raven --run-process --execution=native ${STRING_FIXTURES}/x86/pointer.exe)
                set_tests_properties(native_x86_string_pointer_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/x86-prefix)
            endif()
            set(STOCK_ICON_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/stock-icon-fixtures)
            add_custom_command(OUTPUT ${STOCK_ICON_FIXTURES}/client.exe
                COMMAND ${CMAKE_COMMAND} -E make_directory ${STOCK_ICON_FIXTURES}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -Wl,--entry,raven_entry
                    -o ${STOCK_ICON_FIXTURES}/client.exe ${LOADER_SOURCES}/stock_icon_client.c -lshell32 -luser32 -lgdi32
                DEPENDS ${LOADER_SOURCES}/stock_icon_client.c VERBATIM)
            add_custom_target(stock_icon_pe_fixture ALL DEPENDS ${STOCK_ICON_FIXTURES}/client.exe)
            add_test(NAME native_stock_icon_cli COMMAND raven --run-process --execution=native ${STOCK_ICON_FIXTURES}/client.exe)
            set_tests_properties(native_stock_icon_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            if(RAVEN_MINGW32)
                add_custom_command(OUTPUT ${STOCK_ICON_FIXTURES}/x86/client.exe
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${STOCK_ICON_FIXTURES}/x86
                    COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector -Wl,--entry,_raven_entry
                        -o ${STOCK_ICON_FIXTURES}/x86/client.exe ${LOADER_SOURCES}/stock_icon_client.c -lshell32 -luser32 -lgdi32
                    DEPENDS ${LOADER_SOURCES}/stock_icon_client.c VERBATIM)
                add_custom_target(stock_icon_pe32_fixture ALL DEPENDS ${STOCK_ICON_FIXTURES}/x86/client.exe)
                add_test(NAME native_x86_stock_icon_cli COMMAND raven --run-process --execution=native ${STOCK_ICON_FIXTURES}/x86/client.exe)
                set_tests_properties(native_x86_stock_icon_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
                    ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/x86-prefix)
            endif()
            set(RESOURCE_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/resource-fixtures)
            add_custom_command(OUTPUT ${RESOURCE_FIXTURES}/resources.o
                COMMAND ${CMAKE_COMMAND} -E make_directory ${RESOURCE_FIXTURES}
                COMMAND ${RAVEN_WINDRES} ${LOADER_SOURCES}/resources.rc ${RESOURCE_FIXTURES}/resources.o
                DEPENDS ${LOADER_SOURCES}/resources.rc VERBATIM)
            add_custom_command(OUTPUT ${RESOURCE_FIXTURES}/client.exe ${RESOURCE_FIXTURES}/resources.dll
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,raven_entry,--image-base,0x192000000
                    -o ${RESOURCE_FIXTURES}/client.exe ${LOADER_SOURCES}/resource_client.c ${RESOURCE_FIXTURES}/resources.o -lkernel32
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -shared -fno-stack-protector
                    -Wl,--entry,0,--image-base,0x190000000
                    -o ${RESOURCE_FIXTURES}/resources.dll ${LOADER_SOURCES}/resource_module.c ${RESOURCE_FIXTURES}/resources.o
                DEPENDS ${RESOURCE_FIXTURES}/resources.o ${LOADER_SOURCES}/resource_client.c ${LOADER_SOURCES}/resource_module.c VERBATIM)
            add_custom_target(resource_pe_fixtures ALL DEPENDS ${RESOURCE_FIXTURES}/client.exe ${RESOURCE_FIXTURES}/resources.dll)
            add_executable(resources_test nt/resources_test.cpp)
            target_link_libraries(resources_test PRIVATE raven_cpu)
            add_dependencies(resources_test resource_pe_fixtures raven-bootstrap)
            add_test(NAME native_resource_contract COMMAND resources_test $<TARGET_FILE:raven-bootstrap> ${RESOURCE_FIXTURES})
            set_tests_properties(native_resource_contract PROPERTIES TIMEOUT 15)
            add_test(NAME native_resource_cli COMMAND raven --run-process --execution=native ${RESOURCE_FIXTURES}/client.exe)
            set_tests_properties(native_resource_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            add_custom_command(OUTPUT ${RESOURCE_FIXTURES}/large.exe
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -Wl,--entry,raven_entry
                    -o ${RESOURCE_FIXTURES}/large.exe ${LOADER_SOURCES}/large_resource_client.c ${RESOURCE_FIXTURES}/resources.o -lkernel32
                DEPENDS ${RESOURCE_FIXTURES}/resources.o ${LOADER_SOURCES}/large_resource_client.c VERBATIM)
            add_custom_target(large_resource_pe_fixture ALL DEPENDS ${RESOURCE_FIXTURES}/large.exe)
            add_dependencies(large_resource_pe_fixture resource_pe_fixtures)
            add_test(NAME native_large_resource_cli COMMAND raven --run-process --execution=native ${RESOURCE_FIXTURES}/large.exe)
            set_tests_properties(native_large_resource_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            if(RAVEN_MINGW32 AND RAVEN_WINDRES32)
                add_custom_command(OUTPUT ${RESOURCE_FIXTURES}/resources32.o ${RESOURCE_FIXTURES}/client32.exe
                    COMMAND ${RAVEN_WINDRES32} ${LOADER_SOURCES}/resources.rc ${RESOURCE_FIXTURES}/resources32.o
                    COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector
                        -Wl,--entry,_raven_entry -o ${RESOURCE_FIXTURES}/client32.exe
                        ${LOADER_SOURCES}/resource_client.c ${RESOURCE_FIXTURES}/resources32.o -lkernel32
                    DEPENDS ${RESOURCE_FIXTURES}/resources.o ${LOADER_SOURCES}/resource_client.c ${LOADER_SOURCES}/resources.rc VERBATIM)
                file(MAKE_DIRECTORY ${RESOURCE_FIXTURES}/x86)
                add_custom_command(OUTPUT ${RESOURCE_FIXTURES}/x86/resources.dll
                    COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -shared -fno-stack-protector
                        -Wl,--entry,0 -o ${RESOURCE_FIXTURES}/x86/resources.dll
                        ${LOADER_SOURCES}/resource_module.c ${RESOURCE_FIXTURES}/resources32.o
                    DEPENDS ${RESOURCE_FIXTURES}/resources32.o ${LOADER_SOURCES}/resource_module.c VERBATIM)
                add_custom_target(resource_pe32_fixture ALL DEPENDS ${RESOURCE_FIXTURES}/client32.exe ${RESOURCE_FIXTURES}/x86/resources.dll)
                add_test(NAME native_x86_resource_cli COMMAND raven --run-process --execution=native
                    ${RESOURCE_FIXTURES}/client32.exe ${RESOURCE_FIXTURES}/x86/resources.dll)
                set_tests_properties(native_x86_resource_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                add_custom_command(OUTPUT ${RESOURCE_FIXTURES}/x86/large.exe
                    COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector -Wl,--entry,_raven_entry
                        -o ${RESOURCE_FIXTURES}/x86/large.exe ${LOADER_SOURCES}/large_resource_client.c ${RESOURCE_FIXTURES}/resources32.o -lkernel32
                    DEPENDS ${RESOURCE_FIXTURES}/resources32.o ${LOADER_SOURCES}/large_resource_client.c VERBATIM)
                add_custom_target(large_resource_pe32_fixture ALL DEPENDS ${RESOURCE_FIXTURES}/x86/large.exe)
                add_dependencies(large_resource_pe32_fixture resource_pe32_fixture)
                add_test(NAME native_x86_large_resource_cli COMMAND raven --run-process --execution=native ${RESOURCE_FIXTURES}/x86/large.exe)
                set_tests_properties(native_x86_large_resource_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
                add_executable(pe_resources_test pe/resources_test.cpp)
                target_link_libraries(pe_resources_test PRIVATE raven_pe)
                add_dependencies(pe_resources_test resource_pe_fixtures resource_pe32_fixture)
                add_test(NAME pe_resource_contract COMMAND pe_resources_test ${RESOURCE_FIXTURES}/client.exe ${RESOURCE_FIXTURES}/client32.exe)
                set_tests_properties(pe_resource_contract PROPERTIES TIMEOUT 10)
            endif()
        endif()
        set(DYNAMIC_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/dynamic-fixtures)
        file(MAKE_DIRECTORY ${DYNAMIC_FIXTURES})
        add_custom_command(OUTPUT ${DYNAMIC_FIXTURES}/tlsprobe.dll ${DYNAMIC_FIXTURES}/tlsprobe.a
            COMMAND ${CMAKE_COMMAND} -E make_directory ${DYNAMIC_FIXTURES}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -shared -fno-stack-protector
                -DRAVEN_TLS_DLL -DRAVEN_TLS_DYNAMIC -Wl,--entry,DllMain,--image-base,0x190000000
                -Wl,--out-implib,${DYNAMIC_FIXTURES}/tlsprobe.a
                -o ${DYNAMIC_FIXTURES}/tlsprobe.dll ${LOADER_SOURCES}/tls_client.c -lkernel32
            DEPENDS ${LOADER_SOURCES}/tls_client.c VERBATIM)
        foreach(DYNAMIC_DLL parent reject fault loop detach_fault detach_loop)
            set(DYNAMIC_OPTIONS)
            if(DYNAMIC_DLL STREQUAL reject)
                set(DYNAMIC_OPTIONS -DRAVEN_DYNAMIC_REJECT)
            elseif(DYNAMIC_DLL STREQUAL fault)
                set(DYNAMIC_OPTIONS -DRAVEN_DYNAMIC_FAULT)
            elseif(DYNAMIC_DLL STREQUAL loop)
                set(DYNAMIC_OPTIONS -DRAVEN_DYNAMIC_LOOP)
            elseif(DYNAMIC_DLL STREQUAL detach_fault)
                set(DYNAMIC_OPTIONS -DRAVEN_DYNAMIC_DETACH_FAULT)
            elseif(DYNAMIC_DLL STREQUAL detach_loop)
                set(DYNAMIC_OPTIONS -DRAVEN_DYNAMIC_DETACH_LOOP)
            endif()
            add_custom_command(OUTPUT ${DYNAMIC_FIXTURES}/${DYNAMIC_DLL}.dll
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -shared -fno-stack-protector ${DYNAMIC_OPTIONS}
                    -Wl,--entry,DllMain,--image-base,0x190000000
                    -o ${DYNAMIC_FIXTURES}/${DYNAMIC_DLL}.dll ${LOADER_SOURCES}/dynamic_parent.c
                    ${DYNAMIC_FIXTURES}/tlsprobe.a -lkernel32
                DEPENDS ${LOADER_SOURCES}/dynamic_parent.c ${DYNAMIC_FIXTURES}/tlsprobe.a VERBATIM)
        endforeach()
        add_custom_command(OUTPUT ${DYNAMIC_FIXTURES}/client.exe
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x192000000
                -o ${DYNAMIC_FIXTURES}/client.exe ${LOADER_SOURCES}/dynamic_client.c -lkernel32
            DEPENDS ${LOADER_SOURCES}/dynamic_client.c VERBATIM)
        add_custom_target(dynamic_pe_fixtures ALL DEPENDS ${DYNAMIC_FIXTURES}/client.exe
            ${DYNAMIC_FIXTURES}/tlsprobe.dll ${DYNAMIC_FIXTURES}/parent.dll ${DYNAMIC_FIXTURES}/reject.dll
            ${DYNAMIC_FIXTURES}/fault.dll ${DYNAMIC_FIXTURES}/loop.dll ${DYNAMIC_FIXTURES}/failure.exe
            ${DYNAMIC_FIXTURES}/detach_fault.dll ${DYNAMIC_FIXTURES}/detach_loop.dll)
        add_custom_command(OUTPUT ${DYNAMIC_FIXTURES}/failure.exe
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x192000000
                -o ${DYNAMIC_FIXTURES}/failure.exe ${LOADER_SOURCES}/dynamic_failure.c -lkernel32
            DEPENDS ${LOADER_SOURCES}/dynamic_failure.c VERBATIM)
        add_executable(dynamic_loader_test nt/dynamic_loader_test.cpp)
        target_link_libraries(dynamic_loader_test PRIVATE raven_cpu)
        add_dependencies(dynamic_loader_test dynamic_pe_fixtures raven-bootstrap)
        add_test(NAME native_dynamic_loader_contract COMMAND dynamic_loader_test $<TARGET_FILE:raven-bootstrap> ${DYNAMIC_FIXTURES})
        set_tests_properties(native_dynamic_loader_contract PROPERTIES TIMEOUT 15)
        add_test(NAME native_dynamic_loader_cli COMMAND raven --run-process --execution=native ${DYNAMIC_FIXTURES}/client.exe)
        set_tests_properties(native_dynamic_loader_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        # An installer puts a redistributable library in the system directory and copies over system libraries.
        set(REDIST_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/redist-fixtures)
        add_custom_command(OUTPUT ${REDIST_FIXTURES}/payload/ravenredist.dll ${REDIST_FIXTURES}/ravenredist.a
            COMMAND ${CMAKE_COMMAND} -E make_directory ${REDIST_FIXTURES}/payload
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -shared -fno-stack-protector -Wl,--entry,DllMain
                -Wl,--out-implib,${REDIST_FIXTURES}/ravenredist.a
                -o ${REDIST_FIXTURES}/payload/ravenredist.dll ${LOADER_SOURCES}/redist_payload.c
            DEPENDS ${LOADER_SOURCES}/redist_payload.c VERBATIM)
        add_custom_command(OUTPUT ${REDIST_FIXTURES}/redist-importer.exe
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -Wl,--entry,raven_entry
                -o ${REDIST_FIXTURES}/redist-importer.exe ${LOADER_SOURCES}/redist_importer.c ${REDIST_FIXTURES}/ravenredist.a
            DEPENDS ${LOADER_SOURCES}/redist_importer.c ${REDIST_FIXTURES}/ravenredist.a VERBATIM)
        add_custom_command(OUTPUT ${REDIST_FIXTURES}/redist-install.exe
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector -fno-builtin -Wl,--entry,raven_entry
                -o ${REDIST_FIXTURES}/redist-install.exe ${LOADER_SOURCES}/redist_install_client.c -lkernel32
            DEPENDS ${LOADER_SOURCES}/redist_install_client.c VERBATIM)
        add_custom_target(redist_fixtures ALL DEPENDS ${REDIST_FIXTURES}/payload/ravenredist.dll ${REDIST_FIXTURES}/redist-importer.exe
            ${REDIST_FIXTURES}/redist-install.exe)
        add_test(NAME native_redist_system_directory COMMAND raven --run-process --execution=native ${REDIST_FIXTURES}/redist-install.exe)
        set_tests_properties(native_redist_system_directory PROPERTIES TIMEOUT 120 PASS_REGULAR_EXPRESSION "Native entry returned 0 "
            ENVIRONMENT RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/redist-prefix)
        set(TLS_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/tls-fixtures)
        set(TLS_FILES)
        foreach(TLS_VARIANT standard aligned collision)
            set(TLS_DLL_BASE 0x190000000)
            if(TLS_VARIANT STREQUAL standard)
                set(TLS_OUTPUT ${TLS_FIXTURES})
                set(TLS_OPTIONS)
            elseif(TLS_VARIANT STREQUAL aligned)
                set(TLS_OUTPUT ${TLS_FIXTURES}/aligned)
                set(TLS_OPTIONS -DRAVEN_TLS_ALIGNMENT=8192 -DRAVEN_TLS_ALIGN_FLAG=IMAGE_SCN_ALIGN_8192BYTES)
            else()
                set(TLS_OUTPUT ${TLS_FIXTURES}/collision)
                set(TLS_DLL_BASE 0x192000000)
                set(TLS_OPTIONS)
            endif()
            add_custom_command(OUTPUT ${TLS_OUTPUT}/tlsprobe.dll ${TLS_OUTPUT}/tlsprobe.a
                COMMAND ${CMAKE_COMMAND} -E make_directory ${TLS_OUTPUT}
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -shared -fno-stack-protector -DRAVEN_TLS_DLL ${TLS_OPTIONS}
                    -Wl,--entry,DllMain,--image-base,${TLS_DLL_BASE} -Wl,--out-implib,${TLS_OUTPUT}/tlsprobe.a
                    -o ${TLS_OUTPUT}/tlsprobe.dll ${LOADER_SOURCES}/tls_client.c -lkernel32
                DEPENDS ${LOADER_SOURCES}/tls_client.c VERBATIM)
            add_custom_command(OUTPUT ${TLS_OUTPUT}/client.exe
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector ${TLS_OPTIONS}
                    -Wl,--entry,raven_entry,--image-base,0x192000000
                    -o ${TLS_OUTPUT}/client.exe ${LOADER_SOURCES}/tls_client.c ${TLS_OUTPUT}/tlsprobe.a -lkernel32
                DEPENDS ${LOADER_SOURCES}/tls_client.c ${TLS_OUTPUT}/tlsprobe.a VERBATIM)
            list(APPEND TLS_FILES ${TLS_OUTPUT}/client.exe ${TLS_OUTPUT}/tlsprobe.dll)
        endforeach()
        add_custom_target(tls_pe_fixtures DEPENDS ${TLS_FILES})
        add_executable(tls_test nt/tls_test.cpp)
        target_link_libraries(tls_test PRIVATE raven_cpu)
        add_dependencies(tls_test tls_pe_fixtures raven-bootstrap)
        add_test(NAME native_static_tls COMMAND tls_test $<TARGET_FILE:raven-bootstrap> ${TLS_FIXTURES} ${TLS_FIXTURES}/aligned ${TLS_FIXTURES}/collision)
        set_tests_properties(native_static_tls PROPERTIES TIMEOUT 20)
        add_test(NAME native_static_tls_cli COMMAND raven --run-process --execution=native
            ${TLS_FIXTURES}/client.exe ${TLS_FIXTURES}/tlsprobe.dll)
        set_tests_properties(native_static_tls_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        add_test(NAME native_collision_cli COMMAND raven --run-process --execution=native
            ${TLS_FIXTURES}/collision/client.exe ${TLS_FIXTURES}/collision/tlsprobe.dll)
        set_tests_properties(native_collision_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        if(RAVEN_MINGW32)
            set(TLS32_FIXTURES ${TLS_FIXTURES}/x86)
            add_custom_command(OUTPUT ${TLS32_FIXTURES}/tlsprobe.dll ${TLS32_FIXTURES}/tlsprobe.a
                COMMAND ${CMAKE_COMMAND} -E make_directory ${TLS32_FIXTURES}
                COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -shared -fno-stack-protector -DRAVEN_TLS_DLL
                    -Wl,--entry,_DllMain@12,--image-base,0x19000000 -Wl,--out-implib,${TLS32_FIXTURES}/tlsprobe.a
                    -o ${TLS32_FIXTURES}/tlsprobe.dll ${LOADER_SOURCES}/tls_client.c -lkernel32
                DEPENDS ${LOADER_SOURCES}/tls_client.c VERBATIM)
            add_custom_command(OUTPUT ${TLS32_FIXTURES}/z-client.exe
                COMMAND ${RAVEN_MINGW32} -O2 -nostdlib -fno-stack-protector
                    -Wl,--entry,_raven_entry,--image-base,0x19200000
                    -o ${TLS32_FIXTURES}/z-client.exe ${LOADER_SOURCES}/tls_client.c ${TLS32_FIXTURES}/tlsprobe.a -lkernel32
                DEPENDS ${LOADER_SOURCES}/tls_client.c ${TLS32_FIXTURES}/tlsprobe.a VERBATIM)
            add_custom_target(tls32_pe_fixtures ALL DEPENDS ${TLS32_FIXTURES}/z-client.exe ${TLS32_FIXTURES}/tlsprobe.dll)
            add_test(NAME native_static_tls_x32 COMMAND raven --run-process --execution=native
                ${TLS32_FIXTURES}/z-client.exe ${TLS32_FIXTURES}/tlsprobe.dll)
            set_tests_properties(native_static_tls_x32 PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        endif()
        add_custom_command(OUTPUT ${MODULE_FIXTURES}/target.dll
            COMMAND ${CMAKE_COMMAND} -E make_directory ${MODULE_FIXTURES}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -shared -fno-stack-protector
                -Wl,--entry,0,--image-base,0x180000000 -o ${MODULE_FIXTURES}/target.dll
                ${LOADER_SOURCES}/target.c ${LOADER_SOURCES}/target.def
            DEPENDS ${LOADER_SOURCES}/target.c ${LOADER_SOURCES}/target.def VERBATIM)
        add_custom_command(OUTPUT ${MODULE_FIXTURES}/facade.dll ${MODULE_FIXTURES}/facade.a
            COMMAND ${CMAKE_COMMAND} -E make_directory ${MODULE_FIXTURES}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -shared -fno-stack-protector
                -Wl,--entry,0,--image-base,0x180100000 -Wl,--out-implib,${MODULE_FIXTURES}/facade.a
                -o ${MODULE_FIXTURES}/facade.dll ${LOADER_SOURCES}/target.c ${LOADER_SOURCES}/facade.def
            DEPENDS ${LOADER_SOURCES}/target.c ${LOADER_SOURCES}/facade.def VERBATIM)
        add_custom_command(OUTPUT ${MODULE_FIXTURES}/client.exe
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x188000000
                -o ${MODULE_FIXTURES}/client.exe ${CALLBACK_SOURCES}/module_api_client.c
                ${MODULE_FIXTURES}/facade.a -lkernel32
            DEPENDS ${CALLBACK_SOURCES}/module_api_client.c ${MODULE_FIXTURES}/facade.a VERBATIM)
        add_custom_target(module_api_pe_fixtures ALL DEPENDS ${MODULE_FIXTURES}/client.exe
            ${MODULE_FIXTURES}/facade.dll ${MODULE_FIXTURES}/target.dll)
        add_test(NAME native_module_api_cli COMMAND raven --run-process --execution=native
            ${MODULE_FIXTURES}/client.exe ${MODULE_FIXTURES}/facade.dll ${MODULE_FIXTURES}/target.dll)
        set_tests_properties(native_module_api_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        # A library loaded at run time whose exports forward to one that is not loaded yet.
        add_custom_command(OUTPUT ${MODULE_FIXTURES}/late_target.dll ${MODULE_FIXTURES}/late_facade.dll ${MODULE_FIXTURES}/late-forwarder.exe
            COMMAND ${CMAKE_COMMAND} -E make_directory ${MODULE_FIXTURES}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -shared -fno-stack-protector
                -Wl,--entry,0,--image-base,0x180200000 -o ${MODULE_FIXTURES}/late_target.dll
                ${LOADER_SOURCES}/target.c ${LOADER_SOURCES}/late_target.def
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -shared -fno-stack-protector
                -Wl,--entry,0,--image-base,0x180300000 -o ${MODULE_FIXTURES}/late_facade.dll
                ${LOADER_SOURCES}/target.c ${LOADER_SOURCES}/late_facade.def
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x188100000
                -o ${MODULE_FIXTURES}/late-forwarder.exe ${CALLBACK_SOURCES}/late_forwarder_client.c -lkernel32
            DEPENDS ${LOADER_SOURCES}/target.c ${LOADER_SOURCES}/late_target.def ${LOADER_SOURCES}/late_facade.def
                ${CALLBACK_SOURCES}/late_forwarder_client.c VERBATIM)
        add_custom_target(late_forwarder_fixtures ALL DEPENDS ${MODULE_FIXTURES}/late-forwarder.exe)
        add_test(NAME native_late_forwarder_cli COMMAND raven --run-process --execution=native ${MODULE_FIXTURES}/late-forwarder.exe)
        set_tests_properties(native_late_forwarder_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")

        set(LIFECYCLE_FIXTURES ${CMAKE_CURRENT_BINARY_DIR}/lifecycle-fixtures)
        add_custom_command(OUTPUT ${LIFECYCLE_FIXTURES}/base.dll ${LIFECYCLE_FIXTURES}/base.a
            COMMAND ${CMAKE_COMMAND} -E make_directory ${LIFECYCLE_FIXTURES}
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -shared -fno-stack-protector
                -Wl,--entry,DllMain,--image-base,0x18a000000 -Wl,--out-implib,${LIFECYCLE_FIXTURES}/base.a
                -o ${LIFECYCLE_FIXTURES}/base.dll ${LOADER_SOURCES}/lifecycle_base.c -lkernel32
            DEPENDS ${LOADER_SOURCES}/lifecycle_base.c VERBATIM)
        add_custom_command(OUTPUT ${LIFECYCLE_FIXTURES}/dependent.dll ${LIFECYCLE_FIXTURES}/dependent.a
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -shared -fno-stack-protector
                -Wl,--entry,DllMain,--image-base,0x18b000000 -Wl,--out-implib,${LIFECYCLE_FIXTURES}/dependent.a
                -o ${LIFECYCLE_FIXTURES}/dependent.dll ${LOADER_SOURCES}/lifecycle_dependent.c
                ${LIFECYCLE_FIXTURES}/base.a -lkernel32
            DEPENDS ${LOADER_SOURCES}/lifecycle_dependent.c ${LIFECYCLE_FIXTURES}/base.a VERBATIM)
        add_custom_command(OUTPUT ${LIFECYCLE_FIXTURES}/client.exe
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x18d000000
                -o ${LIFECYCLE_FIXTURES}/client.exe ${LOADER_SOURCES}/lifecycle_client.c
                ${LIFECYCLE_FIXTURES}/base.a ${LIFECYCLE_FIXTURES}/dependent.a -lkernel32
            DEPENDS ${LOADER_SOURCES}/lifecycle_client.c ${LIFECYCLE_FIXTURES}/base.a
                ${LIFECYCLE_FIXTURES}/dependent.a VERBATIM)
        set(REJECTION_FILES)
        foreach(REJECTION reject fault loop)
            if(REJECTION STREQUAL reject)
                set(REJECTION_MODE 1)
            elseif(REJECTION STREQUAL fault)
                set(REJECTION_MODE 2)
            else()
                set(REJECTION_MODE 3)
            endif()
            add_custom_command(OUTPUT ${LIFECYCLE_FIXTURES}/${REJECTION}.dll
                COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -shared -fno-stack-protector
                    -DRAVEN_LOADER_MODE=${REJECTION_MODE} -Wl,--entry,DllMain,--image-base,0x18c000000
                    -o ${LIFECYCLE_FIXTURES}/${REJECTION}.dll ${LOADER_SOURCES}/lifecycle_reject.c ${LIFECYCLE_FIXTURES}/base.a
                DEPENDS ${LOADER_SOURCES}/lifecycle_reject.c ${LIFECYCLE_FIXTURES}/base.a VERBATIM)
            list(APPEND REJECTION_FILES ${LIFECYCLE_FIXTURES}/${REJECTION}.dll)
        endforeach()
        add_custom_target(lifecycle_pe_fixtures DEPENDS ${LIFECYCLE_FIXTURES}/client.exe
            ${LIFECYCLE_FIXTURES}/base.dll ${LIFECYCLE_FIXTURES}/dependent.dll ${REJECTION_FILES})
        add_executable(loader_test nt/loader_test.cpp)
        target_link_libraries(loader_test PRIVATE raven_cpu)
        add_dependencies(loader_test lifecycle_pe_fixtures raven-bootstrap)
        add_test(NAME native_dll_lifecycle COMMAND loader_test $<TARGET_FILE:raven-bootstrap> ${LIFECYCLE_FIXTURES})
        set_tests_properties(native_dll_lifecycle PROPERTIES TIMEOUT 15)
        add_test(NAME native_dll_cli COMMAND raven --run-process --execution=native
            ${LIFECYCLE_FIXTURES}/client.exe ${LIFECYCLE_FIXTURES}/dependent.dll ${LIFECYCLE_FIXTURES}/base.dll)
        set_tests_properties(native_dll_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        add_custom_command(OUTPUT ${LIFECYCLE_FIXTURES}/forward.dll ${LIFECYCLE_FIXTURES}/forward.a ${LIFECYCLE_FIXTURES}/forward-client.exe
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -shared -fno-stack-protector
                -Wl,--entry,0,--image-base,0x1c7000000,--no-insert-timestamp
                -Wl,--out-implib,${LIFECYCLE_FIXTURES}/forward.a
                -o ${LIFECYCLE_FIXTURES}/forward.dll ${LOADER_SOURCES}/startup_forward.c ${LOADER_SOURCES}/startup_forward.def
            COMMAND ${RAVEN_MINGW64} -O2 -nostdlib -fno-stack-protector
                -Wl,--entry,raven_entry,--image-base,0x1c8000000,--no-insert-timestamp
                -o ${LIFECYCLE_FIXTURES}/forward-client.exe ${LOADER_SOURCES}/startup_forward_client.c ${LIFECYCLE_FIXTURES}/forward.a
            DEPENDS ${LOADER_SOURCES}/startup_forward.c ${LOADER_SOURCES}/startup_forward.def
                ${LOADER_SOURCES}/startup_forward_client.c VERBATIM)
        add_custom_target(startup_forward_fixture ALL DEPENDS ${LIFECYCLE_FIXTURES}/forward.dll ${LIFECYCLE_FIXTURES}/forward-client.exe)
        add_executable(dependencies_test nt/dependencies_test.cpp)
        target_link_libraries(dependencies_test PRIVATE raven_cpu)
        add_dependencies(dependencies_test lifecycle_pe_fixtures startup_forward_fixture raven-bootstrap)
        if(TARGET resource_pe32_fixture)
            add_dependencies(dependencies_test resource_pe32_fixture)
            add_test(NAME native_initial_dependency_contract COMMAND dependencies_test $<TARGET_FILE:raven-bootstrap>
                ${LIFECYCLE_FIXTURES} ${RESOURCE_FIXTURES}/client32.exe)
        else()
            add_test(NAME native_initial_dependency_contract COMMAND dependencies_test $<TARGET_FILE:raven-bootstrap> ${LIFECYCLE_FIXTURES})
        endif()
        add_test(NAME native_initial_dependency_cli COMMAND raven --run-process --execution=native ${LIFECYCLE_FIXTURES}/client.exe)
        add_test(NAME native_initial_forwarder_cli COMMAND raven --run-process --execution=native ${LIFECYCLE_FIXTURES}/forward-client.exe)
        add_test(NAME native_initial_dependency_prefer_local COMMAND dependencies_test $<TARGET_FILE:raven-bootstrap> ${LIFECYCLE_FIXTURES})
        set_tests_properties(native_initial_dependency_contract PROPERTIES TIMEOUT 15)
        set_tests_properties(native_initial_dependency_prefer_local PROPERTIES TIMEOUT 15 ENVIRONMENT RAVEN_PREFER_LOCAL_DLLS=1)
        set_tests_properties(native_initial_dependency_cli native_initial_forwarder_cli PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
        # Libraries a program loads start after the libraries they import, for 64-bit and 32-bit programs.
        foreach(width "" _x32)
            if(width STREQUAL "")
                set(order_compiler ${RAVEN_MINGW64})
                set(order_entry raven_entry)
                set(order_dll_entry DllMain)
            else()
                set(order_compiler ${RAVEN_MINGW32})
                set(order_entry _raven_entry)
                set(order_dll_entry _DllMain@12)
            endif()
            if(order_compiler)
                set(order_directory ${CMAKE_CURRENT_BINARY_DIR}/attach-order${width})
                set(order_flags -O2 -nostdlib -fno-stack-protector)
                add_custom_command(OUTPUT ${order_directory}/order-a.dll ${order_directory}/order-b.dll ${order_directory}/order-f.dll
                        ${order_directory}/order-root.dll ${order_directory}/client.exe
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${order_directory}
                    COMMAND ${order_compiler} ${order_flags} -shared -DRAVEN_ORDER_A
                        -Wl,--entry,${order_dll_entry},--no-insert-timestamp,--out-implib,${order_directory}/order-a.a
                        -o ${order_directory}/order-a.dll ${LOADER_SOURCES}/attach_order.c
                    COMMAND ${order_compiler} ${order_flags} -shared -DRAVEN_ORDER_B
                        -Wl,--entry,${order_dll_entry},--no-insert-timestamp,--out-implib,${order_directory}/order-b.a
                        -o ${order_directory}/order-b.dll ${LOADER_SOURCES}/attach_order.c ${order_directory}/order-a.a
                    COMMAND ${order_compiler} ${order_flags} -shared -DRAVEN_ORDER_F
                        -Wl,--entry,${order_dll_entry},--no-insert-timestamp,--out-implib,${order_directory}/order-f.a
                        -o ${order_directory}/order-f.dll ${LOADER_SOURCES}/attach_order.c ${LOADER_SOURCES}/attach_order_forward.def -lkernel32
                    # order-a.a, order-b.a, order-f.a: the root's import table names the libraries in that order.
                    COMMAND ${order_compiler} ${order_flags} -shared -DRAVEN_ORDER_ROOT -Wl,--entry,${order_dll_entry},--no-insert-timestamp
                        -o ${order_directory}/order-root.dll ${LOADER_SOURCES}/attach_order.c ${order_directory}/order-a.a ${order_directory}/order-b.a
                        ${order_directory}/order-f.a
                    COMMAND ${order_compiler} ${order_flags} -Wl,--entry,${order_entry},--no-insert-timestamp
                        -o ${order_directory}/client.exe ${LOADER_SOURCES}/attach_order.c -lkernel32
                    DEPENDS ${LOADER_SOURCES}/attach_order.c ${LOADER_SOURCES}/attach_order_forward.def VERBATIM)
                add_custom_target(attach_order${width}_fixture ALL DEPENDS ${order_directory}/order-root.dll ${order_directory}/client.exe)
                add_test(NAME native_attach_order${width} COMMAND raven --run-process --execution=native ${order_directory}/client.exe)
                set_tests_properties(native_attach_order${width} PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
            endif()
        endforeach()
    endif()
endif()

# A test that names no prefix gets one of its own in the build tree, so it neither reads the RAVEN_PREFIX of the shell that runs
# ctest nor writes into the user's default prefix.
get_property(native_tests DIRECTORY PROPERTY TESTS)
foreach(native_test IN LISTS native_tests)
    get_test_property(${native_test} ENVIRONMENT native_test_environment)
    if(NOT "${native_test_environment}" MATCHES "(^|;)RAVEN_PREFIX=")
        set_property(TEST ${native_test} APPEND PROPERTY ENVIRONMENT "RAVEN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/test-prefixes/${native_test}")
    endif()
endforeach()

# Every definition the host binaries were built with, one library per line. A release takes its host binaries from an older system,
# and comparing its list with this one stops a library that system lacks from leaving a feature out without a word.
function(raven_host_features target)
    get_property(listed GLOBAL PROPERTY RAVEN_HOST_FEATURE_TARGETS)
    if(NOT TARGET ${target} OR ${target} IN_LIST listed)
        return()
    endif()
    get_target_property(imported ${target} IMPORTED)
    get_target_property(type ${target} TYPE)
    if(imported OR type STREQUAL "INTERFACE_LIBRARY")
        return()
    endif()
    set_property(GLOBAL APPEND PROPERTY RAVEN_HOST_FEATURE_TARGETS ${target})
    get_target_property(linked ${target} LINK_LIBRARIES)
    foreach(library IN LISTS linked)
        raven_host_features(${library})
    endforeach()
endfunction()
raven_host_features(raven)
raven_host_features(raven-runtime)
get_property(host_feature_targets GLOBAL PROPERTY RAVEN_HOST_FEATURE_TARGETS)
list(SORT host_feature_targets)
set(host_features "")
foreach(target IN LISTS host_feature_targets)
    string(APPEND host_features "${target}: $<JOIN:$<TARGET_PROPERTY:${target},COMPILE_DEFINITIONS>, >\n")
endforeach()
file(GENERATE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/host-features.txt CONTENT "${host_features}")
# The components built here, one path a line under this build directory, which scripts/package-native.py ships beside the runtime.
get_property(runtime_components GLOBAL PROPERTY RAVEN_RUNTIME_COMPONENTS)
set(runtime_component_lines "")
foreach(component IN LISTS runtime_components)
    file(RELATIVE_PATH component ${CMAKE_CURRENT_BINARY_DIR} ${component})
    string(APPEND runtime_component_lines "${component}\n")
endforeach()
file(GENERATE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/runtime-components.txt CONTENT "${runtime_component_lines}")

# A run has no time limit of its own; the suite's runs end after five seconds unless a test gives its own limit (see RAVEN_TIMEOUT_MS
# in main.cpp), and the scripts a test starts pass the same limit to theirs. A Vulkan test runs on lavapipe where there is no GPU,
# whose instance can take seconds to come up on a loaded machine: its run gets the test's own budget, less the time to report.
get_property(raven_tests DIRECTORY PROPERTY TESTS)
foreach(raven_test IN LISTS raven_tests)
    set(raven_test_limit 5000)
    if(raven_test MATCHES "^native_vulkan_")
        get_test_property(${raven_test} TIMEOUT raven_test_budget)
        if(raven_test_budget AND raven_test_budget GREATER 10)
            math(EXPR raven_test_limit "(${raven_test_budget} - 5) * 1000")
        endif()
    endif()
    set_property(TEST ${raven_test} APPEND PROPERTY ENVIRONMENT RAVEN_TIMEOUT_MS=${raven_test_limit})
endforeach()
