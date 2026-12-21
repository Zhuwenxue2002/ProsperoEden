# SPDX-License-Identifier: GPL-3.0-or-later
if(PS5_NATIVE)
    target_compile_definitions(libzstd_static PRIVATE ZSTD_TRACE=0)
    # The native title cannot chdir. Set the shared path manager's data root
    # directly so every core/log/cache path remains inside its writable mount.
    file(READ "${PROJECT_SOURCE_DIR}/src/common/fs/path_util.cpp" paths_source)
    eden_replace_exact(paths_source path_util.cpp 1 "#else\n        eden_path = GetCurrentDir() / PORTABLE_DIR;"
        [=[#elif defined(PS5_NATIVE)
        eden_path = Eden::UserDir();
        eden_path_cache = eden_path / CACHE_DIR;
        eden_path_config = eden_path / CONFIG_DIR;
#else
        eden_path = GetCurrentDir() / PORTABLE_DIR;]=])
    eden_replace_exact(paths_source path_util.cpp 1 "#else\n        // In Ryujinx's infinite wisdom"
        "#elif defined(PS5_NATIVE)\n        GenerateLegacyPath(EmuPath::RyujinxDir, eden_path / RYUJINX_DIR);\n#else\n        // In Ryujinx's infinite wisdom")
    # Eden's user folder follows the storage layout (storage_paths.h: /data/prosperoeden/user with
    # filesystem access, the sandbox's download0 without).
    eden_replace_exact(paths_source path_util.cpp 1
        "module;\n" "module;\n#include \"${EDEN_PORT_DIR}/storage_paths.h\"\n")
    write_derived("${PORT_BUILD_DIR}/path_util.cpp" "${paths_source}")
    file(READ "${PROJECT_SOURCE_DIR}/src/common/thread/thread.cpp" thread_source)
    string(REPLACE "void SetCurrentThreadName(const char* name) {"
        "void SetCurrentThreadName(const char* name) {\n    ::Eden::Performance::RegisterWorker(name);" thread_source "${thread_source}")
    string(REPLACE "module;\n" "module;\n#include \"${EDEN_PORT_DIR}/performance.h\"\n" thread_source "${thread_source}")
    write_derived("${PORT_BUILD_DIR}/thread.cpp" "${thread_source}")
    eden_source_override(common thread/thread.cpp "${PORT_BUILD_DIR}/thread.cpp")
    # PS5 advertises invariant TSC but no CPUID leaf0x15. The original fallback
    # was inside that leaf's branch, leaving frequency zero on this hardware.
    file(READ "${PROJECT_SOURCE_DIR}/src/common/cpu_features.cpp" features_source)
    set(old_tsc_fallback "        } else {\n            caps.tsc_frequency = X64::EstimateRDTSCFrequency();\n        }")
    eden_patch(features_source "${old_tsc_fallback}" "        }"
        "Pinned TSC frequency detection changed")
    eden_replace_exact(features_source cpu_features.cpp 1 "    if (max_std_fn >= 0x16) {"
        "    if (caps.invariant_tsc && caps.tsc_frequency < 1'000'000'000ULL) {\n        caps.tsc_frequency = X64::EstimateRDTSCFrequency();\n    }\n\n    if (max_std_fn >= 0x16) {")
    write_derived("${PORT_BUILD_DIR}/cpu_features.cpp" "${features_source}")
    eden_source_override(common cpu_features.cpp "${PORT_BUILD_DIR}/cpu_features.cpp")
    file(READ "${PROJECT_SOURCE_DIR}/src/common/fs/fs.cpp" fs_source)
    # Both directory traversal loops use the native iterator.
    eden_replace_exact(fs_source fs.cpp 2 "fs::directory_iterator(path, ec)" "Eden::ReadNativeDirectory(path, ec)")
    eden_replace_exact(fs_source fs.cpp 1
        "module;\n" "module;\n#include \"${EDEN_PORT_DIR}/native_directory.h\"\n")
    write_derived("${PORT_BUILD_DIR}/fs.cpp" "${fs_source}")
    eden_source_override(common fs/fs.cpp "${PORT_BUILD_DIR}/fs.cpp")
    eden_source_override(common fs/path_util.cpp "${PORT_BUILD_DIR}/path_util.cpp")
    # The console SDK's libc++ cannot format the hydrocarbon module's enum types through
    # std::format (the host libc++ can): log the numeric values instead.
    file(READ "${PROJECT_SOURCE_DIR}/src/common/net/net.cpp" net_source)
    # common.net is a named module now; the old net.h include no longer exists.
    # The two download paths log both the error and the HTTP status.
    eden_replace_exact(net_source net.cpp 2 "res.error()" "static_cast<int>(res.error())")
    eden_replace_exact(net_source net.cpp 2 "res->status_code, url" "static_cast<int>(res->status_code), url")
    write_derived("${PORT_BUILD_DIR}/net.cpp" "${net_source}")
    eden_source_override(common net/net.cpp "${PORT_BUILD_DIR}/net.cpp")
    # Prefer this build's matching decoder headers over the C dependency
    # bundle's older FFmpeg headers exposed through OpenSSL's include root.
    target_include_directories(video_core BEFORE PRIVATE "${FFmpeg_INCLUDE_DIR}")
    # Generated override headers must win for quoted includes inside the port's own headers
    # and sources; -iquote is searched before all -I directories (and before -isystem).
    target_compile_options(video_core PRIVATE "-iquote${PORT_BUILD_DIR}/include")
    # Same for the core target's generated header overrides (server_manager.h etc.).
    target_compile_options(core PRIVATE "-iquote${PORT_BUILD_DIR}/include")
    # Generated video_core headers (window_adapt_pass.h, vk_blit_screen.h, renderer_vulkan.h)
    # are included by absolute path from the generated adapters (prepare-vulkan-port.py);
    # source headers still include the source tree's own declarations.
    # The older SDK omits DCCP's IP protocol name (wire value 33, also used by
    # Service::Sockets::Protocol). socket() still decides runtime support.
    # Keep immutable firmware outside the small writable title-data quota.
    file(READ "${PROJECT_SOURCE_DIR}/src/core/file_sys/bis_factory.h" bis_header)
    eden_replace_exact(bis_header bis_factory.h 1
        "VirtualDir dump_root);" "VirtualDir dump_root, VirtualDir firmware_root = {});")
    write_derived("${PORT_BUILD_DIR}/include/core/file_sys/bis_factory.h" "${bis_header}")
    file(READ "${PROJECT_SOURCE_DIR}/src/core/file_sys/bis_factory.cpp" bis_source)
    eden_replace_exact(bis_source bis_factory.cpp 1
        "VirtualDir dump_root_)" "VirtualDir dump_root_, VirtualDir firmware_root)")
    eden_replace_exact(bis_source bis_factory.cpp 1
        "GetOrCreateDirectoryRelative(nand_root, \"/system/Contents/registered\")"
        "firmware_root ? std::move(firmware_root) : GetOrCreateDirectoryRelative(nand_root, \"/system/Contents/registered\")")
    # A game's mods folder is the player's (headless/mods.h): found whatever the case of its name,
    # and never created here (Eden makes one for every game that starts).
    eden_patch(bis_source
        "    return GetOrCreateDirectoryRelative(load_root, std::format(\"/{:016X}\", title_id));\n}\n\nVirtualDir BISFactory::GetModificationDumpRoot"
        [=[    const auto wanted = std::format("{:016X}", title_id);
    VirtualDir shared;
    if (load_root != nullptr)
        for (const auto& folder : load_root->GetSubdirectories())
            if (Common::ToUpper(folder->GetName()) == wanted) shared = folder;
    // With the game's own folder's mods and the cheats/ folders' cheats (game_folder_vfs.h).
    return Eden::GameFolderMods::Root(std::move(shared), title_id, wanted);
}

VirtualDir BISFactory::GetModificationDumpRoot]=])
    # game_folder_vfs.h pulls settings_store.h (nlohmann/json, <ranges>): after the module imports,
    # so the imported common.container headers are parsed first (no zip_view duplicate).
    eden_replace_exact(bis_source bis_factory.cpp 1
        "import common.fs;" "import common.fs;\nimport common;\n#include \"${EDEN_PORT_DIR}/game_folder_vfs.h\"")
    write_derived("${PORT_BUILD_DIR}/bis_factory.cpp" "${bis_source}")
    eden_source_override(core file_sys/bis_factory.cpp "${PORT_BUILD_DIR}/bis_factory.cpp")
    file(READ "${PROJECT_SOURCE_DIR}/src/core/hle/service/filesystem/filesystem.cpp" fs_service)
    eden_replace_exact(fs_service filesystem.cpp 1
        "nand_directory, std::move(load_directory), std::move(dump_directory));"
        "nand_directory, std::move(load_directory), std::move(dump_directory), vfs.OpenDirectory(Eden::AssetsPath(\"firmware\"), FileSys::OpenMode::Read));")
    # Firmware lives in the player's game files folder (Settings > Game files, assets_dir.h).
    set(fs_service "#include \"${EDEN_PORT_DIR}/assets_dir.h\"
${fs_service}")
    write_derived("${PORT_BUILD_DIR}/filesystem.cpp" "${fs_service}")
    eden_source_override(core hle/service/filesystem/filesystem.cpp "${PORT_BUILD_DIR}/filesystem.cpp")
    file(READ "${MULTIPLAYER_OUTPUT}/socket_network.cpp" network_source)
    string(REPLACE "namespace Network {" "namespace Network {\n#ifndef IPPROTO_DCCP\nconstexpr int IPPROTO_DCCP = 33;\n#endif" network_source "${network_source}")
    # Native pipes can be created but fail their first byte write with ENOMEM.
    # Preserve Eden's poll/write/read wakeup design using a local socket pair.
    set(native_network_init [=[
void Initialize() {
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, interrupt_pipe_fd) != 0)
        throw std::runtime_error("Native wakeup socketpair failed");
    try {
        unsigned char value = 0x5a, received = 0;
        errno = 0;
        const auto written = send(interrupt_pipe_fd[1], &value, 1, MSG_DONTWAIT);
        const int write_error = errno;
        errno = 0;
        const auto count = recv(interrupt_pipe_fd[0], &received, 1, MSG_DONTWAIT);
        const int read_error = errno;
        std::printf("EDEN_SOCKET_PRIME write=%lld write_errno=%d read=%lld read_errno=%d value=%u\n",
            static_cast<long long>(written), write_error, static_cast<long long>(count), read_error, received);
        if (written != 1 || count != 1 || received != value)
            throw std::runtime_error("Native wakeup socketpair initialization failed");
    } catch (...) {
        for (int& fd : interrupt_pipe_fd) { close(fd); fd = -1; }
        throw;
    }
}

]=])
    eden_replace_block(network_source "void Initialize() {\n    if (pipe("
        "void Finalize() {\n    if (interrupt_pipe_fd" "${native_network_init}")
    set(native_interrupt [=[
    errno = 0;
    const auto written = send(interrupt_pipe_fd[1], &value, sizeof(value), MSG_DONTWAIT);
    const int write_error = errno;
    // A full nonblocking stream already has a pending wakeup for poll().
    if (written == -1 && (write_error == EAGAIN || write_error == EWOULDBLOCK)) return;
    if (written != 1) std::fprintf(stderr, "EDEN_SOCKET_INTERRUPT result=%lld errno=%d\n",
        static_cast<long long>(written), write_error);
    ASSERT(written == 1);
]=])
    string(REPLACE "    ASSERT(write(interrupt_pipe_fd[1], &value, sizeof(value)) == 1);" "${native_interrupt}" network_source "${network_source}")
    string(REPLACE "ssize_t ret = read(interrupt_pipe_fd[0], &value, sizeof(value));" "ssize_t ret = recv(interrupt_pipe_fd[0], &value, sizeof(value), MSG_DONTWAIT);" network_source "${network_source}")
    string(PREPEND network_source "#include <cstdio>\n#include <stdexcept>\n")
    write_derived("${PORT_BUILD_DIR}/network.cpp" "${network_source}")
    eden_source_override(core "${MULTIPLAYER_OUTPUT}/socket_network.cpp" "${PORT_BUILD_DIR}/network.cpp")
    # Reuse the getifaddrs path instead of newer BSD route-format helpers.
    # Keep its existing zero-gateway fallback; PS5 route discovery is unqualified.
    file(READ "${MULTIPLAYER_OUTPUT}/network_interface.cpp" interfaces_source)
    string(REPLACE "defined(__linux__) || defined(__ANDROID__)" "defined(__linux__) || defined(__ANDROID__) || defined(__FreeBSD__)" interfaces_source "${interfaces_source}")
    string(REPLACE "defined(__ANDROID__) || defined(__linux__)" "defined(__ANDROID__) || defined(__linux__) || defined(__FreeBSD__)" interfaces_source "${interfaces_source}")
    string(REPLACE "#ifdef __ANDROID__" "#if defined(__ANDROID__) || defined(__FreeBSD__)" interfaces_source "${interfaces_source}")
    write_derived("${PORT_BUILD_DIR}/network_interface.cpp" "${interfaces_source}")
    eden_source_override(core "${MULTIPLAYER_OUTPUT}/network_interface.cpp" "${PORT_BUILD_DIR}/network_interface.cpp")
    # Eden only uses Boost.Process v1's header-only async_pipe. Its unused v2
    # library assumes newer FreeBSD process APIs than the PS5 SDK supplies.
    foreach(property LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
        get_target_property(libraries core ${property})
        list(REMOVE_ITEM libraries Boost::process)
        set_property(TARGET core PROPERTY ${property} "${libraries}")
    endforeach()
    target_include_directories(core PRIVATE "$<TARGET_PROPERTY:boost_process,INTERFACE_INCLUDE_DIRECTORIES>")
    target_link_libraries(core PRIVATE "$<TARGET_PROPERTY:boost_process,INTERFACE_LINK_LIBRARIES>")
    set(native_template "${PORT_ROOT}/../ps5-native-app-boilerplate")
    set(heap_source "${PORT_ROOT}/third_party/app_heap.c")
    file(SHA256 "${heap_source}" heap_hash)
    if(NOT heap_hash STREQUAL "df61acb51502c3b75c4fda62859c42eac6d19a6690f9b68c0e2dfbf20ae72c0f")
        message(FATAL_ERROR "The shared heap changed since G6; qualify it before using it here.")
    endif()
    # The heap may grow to 3 GiB: with guest cores 1/2 at 192 MiB of code, a large game's
    # blocks (~0.5 KiB of metadata each) once exhausted 2 GiB. That is its address range, not its
    # memory: the heap commits 128 MiB pieces as allocations need them (heap_arenas.inc), because
    # everything the CPU holds comes out of the 12 GiB it shares with the GPU. Taken whole at
    # start, guest RAM, a dense page table, this heap and the A64 code caches were 8.6 GiB of it.
    file(READ "${heap_source}" heap)
    string(REPLACE "128 MiB" "3072 MiB" heap "${heap}")
    string(REPLACE "(128u * 1024u * 1024u)" "(3072u * 1024u * 1024u)" heap "${heap}")
    string(REPLACE "#include <sys/mman.h>" "#include <sys/mman.h>\nvoid *eden_heap_pages(size_t);\nvoid eden_heap_pages_free(void *, size_t);" heap "${heap}")
    string(REPLACE "mmap(NULL, PS5_OPENGL_HEAP_SIZE, PROT_READ | PROT_WRITE,\n                    MAP_PRIVATE | MAP_ANON, -1, 0)" "eden_heap_pages(PS5_OPENGL_HEAP_SIZE)" heap "${heap}")
    string(REPLACE "if (base == MAP_FAILED)" "if (base == NULL)" heap "${heap}")
    string(REPLACE "munmap(base, PS5_OPENGL_HEAP_SIZE)" "eden_heap_pages_free(base, PS5_OPENGL_HEAP_SIZE)" heap "${heap}")
    string(REPLACE "\"PS5-OpenGL\"" "\"Eden-headless\"" heap "${heap}")
    # Replace the single-mspace wrappers with per-thread arenas over the same heap
    # (headless/heap_arenas.inc). The shared source above stays pinned/unchanged.
    option(EDEN_HEAP_ARENAS "Per-thread arenas inside the owned heap" ON)
    if(EDEN_HEAP_ARENAS)
        file(READ "${EDEN_PORT_DIR}/heap_arenas.inc" heap_arenas)
        eden_replace_block(heap "static int ps5_heap_ready(void) {"
            "void ps5_opengl_heap_stats_print(unsigned iteration) {" "${heap_arenas}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${EDEN_PORT_DIR}/heap_arenas.inc")
    endif()
    option(EDEN_HEAP_GUARD "Development trailing heap corruption guards" OFF)
    if(EDEN_HEAP_GUARD)
        string(REPLACE "static atomic_int ps5_heap_state;"
            "#include \"${EDEN_PORT_DIR}/heap_guard.h\"\nstatic atomic_int ps5_heap_state;" heap "${heap}")
    endif()
    write_derived("${PORT_BUILD_DIR}/app_heap.c" "${heap}")
    set(eden_app_crt "${native_template}/tooling/native/app_crt.cpp")
    if(EDEN_PS5_VULKAN AND EDEN_VULKAN_DRIVER STREQUAL "RADV")
        file(READ "${eden_app_crt}" radv_crt)
        eden_patch(radv_crt "extern \"C\" void _init()\n{"
            "extern \"C\" void ps5_fp_ieee();\nextern \"C\" void _init()\n{\n    ps5_fp_ieee();"
            "Native CRT initialization changed; review IEEE startup placement")
        set(eden_app_crt "${PORT_BUILD_DIR}/radv_app_crt.cpp")
        write_derived("${eden_app_crt}" "${radv_crt}")
    endif()
    add_executable(eden-headless "${EDEN_PORT_DIR}/main.cpp" "${PORT_ROOT}/src/aligned_alloc.c"
        "${EDEN_PORT_DIR}/heap_pages.cpp" "${EDEN_PORT_DIR}/performance.cpp"
        "${EDEN_PORT_DIR}/crash_report.cpp" "${EDEN_PORT_DIR}/stop_limit.cpp"
        "${eden_app_crt}" "${PORT_ROOT}/src/lifecycle.c" "${PORT_ROOT}/src/direct_memory.c"
        "${PORT_BUILD_DIR}/app_heap.c")
    target_compile_definitions(eden-headless PRIVATE PS5_NATIVE=1)
    set_property(TARGET eden-headless APPEND PROPERTY LINK_DEPENDS
        "${PORT_ROOT}/tools/link-headless-native.sh" "${PORT_ROOT}/tools/unwind.ld"
        "${PORT_ROOT}/tools/app-symbols.map")
    if(EDEN_PS5_VULKAN AND EDEN_VULKAN_DRIVER STREQUAL "RADV")
        set_property(TARGET eden-headless APPEND PROPERTY LINK_DEPENDS
            "${PORT_ROOT}/tools/radv-link-eden.sh"
            "${PORT_ROOT}/../mihawk-vulkan-review/tools/radv-link.sh")
    endif()
    target_compile_definitions(common PRIVATE PS5_NATIVE=1)
else()
    add_executable(eden-headless "${EDEN_PORT_DIR}/main.cpp" "${PORT_ROOT}/src/aligned_alloc.c"
        "${EDEN_PORT_DIR}/stop_limit.cpp")
    target_link_options(eden-headless PRIVATE -Wl,--wrap=aligned_alloc)
endif()
