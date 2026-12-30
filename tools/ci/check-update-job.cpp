// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the production update worker without a network or console.
#include "update_check/self_update.h"
#include "update_check/self_update_sha256.h"
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <string>
#include <string_view>
#include <thread>

namespace {
thread_local self_update_job* cancel_on_unlock{};
enum class Cancel { never, receiving, publishing, ready };

struct Transfer {
    self_update_platform platform{};
    self_update_job job{};
    std::atomic<bool> started{};
    std::string_view input;
    std::string sent;
    int closes{};
    Cancel cancel{};

    void Start(Cancel when, bool refuse) {
        cancel = when;
        input = refuse ? "ready\np 4 4\nstaged\nfail Launcher changed\n" : "ready\np 4 4\nstaged\napplying\n";
        platform.user = this;
        platform.now_ms = [](void*) -> uint64_t { return 0; };
        platform.download = [](void*, const char*, uint64_t, self_update_sink sink, void* context) {
            return sink(context, "data", 4) ? 0 : -1;
        };
        platform.open_helper = [](void* user, self_update_channel* channel) {
            static_cast<Transfer*>(user)->started.wait(false);
            channel->user = user;
            channel->send = [](void* p, const void* data, size_t size) {
                static_cast<Transfer*>(p)->sent.append(static_cast<const char*>(data), size);
                return static_cast<long>(size);
            };
            channel->close = [](void* p) { ++static_cast<Transfer*>(p)->closes; };
            channel->receive = [](void* p, void* out, size_t size) -> long {
                auto& t = *static_cast<Transfer*>(p);
                assert(size == 1 && !t.input.empty());
                *static_cast<char*>(out) = t.input.front();
                t.input.remove_prefix(1);
                if (t.input == "applying\n") {
                    if (t.cancel == Cancel::receiving) self_update_cancel(&t.job);
                    if (t.cancel == Cancel::publishing) cancel_on_unlock = &t.job;
                }
                return 1;
            };
            return 1;
        };
        self_update_offer offer{};
        offer.size = 4;
        self_update_sha256 hash{};
        unsigned char digest[32];
        self_update_sha256_start(&hash);
        self_update_sha256_add(&hash, "data", 4);
        self_update_sha256_finish(&hash, digest);
        self_update_sha256_hex(digest, offer.sha256);
        assert(self_update_start(&job, &platform, &offer));
        started.store(true);
        started.notify_one();
    }

    void WaitReady() {
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        self_update_status status{};
        do {
            assert(std::chrono::steady_clock::now() < end);
            std::this_thread::yield();
            self_update_poll(&job, &status);
        } while (status.phase != SELF_UPDATE_READY);
        assert(status.done == 4 && status.total == 4);
    }
};
} // namespace

// Cancel exactly after the worker's first unlock following the staged line.
// A separate cancel check and READY transition would strand the UI in READY.
extern "C" int __real_pthread_mutex_unlock(pthread_mutex_t*);
extern "C" int __wrap_pthread_mutex_unlock(pthread_mutex_t* mutex) {
    const int result = __real_pthread_mutex_unlock(mutex);
    if (cancel_on_unlock && mutex == &cancel_on_unlock->lock) {
        auto* job = cancel_on_unlock;
        cancel_on_unlock = nullptr;
        self_update_cancel(job);
    }
    return result;
}

int main() {
    for (const auto when : {Cancel::receiving, Cancel::publishing, Cancel::ready}) {
        Transfer transfer;
        transfer.Start(when, false);
        if (when == Cancel::ready) {
            transfer.WaitReady();
            self_update_cancel(&transfer.job);
            assert(!self_update_apply(&transfer.job));
        }
        self_update_finish(&transfer.job);
        assert(transfer.job.phase == SELF_UPDATE_CANCELLED && transfer.closes == 1);
        assert(transfer.sent.find("apply\n") == std::string::npos);
    }
    for (const bool refuse : {false, true}) {
        Transfer transfer;
        transfer.Start(Cancel::never, refuse);
        transfer.WaitReady();
        assert(self_update_apply(&transfer.job) == !refuse);
        self_update_finish(&transfer.job);
        assert(transfer.job.phase == (refuse ? SELF_UPDATE_FAILED : SELF_UPDATE_APPLYING));
        if (refuse) assert(std::string_view(transfer.job.error) == "Launcher changed");
        assert(transfer.closes == (refuse ? 1 : 0));
    }
    std::puts("Update worker: cancellation around READY, channel lifetime and helper refusal PASS");
}
