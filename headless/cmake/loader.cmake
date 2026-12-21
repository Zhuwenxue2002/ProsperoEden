# SPDX-License-Identifier: GPL-3.0-or-later
# Where a game's code is loaded: at a random offset, or at the one the game's seed gives
# (load_address.h). Upstream takes the seed from its RNG seed setting, which also seeds the
# random numbers a game is given; the port's seed fixes the offset alone.
# With the A32 fastmem window the offset moves in 16 KiB steps over the same range: upstream
# places code at any 4 KiB offset below 16 MiB, which leaves three of four layouts with every
# module page out of 16 KiB phase with its backing, and module chunks could not alias.
file(READ "${PROJECT_SOURCE_DIR}/src/core/loader/deconstructed_rom_directory.cpp" aslr_source)
set(aslr_old "((::Settings::values.rng_seed_enabled.GetValue()\n        ? ::Settings::values.rng_seed.GetValue() : Common::Random::Random64(0)) << 12) & 0xfff000;")
if(EDEN_A32_FASTMEM)
    set(aslr_steps "<< 14) & 0xffc000")
else()
    set(aslr_steps "<< 12) & 0xfff000")
endif()
eden_replace_exact(aslr_source deconstructed_rom_directory.cpp 1
    "${aslr_old}" "((::Eden::code_seed.load() >= 0 ? static_cast<u64>(::Eden::code_seed.load())\n        : Common::Random::Random64(0)) ${aslr_steps};")
write_derived("${PORT_BUILD_DIR}/deconstructed_rom_directory.cpp"
    "#include \"${EDEN_PORT_DIR}/load_address.h\"\n${aslr_source}")
eden_source_override(core loader/deconstructed_rom_directory.cpp "${PORT_BUILD_DIR}/deconstructed_rom_directory.cpp")
# GetPseudoDeviceId read the seed through the control data without checking that there is
# any (a game without control data, such as a homebrew NRO): seed 0 then, as for other
# NACP fields Eden defaults when the metadata is missing.
file(READ "${PROJECT_SOURCE_DIR}/src/core/hle/service/am/service/application_functions.cpp" app_functions_source)
set(app_functions_old "    auto const seed = res.first->raw.seed_for_pseudo_device_id;")
eden_patch(app_functions_source "${app_functions_old}"
    "    auto const seed = res.first != nullptr ? res.first->raw.seed_for_pseudo_device_id : u64_le{0};"
    "Pinned GetPseudoDeviceId changed")
write_derived("${PORT_BUILD_DIR}/application_functions.cpp" "${app_functions_source}")
eden_source_override(core hle/service/am/service/application_functions.cpp "${PORT_BUILD_DIR}/application_functions.cpp")

# Load() already resolves the ID into its per-load parameters. Reuse it for
# overrides instead of reading again into an uninitialized persistent field.
file(READ "${PROJECT_SOURCE_DIR}/src/core/core.cpp" system_source)
foreach(header game_settings.h launch_timestamp_cache.h)
    string(REPLACE "#include \"${header}\"" "#include \"core/${header}\"" system_source "${system_source}")
endforeach()
eden_replace_exact(system_source core.cpp 1 "    u64 program_id;\n\n" "")
eden_replace_exact(system_source core.cpp 1
    "        if (app_loader->ReadProgramId(program_id) != Loader::ResultStatus::Success) {\n            LOG_ERROR(Core, \"Failed to find program id for ROM\");\n        }\n\n" "")
eden_replace_exact(system_source core.cpp 1
    "GameSettings::LoadOverrides(program_id," "GameSettings::LoadOverrides(params.program_id,")
# Join callbacks before their service-owned targets can be destroyed.
set(old_audio_shutdown "        stop_event.request_stop();")
eden_patch(system_source "${old_audio_shutdown}"
    "        if (audio_core) audio_core->Shutdown();\n${old_audio_shutdown}"
    "Pinned service shutdown changed; review audio callback lifetime.")
# Kernel intrusive lists refer into DeviceMemory even during failed Load unwind.
# Declare the backing first so reverse member destruction releases it last.
eden_replace_exact(system_source core.cpp 1 "    std::optional<Core::DeviceMemory> device_memory;\n" "")
eden_replace_exact(system_source core.cpp 1 "    Kernel::KernelCore kernel;"
    "    std::optional<Core::DeviceMemory> device_memory;\n    Kernel::KernelCore kernel;")
