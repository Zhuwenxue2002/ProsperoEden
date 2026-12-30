// SPDX-License-Identifier: GPL-3.0-or-later
// Run the app updater with regular directories, an in-memory conversation
// and a synthetic release. Only rename failures are injected.
#include "self_update_helper/files.hpp"
#include "self_update_helper/updater.hpp"
#include "storage_io.h"
#include "update_check/self_update_protocol.h"
#include "update_check/self_update_sha256.h"
#include <miniz/miniz.h>

#include <algorithm>
#include <cassert>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <thread>

namespace {
namespace fs = std::filesystem;
using Eden::Storage::ReadOrEmpty;
using Eden::Storage::Replace;
const std::string app = "drive/apps/PE";
const std::string work = "drive/self-update/PPSA99008";
const std::string kept = "previous/PPSA99008-backup";
const std::string config = "data/config/launcher.json";
const std::string descriptor = R"({"supports":"v0,v1","api_major":1,"api_minor":1,"capabilities":["draw","load"]})";
enum class Failure { none, place, restore, external, save };
Failure failure{};
int placed{};

std::string Param(const std::string& version) {
    return R"({"titleId":"PPSA99008","contentVersion":")" + version + R"("})";
}

std::string Request(const std::string& extra = {}, const std::string& command = "apply") {
    mz_zip_archive zip{};
    assert(mz_zip_writer_init_file(&zip, "release.zip", 0));
    const auto add = [&](const std::string& name, const std::string& data) {
        const auto path = "PPSA99008/" + name;
        assert(mz_zip_writer_add_mem(&zip, path.c_str(), data.data(), data.size(), MZ_BEST_SPEED));
    };
    add("sce_sys/param.json", Param("01.000.002"));
    add("eboot.bin", "new");
    add("launcher-runtime.json", descriptor);
    if (!extra.empty()) add(extra, "extra");
    assert(mz_zip_writer_finalize_archive(&zip) && mz_zip_writer_end(&zip));
    const auto bytes = ReadOrEmpty("release.zip");
    assert(!bytes.empty() && bytes.size() <= SELF_UPDATE_PIECE);
    self_update_sha256 hash{};
    unsigned char digest[32];
    char hex[65];
    self_update_sha256_start(&hash);
    self_update_sha256_add(&hash, bytes.data(), bytes.size());
    self_update_sha256_finish(&hash, digest);
    self_update_sha256_hex(digest, hex);
    std::string input = SELF_UPDATE_MAGIC "\nupdate\nPPSA99008\n01.000.001\n01.000.002\n";
    input += std::to_string(bytes.size()) + "\n" + hex + "\nPE\nv2\n";
    for (unsigned shift = 0; shift < 32; shift += 8)
        input += static_cast<char>((bytes.size() >> shift) & 0xff);
    return input + bytes + std::string(4, '\0') + command + "\n";
}

std::string Run(const std::string& request, int expected, Failure fail = Failure::none,
                std::uint64_t space = 1ull << 30) {
    failure = fail;
    placed = 0;
    self_update::Environment env;
    env.roots = {"drive/apps"};
    env.drives = {"drive"};
    env.sandboxes = "sandboxes";
    env.registered.clear();
    env.previous = "previous";
    env.launcher_data = "data";
    env.space = [space](const auto&, auto& bytes) { bytes = space; return true; };
    env.sleep = [](unsigned) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); };
    env.exit_wait_ms = 0;
    std::string output;
    self_update::Io io;
    // The detached listener owns the rest of its input even on early return.
    io.read = [request, offset = std::size_t{}](void* dst, std::size_t count) mutable {
        count = std::min({count, request.size() - offset, std::size_t{17}});
        std::memcpy(dst, request.data() + offset, count);
        offset += count;
        return static_cast<long>(count);
    };
    io.write = [&](const void* src, std::size_t count) {
        output.append(static_cast<const char*>(src), count);
        return static_cast<long>(count);
    };
    const int status = self_update::run(env, io);
    if (status != expected) std::fprintf(stderr, "Update: %s\n", output.c_str());
    assert(status == expected);
    failure = Failure::none;
    assert(ReadOrEmpty(app + "/assets/player") == "preserve");
    return output;
}
} // namespace

