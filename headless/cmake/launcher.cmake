# SPDX-License-Identifier: GPL-3.0-or-later
# Source lists and per-file flags for the native launcher and its update helper.
set(launcher_dir "${EDEN_PORT_DIR}/prosperoeden")
target_sources(eden-headless PRIVATE
    "${launcher_dir}/runtime_shims.cpp"
    "${launcher_dir}/radio_input.c")
target_include_directories(eden-headless PRIVATE "${launcher_dir}" "${PORT_ROOT}/third_party")
if(EDEN_PS5_OPENGL)
    # Only the Eden bridges can import Eden modules. The UI, Lua and download
    # implementations use ordinary headers and can compile without clang-scan-deps.
    set(launcher_views
        "${launcher_dir}/pe/audio/mixer.cpp"
        "${launcher_dir}/pe/audio/sounds.cpp"
        "${launcher_dir}/pe/audio/wav.cpp"
        "${launcher_dir}/pe/core/strings.cpp"
        "${launcher_dir}/pe/gfx/bidi.cpp"
        "${launcher_dir}/pe/gfx/draw_list.cpp"
        "${launcher_dir}/pe/gfx/font.cpp"
        "${launcher_dir}/pe/gfx/gl_batch.cpp"
        "${launcher_dir}/pe/gfx/gl_program.cpp"
        "${launcher_dir}/pe/gfx/harfbuzz.cpp"
        "${launcher_dir}/pe/gfx/image.cpp"
        "${launcher_dir}/pe/gfx/system_fonts.cpp"
        "${launcher_dir}/pe/platform/audio_out.cpp"
        "${launcher_dir}/pe/platform/display_egl.cpp"
        "${launcher_dir}/pe/ui/browse.cpp"
        "${launcher_dir}/pe/ui/game_options.cpp"
        "${launcher_dir}/pe/ui/profiles.cpp"
        "${launcher_dir}/pe/ui/remote.cpp"
        "${launcher_dir}/pe/ui/save_sync.cpp"
        "${launcher_dir}/pe/ui/pairing.cpp"
        "${launcher_dir}/pe/ui/multiplayer.cpp"
        "${launcher_dir}/pe/ui/qr_code.cpp"
        "${launcher_dir}/pe/ui/update.cpp"
        "${launcher_dir}/pe/ui/home.cpp"
        "${launcher_dir}/pe/ui/launcher.cpp"
        "${launcher_dir}/pe/ui/library.cpp"
        "${launcher_dir}/pe/ui/settings.cpp"
        "${launcher_dir}/pe/ui/shell.cpp"
        "${launcher_dir}/pe/ui/textures.cpp"
        "${launcher_dir}/pe/ui/theme.cpp"
        "${launcher_dir}/pe/ui/theme_kit.cpp"
        "${launcher_dir}/pe/ui/widgets.cpp"
        "${launcher_dir}/pe/ui/runtime_launcher.cpp"
        "${launcher_dir}/pe/ui/launcher_updates.cpp")
    set(launcher_sources
        "${EDEN_PORT_DIR}/multiplayer_directory.cpp"
        "${launcher_dir}/frontend.cpp"
        "${launcher_dir}/eden_services.cpp"
        "${launcher_dir}/eden_platform.cpp"
        "${launcher_dir}/eden_saves.cpp"
        "${launcher_dir}/eden_settings.cpp"
        ${launcher_views})
    # The launcher's themes start from the theme recipes of the UI kit (ps5-homebrew-ui), fetched
    # at its pinned commit: its theme table is compiled in, and seen by theme_kit.cpp alone.
    set(ui_kit "${PORT_ROOT}/.deps/ps5-homebrew-ui-aed286b8/src")
    if(NOT EXISTS "${ui_kit}/ui/theme.cpp")
        message(FATAL_ERROR "Missing the UI kit's theme table in ${ui_kit}; run make deps")
    endif()
    list(APPEND launcher_sources "${ui_kit}/ui/theme.cpp")
    set_source_files_properties("${ui_kit}/ui/theme.cpp" "${launcher_dir}/pe/ui/theme_kit.cpp"
        PROPERTIES INCLUDE_DIRECTORIES "${ui_kit}")
    set(launcher_lua_dir "${PORT_ROOT}/third_party/lua")
    file(GLOB launcher_lua_sources CONFIGURE_DEPENDS "${launcher_lua_dir}/*.c")
    list(FILTER launcher_lua_sources EXCLUDE REGEX "/(lua|luac|linit|liolib|loslib|loadlib|ldblib)\\.c$")
    set_source_files_properties(${launcher_lua_sources} PROPERTIES LANGUAGE CXX
        COMPILE_OPTIONS "-w;-include;${launcher_lua_dir}/runtime_api.hpp")
    target_include_directories(eden-headless PRIVATE "${launcher_lua_dir}")
    target_sources(eden-headless PRIVATE ${launcher_sources} ${launcher_lua_sources})
    # Download sources and their queue (remote/remote.h), with their backends (remote/source.h,
    # backends.h) and the console's FTP server that writes the files (remote/ftp.h); their
    # HTTP (remote/http.c) is linked into the update check's object below, with its libcurl.
    set(remote_sources
        "${EDEN_PORT_DIR}/remote/remote.cpp"
        "${EDEN_PORT_DIR}/remote/backends.cpp"
        "${EDEN_PORT_DIR}/remote/ftp.cpp"
        "${EDEN_PORT_DIR}/remote/stream_check.cpp"
        "${EDEN_PORT_DIR}/remote/save_archive.cpp"
        "${EDEN_PORT_DIR}/remote/save_backup.cpp"
        "${EDEN_PORT_DIR}/remote/save_sync.cpp"
        "${EDEN_PORT_DIR}/remote/romm/romm_client.cpp"
        "${EDEN_PORT_DIR}/remote/romm/romm_saves.cpp"
        "${EDEN_PORT_DIR}/remote/romm/romm_source.cpp")
    target_sources(eden-headless PRIVATE ${remote_sources})
    set_source_files_properties(${launcher_views} ${launcher_lua_sources} ${remote_sources}
        "${ui_kit}/ui/theme.cpp" PROPERTIES CXX_SCAN_FOR_MODULES OFF)
    # The save data's zips (remote/save_archive.h): miniz, as the self-update helper has it.
    add_library(prosperoeden-miniz STATIC
        "${PORT_ROOT}/third_party/miniz/miniz.c"
        "${PORT_ROOT}/third_party/miniz/miniz_tdef.c"
        "${PORT_ROOT}/third_party/miniz/miniz_tinfl.c"
        "${PORT_ROOT}/third_party/miniz/miniz_zip.c")
    target_include_directories(prosperoeden-miniz PUBLIC "${PORT_ROOT}/third_party/miniz")
    target_compile_options(prosperoeden-miniz PRIVATE -w)
    target_link_libraries(eden-headless PRIVATE prosperoeden-miniz)
    # Their MD5 is OpenSSL's (linked below for the update check), as is the SHA-256 a
    # download's contents are checked with (remote/stream_check.h). Its include folder, for
    # these files only: the prefix it is in has older FFmpeg headers as well.
    set_source_files_properties("${launcher_dir}/pe/ui/launcher_updates.cpp" "${EDEN_PORT_DIR}/remote/save_archive.cpp"
        "${EDEN_PORT_DIR}/remote/stream_check.cpp"
        PROPERTIES INCLUDE_DIRECTORIES "${OPENSSL_INCLUDE_DIR}")
    # The update check (update_notice.h). Its network side is the boilerplate's
    # update_check.c and console_curl.c with libcurl and libpsl from the pinned PacBrew
    # prefix that already supplies OpenSSL and zlib (zstd is Eden's own). They are linked
    # into one object first, and what console_curl.c puts in place of libc for libcurl
    # (name lookup, fcntl on sockets, a few more functions) gets a name of its own there
    # (console_curl_getaddrinfo, ...): the emulator's network and file code keeps the
    # functions it had, so the update check changes nothing else. The boilerplate wraps
    # fcntl for the whole program (--wrap=fcntl); here only this object's calls go
    # through the wrapper.
    get_filename_component(update_libraries "${OPENSSL_SSL_LIBRARY}" DIRECTORY)
    if(NOT EXISTS "${update_libraries}/libcurl.a" OR NOT EXISTS "${update_libraries}/libpsl.a")
        message(FATAL_ERROR "libcurl is missing from the PacBrew prefix (${update_libraries}): run make deps")
    endif()
    find_program(UPDATE_CHECK_LINKER NAMES ld.lld-21 ld.lld REQUIRED)
    find_program(UPDATE_CHECK_OBJCOPY NAMES llvm-objcopy-18 llvm-objcopy REQUIRED)
    add_library(update-check OBJECT
        "${EDEN_PORT_DIR}/update_check/update_check.c"
        "${EDEN_PORT_DIR}/update_check/console_curl.c"
        "${EDEN_PORT_DIR}/update_check/self_update.c"
        "${EDEN_PORT_DIR}/update_check/self_update_ps5.c"
        "${EDEN_PORT_DIR}/update_check/self_update_sha256.c"
        "${EDEN_PORT_DIR}/remote/http.c")
    target_include_directories(update-check PRIVATE "${OPENSSL_INCLUDE_DIR}" "${EDEN_PORT_DIR}/update_check")
    # The kit uses ProsperoEden's application storage paths
    # (update_notice.cpp gives them).
    target_compile_definitions(update-check PRIVATE CURL_STATICLIB=1
        "SELF_UPDATE_HELPER_PATH=eden_self_update_path(0)"
        "SELF_UPDATE_PARAM_PATH=eden_self_update_path(1)"
        "SELF_UPDATE_SEQUENCE_PATH=eden_self_update_path(2)")
    set_source_files_properties("${EDEN_PORT_DIR}/update_check/self_update_ps5.c"
        PROPERTIES COMPILE_OPTIONS "-include;${EDEN_PORT_DIR}/update_check/eden_paths.h")
    # Every function console_curl.c defines under a libc name.
    set(update_own
        getaddrinfo freeaddrinfo gai_strerror gethostbyname getnameinfo fnmatch getpwuid_r
        _setjmp _longjmp openlog closelog dladdr if_nametoindex pipe2 recvmmsg sendmmsg
        popen pclose isatty mkstemp gmtime_r ZSTD_trace_compress_begin
        ZSTD_trace_compress_end ZSTD_trace_decompress_begin ZSTD_trace_decompress_end)
    set(update_rename --redefine-sym fcntl=__wrap_fcntl --redefine-sym __real_fcntl=fcntl)
    foreach(name IN LISTS update_own)
        list(APPEND update_rename --redefine-sym "${name}=console_curl_${name}")
    endforeach()
    set(update_object "${CMAKE_CURRENT_BINARY_DIR}/update-check.o")
    add_custom_command(OUTPUT "${update_object}"
        COMMAND "${UPDATE_CHECK_LINKER}" -r -o "${update_object}.all"
            "$<TARGET_OBJECTS:update-check>"
            "${update_libraries}/libcurl.a" "${update_libraries}/libpsl.a"
        COMMAND "${UPDATE_CHECK_OBJCOPY}" ${update_rename}
            "${update_object}.all" "${update_object}"
        DEPENDS update-check "$<TARGET_OBJECTS:update-check>"
            "${update_libraries}/libcurl.a" "${update_libraries}/libpsl.a"
        COMMAND_EXPAND_LISTS VERBATIM)
    set_source_files_properties("${update_object}" PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    target_sources(eden-headless PRIVATE "${EDEN_PORT_DIR}/update_notice.cpp" "${update_object}")
    target_link_libraries(eden-headless PRIVATE
        "${OPENSSL_SSL_LIBRARY}" "${OPENSSL_CRYPTO_LIBRARY}" "${ZLIB_LIBRARY}")
    # The launcher calls OpenGL by name (the SDK's headers), not through glad.
    set(launcher_definitions "GL_GLEXT_PROTOTYPES=1")
    if(EXISTS "${EDEN_PORT_DIR}/ryujinx_saves.h")
        list(APPEND launcher_definitions "EDEN_SAVE_IMPORT=1")
    endif()
    set_source_files_properties(${launcher_sources}
        PROPERTIES COMPILE_DEFINITIONS "${launcher_definitions}")
    # Text in the scripts the baked font lacks: the console's own fonts, shaped by HarfBuzz
    # (a pinned source release, tools/deps.json) and drawn through stb_truetype.
    set(harfbuzz_dir "${PORT_ROOT}/.deps/harfbuzz-15.2.0/src")
    if(NOT EXISTS "${harfbuzz_dir}/harfbuzz.cc")
        message(FATAL_ERROR "HarfBuzz is missing (${harfbuzz_dir}): run make deps")
    endif()
    set_source_files_properties(
        "${launcher_dir}/pe/gfx/system_fonts.cpp" "${launcher_dir}/pe/gfx/harfbuzz.cpp"
        PROPERTIES INCLUDE_DIRECTORIES "${harfbuzz_dir};${PORT_ROOT}/tools/launcher/stb")
    # HarfBuzz is not ours to tidy: its warnings are off.
    set_source_files_properties("${launcher_dir}/pe/gfx/harfbuzz.cpp" PROPERTIES COMPILE_OPTIONS "-w")
else()
    target_sources(eden-headless PRIVATE "${launcher_dir}/frontend_stub.cpp")
endif()
target_link_libraries(eden-headless PRIVATE eden-metadata)