if(PS5_NATIVE)
    foreach(stage "gpu_core->NotifyShutdown();" "if (audio_core) audio_core->Shutdown();" "kernel.SuspendEmulation(true);" "kernel.CloseServices();" "kernel.ShutdownCores();" "services.reset();" "gpu_core.reset();" "cpu_manager.Shutdown();" "kernel.Shutdown();")
        string(REPLACE ";" "" stage_label "${stage}")
        string(REPLACE "${stage}" "${stage}\n        ::Eden::ReportStep(\"shutdown\", \"Completed ${stage_label}\");" system_source "${system_source}")
    endforeach()
    string(PREPEND system_source "#include \"${EDEN_PORT_DIR}/diagnostics.h\"\n")
endif()
# Failed Load still owns a Process wrapper whose destructor touches the kernel.
# Destroy it before kernel.Shutdown tears down its mutexes (every failure path).
eden_replace_exact(system_source core.cpp 3 "            ShutdownMainProcess();\n            return"
    "            process.reset();\n            ShutdownMainProcess();\n            return")
write_derived("${PORT_BUILD_DIR}/core.cpp" "${system_source}")
# The PS5 heap is bounded: avoid allocating/decompressing an executable merely
# to calculate its layout, and avoid vector growth duplicating a large BSS image.
if(PS5_NATIVE)
    file(READ "${PROJECT_SOURCE_DIR}/src/core/loader/nso.cpp" nso_source)
    set(old_nso_image "    Kernel::CodeSet codeset;\n    codeset.memory.resize(module_start + last_segment_it->location + last_segment_it->size);")
    set(new_nso_image [=[    const u64 initialized_size = module_start + u64(last_segment_it->location) + u64(last_segment_it->size);
    const u64 argument_size = should_pass_arguments && !Settings::values.program_args.GetValue().empty()
        ? NSO_ARGUMENT_DATA_ALLOCATION_SIZE : 0;
    const u64 final_size = (initialized_size + argument_size + u64(last_segment_it->bss_size) + 0xFFF) & ~u64(0xFFF);
    if (!final_size || final_size > UINT32_MAX) return std::nullopt;
    for (size_t i = 0; i < nso_header.segments.size(); ++i) {
        const auto& segment = nso_header.segments[i];
        const u64 stored_size = nso_header.IsSegmentCompressed(i)
            ? u64(nso_header.segments_compressed_size[i]) : u64(segment.size);
        if ((nso_header.IsSegmentCompressed(i) && (stored_size > INT32_MAX || u64(segment.size) > INT32_MAX)) ||
            u64(segment.offset) + stored_size > nso_file.GetSize() ||
            module_start + u64(segment.location) + u64(segment.size) > initialized_size)
            return std::nullopt;
    }
    // PS5 uses Dynarmic, not NCE: a layout query needs no executable bytes.
#ifdef HAS_NCE
#error Review PS5 NSO layout-only loading before enabling NCE
#endif
    if (!load_into_process) return load_base + final_size;
    std::fprintf(stderr, "[ProsperoEden] NSO %s image_bytes=%llu bss_bytes=%u\n",
                 nso_file.GetName().c_str(), static_cast<unsigned long long>(final_size),
                 static_cast<unsigned>(last_segment_it->bss_size));
    Kernel::CodeSet codeset;
    const auto name = nso_file.GetName();
    // A mod's patch changes code and data, which are here whole; only a dump wants the BSS too.
    const bool patched = pm && pm->HasNSOPatch(nso_header.build_id, name);
    const bool full_image = pm && Settings::values.dump_nso;
    // BSS belongs in guest memory, not a second almost-2-GiB heap buffer.
    codeset.memory.reserve(full_image ? final_size : initialized_size + argument_size);
    codeset.memory.resize(initialized_size);]=])
    eden_patch(nso_source "${old_nso_image}" "${new_nso_image}"
        "Pinned NSO loader changed")
    eden_replace_exact(nso_source nso.cpp 1
        "    codeset.memory.resize(image_size);" "    if (full_image) codeset.memory.resize(image_size);")
    eden_replace_exact(nso_source nso.cpp 1
        "    const auto name = nso_file.GetName();\n    if (pm && (pm->HasNSOPatch(nso_header.build_id, name) || Settings::values.dump_nso)) {"
        "    if (patched || full_image) {")
    eden_replace_exact(nso_source nso.cpp 1 "    // Load codeset for current process"
        [=[    // Initialize BSS and page padding directly, including reused guest pages.
    if (codeset.memory.size() < image_size &&
        !process.GetMemory().ZeroBlock(load_base + codeset.memory.size(), image_size - codeset.memory.size()))
        return std::nullopt;

    // Load codeset for current process]=])
    set(old_nso_decode [=[        std::vector<u8> decompressed_size(std::ranges::max_element(nso_header.segments, [](auto const& a, auto const& b) {
            return a.size < b.size;
        })->size);]=])
    eden_replace_exact(nso_source nso.cpp 1 "${old_nso_decode}" "")
    eden_replace_exact(nso_source nso.cpp 1
        "            nso_file.Read(compressed_data.data(), nso_header.segments_compressed_size[i], nso_header.segments[i].offset);"
        [=[            auto* destination = codeset.memory.data() + module_start + nso_header.segments[i].location;
            if (!nso_header.IsSegmentCompressed(i)) {
                if (nso_file.Read(destination, nso_header.segments[i].size, nso_header.segments[i].offset) != nso_header.segments[i].size) return std::nullopt;
            } else if (nso_file.Read(compressed_data.data(), nso_header.segments_compressed_size[i], nso_header.segments[i].offset) != nso_header.segments_compressed_size[i]) return std::nullopt;]=])
    # A segment is decoded where it belongs (read there directly when it is not compressed), and
    # a segment that does not decode ends the load instead of the app.
    set(old_nso_segment [=[            if (nso_header.IsSegmentCompressed(i)) {
                if (nso_header.IsZBICCompressed()) {
                    // ZBIC compression
                    const int r = Common::Compression::DecompressDataZBIC(
                        std::span<u8>{decompressed_size}.first(nso_header.segments[i].size),
                        std::span<const u8>{compressed_data}.first(nso_header.segments_compressed_size[i])
                    );
                    ASSERT(r > 0);
                } else {
                    // LZ4 compression
                    int r = Common::Compression::DecompressDataLZ4(
                        decompressed_size.data(),
                        nso_header.segments[i].size,
                        compressed_data.data(),
                        nso_header.segments_compressed_size[i]
                    );
                    ASSERT(r == int(nso_header.segments[i].size));
                }

                std::memcpy(
                    codeset.memory.data() + module_start + nso_header.segments[i].location,
                    decompressed_size.data(),
                    nso_header.segments[i].size
                );
            } else {
                // Not compressed
                std::memcpy(
                    codeset.memory.data() + module_start + nso_header.segments[i].location,
                    compressed_data.data(),
                    nso_header.segments[i].size
                );
            }
]=])
    eden_patch(nso_source "${old_nso_segment}" [=[            if (nso_header.IsSegmentCompressed(i)) {
                if (nso_header.IsZBICCompressed()) {
                    const int r = Common::Compression::DecompressDataZBIC(
                        std::span<u8>{destination, nso_header.segments[i].size},
                        std::span<const u8>{compressed_data}.first(nso_header.segments_compressed_size[i]));
                    if (r <= 0) return std::nullopt;
                } else {
                    const int r = Common::Compression::DecompressDataLZ4(destination, nso_header.segments[i].size,
                        compressed_data.data(), nso_header.segments_compressed_size[i]);
                    if (r != int(nso_header.segments[i].size)) return std::nullopt;
                }
            }
]=]
        "Pinned NSO segment decoding changed")
    # Cheats address the game's main module. Eden registers a cheat list for every module that
    # has one, and the last registration wins: a cheat file without a build ID in its name
    # (mods/<title ID>/cheat_<name>.txt) matches every module, so its cheats were applied
    # against the last module loaded (sdk) and changed nothing in the game.
    set(old_nso_cheats [=[        auto cheat_list = pm->CreateCheatList(nso_header.build_id);
        if (!cheat_list.cheats.empty()) {
            system.RegisterCheatList(process, std::move(cheat_list), nso_header.build_id, load_base,
                                     image_size);
        }]=])
    set(new_nso_cheats [=[        auto cheat_list = pm->CreateCheatList(nso_header.build_id);
        if (name == "main") {
            // The build ID a cheat file for this version of the game is named after.
            char build[17]{};
            for (int i = 0; i < 8; ++i)
                std::snprintf(build + i * 2, 3, "%02X", static_cast<unsigned>(nso_header.build_id[i]));
            std::fprintf(stderr, "[ProsperoEden] cheats: %zu entries for main (build ID %s) at %#llx (%llu bytes)\n",
                         cheat_list.cheats.size(), build, static_cast<unsigned long long>(load_base),
                         static_cast<unsigned long long>(image_size));
        }
        if (name == "main" && !cheat_list.cheats.empty()) {
            system.RegisterCheatList(process, std::move(cheat_list), nso_header.build_id, load_base,
                                     image_size);
        }]=])
    eden_patch(nso_source "${old_nso_cheats}" "${new_nso_cheats}"
        "Pinned NSO cheat registration changed")
    string(PREPEND nso_source "#include <cstdio>\n")
    write_derived("${PORT_BUILD_DIR}/nso.cpp" "${nso_source}")
    eden_source_override(core loader/nso.cpp "${PORT_BUILD_DIR}/nso.cpp")
endif()
eden_source_override(core core.cpp "${PORT_BUILD_DIR}/core.cpp")

# The builder's vectors own every context through serialization. Parent links
# only navigate that live tree; owning them creates parent/child cycles.
file(READ "${PROJECT_SOURCE_DIR}/src/core/file_sys/fsmitm_romfsbuild.cpp" romfs_source)
# Both file and directory entries borrow their parent from the build context.
eden_replace_exact(romfs_source fsmitm_romfsbuild.cpp 2
    "    std::shared_ptr<RomFSBuildDirectoryContext> parent;"
    "    RomFSBuildDirectoryContext* parent = nullptr;")
eden_replace_exact(romfs_source fsmitm_romfsbuild.cpp 2
    "parent = std::move(parent_dir_ctx);" "parent = parent_dir_ctx.get();")
# Break sibling/child chains while the vectors still own every node. Otherwise
# releasing a wide directory recursively destroys its siblings on the FS stack.
eden_replace_exact(romfs_source fsmitm_romfsbuild.cpp 1 "RomFSBuildContext::~RomFSBuildContext() = default;"
    "RomFSBuildContext::~RomFSBuildContext() {
    for (auto& file : files) file->sibling.reset();
    for (auto& dir : directories) {
        dir->child.reset();
        dir->sibling.reset();
        dir->file.reset();
    }
}")
write_derived("${PORT_BUILD_DIR}/fsmitm_romfsbuild.cpp" "${romfs_source}")
eden_source_override(core file_sys/fsmitm_romfsbuild.cpp "${PORT_BUILD_DIR}/fsmitm_romfsbuild.cpp")

# Mods (headless/mods.h). Eden's .pchtxt reader takes every line as a record or a flag: the
# credits at the end of a real patch file then wrote over the start of the game's code. Only
# records and known flags are read here.
file(READ "${PROJECT_SOURCE_DIR}/src/core/file_sys/ips_layer.cpp" ips_source)
set(ips_escape_begin "static IPSwitchRecord EscapeStringSequences(std::string_view sv) {")
set(ips_escape_end "void IPSwitchCompiler::Parse(")
set(ips_escape [=[// A patch record is its offset in hex digits, blanks, then the value: an even number of hex digits or
// quoted text. Patch files also carry credits and links after their records; the reference tool
// skips those, and reading them as records wrote stray bytes over the start of the game's code.
static bool IsPatchRecord(std::string_view line) {
    std::size_t at = 0;
    while (at < line.size() && std::isxdigit(static_cast<unsigned char>(line[at]))) ++at;
    if (at == 0 || at > 16 || at == line.size() || (line[at] != ' ' && line[at] != '\t')) return false;
    while (at < line.size() && (line[at] == ' ' || line[at] == '\t')) ++at;
    if (at == line.size()) return false;
    if (line[at] == '"' || line[at] == '\'') return true;
    const std::size_t value = at;
    while (at < line.size() && std::isxdigit(static_cast<unsigned char>(line[at]))) ++at;
    return at == line.size() && (at - value) % 2 == 0;
}

// The flags a patch file may carry. An author's "@name" in the credits is not one: taken by its
// second letter alone it could end the file early, flip the byte order or replace the build ID.
static bool IsPatchFlag(std::string_view line) {
    static constexpr std::string_view kFlags[] = {"@nsobid-", "@stop", "@enabled", "@disabled", "@flag ",
                                                  "@little-endian", "@big-endian"};
    for (const std::string_view flag : kFlags) {
        bool same = line.size() >= flag.size();
        for (std::size_t i = 0; same && i < flag.size(); ++i)
            same = std::tolower(static_cast<unsigned char>(line[i])) == flag[i];
        if (same) return true;
    }
    return false;
}

static IPSwitchRecord EscapeStringSequences(std::string_view sv) {
    IPSwitchRecord r{};
    for (auto it = sv.cbegin(); it < sv.cend(); ) {
        if (*it == '\\' && it + 1 < sv.cend()) {
            switch (it[1]) {
            case 'a': r.data.push_back('\a'); break;
            case 'b': r.data.push_back('\b'); break;
            case 'e': r.data.push_back('\x1b'); break;
            case 'f': r.data.push_back('\f'); break;
            case 'n': r.data.push_back('\n'); break;
            case 'r': r.data.push_back('\r'); break;
            case 't': r.data.push_back('\t'); break;
            case 'v': r.data.push_back('\v'); break;
            default: r.data.push_back(static_cast<uint8_t>(it[1])); break;
            }
            it += 2;
        } else {
            r.data.push_back(static_cast<uint8_t>(*it));
            ++it;
        }
    }
    return r;
}

]=])
eden_replace_block(ips_source "${ips_escape_begin}" "${ips_escape_end}" "${ips_escape}")
eden_patch(ips_source "        if (line.size() > 2 && line[0] == '@') {\n            switch (line[1]) {"
    "        if (line.size() > 2 && line[0] == '@') {\n            if (!IsPatchFlag(line)) return true;\n            switch (line[1]) {")
eden_patch(ips_source "        } else if (patches.empty()) {\n            LOG_WARNING(Loader, \"Invalid line not in a patch {}\", line);"
    [=[        } else if (!IsPatchRecord(line)) {
            // Credits, links, anything that is not a record.
        } else if (patches.empty()) {
            LOG_WARNING(Loader, "Invalid line not in a patch {}", line);]=])
write_derived("${PORT_BUILD_DIR}/ips_layer.cpp" "${ips_source}")
# The patch manager: a missing mod root must never enter its sorting and dereference loops, and an
# .ips patch is named after the build ID in either case.
file(READ "${PROJECT_SOURCE_DIR}/src/core/file_sys/patch_manager.cpp" patch_source)
eden_patch(patch_source "std::vector<VirtualDir> patch_dirs = {sdmc_load_dir};"
    "std::vector<VirtualDir> patch_dirs;\n    if (sdmc_load_dir) patch_dirs.push_back(sdmc_load_dir);")
eden_patch(patch_source
    "    std::vector<VirtualDir> patch_dirs = load_dir->GetSubdirectories();\n    if (std::find(disabled.cbegin(), disabled.cend(), \"SDMC\") == disabled.cend()) {"
    "    std::vector<VirtualDir> patch_dirs;\n    if (load_dir != nullptr) patch_dirs = load_dir->GetSubdirectories();\n    if (sdmc_load_dir != nullptr && std::find(disabled.cbegin(), disabled.cend(), \"SDMC\") == disabled.cend()) {")
eden_patch(patch_source
    "const auto this_build_id = std::format(\"{:0<64}\", name.substr(0, name.find('.')));"
    "const auto this_build_id = std::format(\"{:0<64}\", Common::ToUpper(name.substr(0, name.find('.'))));")
# A game without a mods folder is the usual case here, not an error to log for each of its modules.
eden_patch(patch_source "        LOG_ERROR(Loader, \"Cannot load mods for invalid title_id={:016X}\", title_id);\n" "")
# Cheats chosen one by one (headless/cheats.h): each mod's cheat list, from its folder or from a
# loose cheat file, goes into the game's with the cheats that were not chosen switched off.
eden_patch(patch_source "out.Append(std::move(*res));"
    "Eden::Cheats::AppendList(out, std::move(*res), subdir->GetName());")
eden_patch(patch_source "out.Append(std::move(*lower_res));"
    "Eden::Cheats::AppendList(out, std::move(*lower_res), subdir->GetName());")
eden_patch(patch_source "out.Append(parser.Parse(std::string_view(reinterpret_cast<const char*>(data.data()), data.size())));"
    "Eden::Cheats::AppendList(out, parser.Parse(std::string_view(reinterpret_cast<const char*>(data.data()), data.size())), name);")
string(PREPEND patch_source "#include \"${EDEN_PORT_DIR}/cheats.h\"\n")
write_derived("${PORT_BUILD_DIR}/patch_manager.cpp" "${patch_source}")
eden_source_override(core file_sys/ips_layer.cpp "${PORT_BUILD_DIR}/ips_layer.cpp")
eden_source_override(core file_sys/patch_manager.cpp "${PORT_BUILD_DIR}/patch_manager.cpp")