extern "C" int __real_rename(const char*, const char*);
extern "C" int __wrap_rename(const char* source, const char* destination) {
    const std::string_view from(source);
    if ((failure == Failure::external || failure == Failure::save) && from == work + "/backup") {
        errno = EXDEV;
        return -1;
    }
    if (((failure == Failure::place || failure == Failure::restore) &&
         from.starts_with(work + "/staged/") && ++placed == 2) ||
        (failure == Failure::restore && from == work + "/backup/eboot.bin") ||
        (failure == Failure::save && from == kept + ".copying")) {
        errno = EIO;
        return -1;
    }
    return __real_rename(source, destination);
}

int main() {
    for (const std::string folder : {"drive/apps/PE/sce_sys", "drive/apps/PE/assets",
                                    "data/config", "data/launchers/menu", "previous/PPSA99008-backup",
                                    "sandboxes", "preserve/PPSA99008"})
        fs::create_directories(folder);
    assert(Replace(app + "/sce_sys/param.json", Param("01.000.001")));
    assert(Replace(app + "/assets/player", "preserve") && Replace(app + "/eboot.bin", "old"));
    assert(Replace(kept + "/eboot.bin", "oldest"));
    const auto request = Request();
    fs::create_directory_symlink("../preserve", "drive/self-update");
    Run(request, 1);
    assert(fs::exists("preserve/PPSA99008"));
    fs::remove("drive/self-update");
    Run(Request("../bad"), 1);
    std::string deep;
    for (int i = 0; i < 32; ++i) deep += "d/";
    Run(Request(deep + "file"), 1);
    Run(request, 1, Failure::none, 32u << 20);
    Run(Request("", "cancel"), 1);
    assert(!fs::exists(work) && ReadOrEmpty(app + "/eboot.bin") == "old");

    assert(Replace(config, "{"));
    Run(request, 1);
    assert(Replace(config, R"({"selected":"menu"})"));
    const std::string manifest = "data/launchers/menu/manifest.json";
    assert(Replace(manifest, R"({"host_contract":"v1","api":{"major":1,"min_minor":2}})"));
    Run(request, 1);
    assert(Replace(manifest, R"({"host_contract":"v1","required_capabilities":["unknown"]})"));
    Run(request, 1);
    assert(Replace(manifest, R"({"host_contract":"v1","api":{"major":1},"required_capabilities":["load","draw"]})"));
    fs::create_directory("sandboxes/PPSA99008_000");
    Run(request, 1);
    fs::remove("sandboxes/PPSA99008_000");

    Run(request, 1, Failure::place);
    assert(placed == 2 && !fs::exists(work) && !fs::exists(app + "/launcher-runtime.json"));
    assert(ReadOrEmpty(app + "/eboot.bin") == "old");
    Run(request, 1, Failure::restore);
    assert(ReadOrEmpty(work + "/backup/eboot.bin") == "old");
    assert(Run(request, 1).find("previous update") != std::string::npos);
    assert(ReadOrEmpty(work + "/backup/eboot.bin") == "old");
    fs::rename(work + "/backup/eboot.bin", app + "/eboot.bin");
    fs::remove_all(work);

    for (auto fail : {Failure::save, Failure::external, Failure::none}) {
        assert(Replace(app + "/sce_sys/param.json", Param("01.000.001")));
        assert(Replace(app + "/eboot.bin", "old"));
        Run(request, 0, fail);
        assert(ReadOrEmpty(app + "/eboot.bin") == "new");
        for (const auto& entry : fs::recursive_directory_iterator(app)) {
            if (entry.path().string().starts_with(app + "/assets")) continue;
            assert((entry.status().permissions() & fs::perms::all) == fs::perms::all);
        }
        if (fail == Failure::save) {
            assert(ReadOrEmpty(kept + "/eboot.bin") == "oldest");
            assert(ReadOrEmpty(work + "/backup/eboot.bin") == "old");
            fs::remove_all(work);
        } else {
            assert(!fs::exists(work) && ReadOrEmpty(kept + "/eboot.bin") == "old");
        }
    }
    std::puts("App updates: extraction, launcher compatibility, cancellation, rollback and backup rotation PASS");
}
