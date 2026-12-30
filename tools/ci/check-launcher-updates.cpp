// SPDX-License-Identifier: GPL-3.0-or-later
// A real update transaction in a temporary data root. Only transport is simulated.
#include "pe/ui/launcher_updates.hpp"
#include "pe/ui/runtime_lua.hpp"
#include "pe/ui/runtime_keyboard.hpp"
#include "remote/http.h"
#include "storage_io.h"

#include <miniz.h>
#include <openssl/evp.h>

#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <future>
#include <thread>

extern "C" int remote_http_get(const remote_http_request*, remote_http_result*) {
    assert(false && "Unexpected network request");
    return -1;
}

namespace {
using namespace pe::ui::launcher_updates;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
using Eden::Storage::ReadOrEmpty;
using Eden::Storage::Replace;

const std::string root = "update-test";
const std::string id = "sample";
const std::string live = root + "/launchers/" + id;
const std::string base = root + "/launcher-updates";
const std::string backup = base + "/backups/" + id;
const std::string work = base + "/work/" + id;
const std::string journal = base + "/transactions/" + id + ".json";
const std::string config = root + "/config/launcher-updates.json";
const std::string feed_url = "https://launcher.invalid/feed.json";
const std::string zip_url = "https://launcher.invalid/sample.zip";

Json Manifest(const std::string& version) {
    return {{"schema", 1}, {"id", id}, {"version", version}, {"host_contract", kHostContract},
            {"api", {{"major", kApiMajor}}}, {"state_schema", 1}, {"assets", Json::object()},
            {"font", "font"}, {"entry", "main.lua"}, {"updates", {{"feed", feed_url}}}};
}

std::string Version(const std::string& dir) {
    return Json::parse(ReadOrEmpty(dir + "/manifest.json")).at("version").get<std::string>();
}

void Wait(Manager& manager, const std::string& phase) {
    const auto end = std::chrono::steady_clock::now() + 15s;
    while (manager.busy()) {
        assert(std::chrono::steady_clock::now() < end);
        std::this_thread::sleep_for(1ms);
    }
    manager.poll();
    const auto status = manager.status(id);
    if (status.at("phase") != phase) std::fprintf(stderr, "Launcher update: %s\n", status.dump().c_str());
    assert(status.at("phase") == phase);
}

void CheckRuntimeKeyboard() {
    using Keyboard = pe::ui::RuntimeKeyboard;
    using Answer = std::optional<std::string>;
    Keyboard keyboard;
    Keyboard::State first, second;
    const auto drain = [&](Keyboard::State& active) {
        const auto end = std::chrono::steady_clock::now() + 5s;
        while (keyboard.busy()) {
            keyboard.poll(&active);
            assert(std::chrono::steady_clock::now() < end);
            std::this_thread::sleep_for(1ms);
        }
    };
    const auto answer = [](const std::atomic<bool>&) { return Answer{"first pack"}; };
    keyboard.open(first, answer);
    drain(first);
    assert(first.status.at("text") == "first pack" && second.status == Json({{"ready",false}}));
    keyboard.retire(first);
    assert(!first.status.contains("text"));

    std::promise<void> entered, release;
    keyboard.open(first, [&](const std::atomic<bool>& stop) {
        entered.set_value();
        assert(release.get_future().wait_for(5s) == std::future_status::ready);
        assert(stop);
        return Answer{"late answer"};
    });
    assert(entered.get_future().wait_for(5s) == std::future_status::ready);
    keyboard.retire(first);
    release.set_value();
    drain(second);
    assert(!first.status.contains("text") && !second.status.contains("text"));
    keyboard.open(second, answer);
    keyboard.cancel();
    drain(second);
    assert(second.status.at("cancelled") == true && second.status.at("text") == "");
    keyboard.open(second, [](const std::atomic<bool>& stop) {
        assert(!stop);
        return Answer{"next answer"};
    });
    drain(second);
    assert(second.status.at("text") == "next answer");
    std::puts("Runtime keyboard: pack isolation, cancellation, late replies and reopen PASS");
}

struct Server {
    std::string archive, feed;
    std::promise<void> started, resume;
    bool pause{};

    void Publish(const std::string& script) {
        mz_zip_archive zip{};
        assert(mz_zip_writer_init_file(&zip, "sample.zip", 0));
        const auto add = [&](const std::string& path, const std::string& data) {
            assert(mz_zip_writer_add_mem(&zip, (id + "/" + path).c_str(), data.data(), data.size(), MZ_BEST_SPEED));
        };
        add("manifest.json", Manifest("1.1.0").dump());
        add("main.lua", script);
        add("font", "font-data");
        assert(mz_zip_writer_finalize_archive(&zip) && mz_zip_writer_end(&zip));
        archive = ReadOrEmpty("sample.zip");
        unsigned char hash[EVP_MAX_MD_SIZE]{};
        unsigned size = 0;
        assert(EVP_Digest(archive.data(), archive.size(), hash, &size, EVP_sha256(), nullptr) == 1 && size == 32);
        std::string hex;
        for (unsigned i = 0; i < size; ++i) {
            char byte[3];
            std::snprintf(byte, sizeof(byte), "%02x", hash[i]);
            hex += byte;
        }
        Json release = Manifest("1.1.0");
        release.update({{"bytes", archive.size()}, {"url", zip_url}, {"sha256", hex}});
        feed = Json({{"schema", 1}, {"id", id}, {"releases", Json::array({release})}}).dump();
    }

    Fetch Transport() {
        return [this](const std::string& url, std::size_t limit, const Sink& sink, const std::atomic<bool>& cancel) {
            assert(url == feed_url || url == zip_url);
            if (pause && url == zip_url) {
                started.set_value();
                assert(resume.get_future().wait_for(10s) == std::future_status::ready);
                assert(cancel);
                return;
            }
            const auto& data = url == feed_url ? feed : archive;
            assert(data.size() <= limit && sink(data.data(), data.size()));
        };
    }
};
} // namespace

int main() {
    CheckRuntimeKeyboard();
    fs::create_directories(live);
    assert(Replace(live + "/manifest.json", Manifest("1.0.0").dump()));
    assert(Replace(live + "/main.lua", "return {}"));
    assert(Replace(live + "/font", std::string(65537, 'a')));
    Host host;
    host.version = "1.0.0";
    Server server;
    server.Publish("return {");
    Manager manager(root, host, server.Transport());
    const auto offer = [&] {
        assert(manager.check(id));
        Wait(manager, "available");
        assert(!manager.check(id, true)); // persisted six-hour cooldown
    };
    offer();
    assert(manager.download());
    Wait(manager, "failed");
    assert(!fs::exists(work) && Version(live) == "1.0.0");

    server.Publish("return {}");
    offer();
    server.pause = true;
    assert(manager.download());
    assert(server.started.get_future().wait_for(10s) == std::future_status::ready);
    manager.cancel();
    server.resume.set_value();
    Wait(manager, "cancelled");
    assert(!manager.commit() && !fs::exists(work));
    server.pause = false;

    offer();
    assert(manager.download());
    Wait(manager, "ready");
    manager.cancel();
    assert(!manager.commit() && Version(live) == "1.0.0");
    offer();
    assert(manager.download());
    Wait(manager, "ready");
    assert(manager.commit());
    Wait(manager, "installed");
    assert(Version(live) == "1.1.0" && Version(backup) == "1.0.0");
    assert(manager.rollback(id));
    Wait(manager, "ready");
    assert(manager.commit());
    Wait(manager, "installed");
    assert(Version(live) == "1.0.0" && Version(backup) == "1.1.0");
    assert(ReadOrEmpty(live + "/font") == std::string(65537, 'a'));

    // Simulate a stop between the two renames and after writing the commit.
    for (const std::string phase : {"prepared", "committed"}) {
        fs::create_directories(work);
        fs::rename(live, work + "/old");
        if (phase == "committed") fs::copy(backup, live, fs::copy_options::recursive);
        assert(Replace(journal, Json({{"schema", 1}, {"id", id}, {"phase", phase}}).dump()));
        Manager::recover(root);
        Manager::recover(root);
        assert(!fs::exists(work) && !fs::exists(journal));
        assert(Version(live) == (phase == "prepared" ? "1.0.0" : "1.1.0"));
        assert(Version(backup) == (phase == "prepared" ? "1.1.0" : "1.0.0"));
    }
    Manager resumed(root, host, server.Transport());
    assert(resumed.automatic() && !resumed.check(id, true));
    assert(Replace(config, "{"));
    Manager damaged(root, host, server.Transport());
    assert(!damaged.automatic() && !damaged.check(id, true));
    assert(damaged.check(id));
    Wait(damaged, "current");
    assert(ReadOrEmpty(config) == "{");
    std::puts("Launcher updates: Lua validation, cancellation, install, rollback, recovery and preferences PASS");
}
