# SPDX-License-Identifier: GPL-3.0-or-later
# The rate of the vsync clock a game runs on (60 Hz, or what an FPS patch asks for: 120, 240) is
# published for the renderer: frames a display has no refresh for are not presented
# (headless/display_refresh.h).
file(READ "${PROJECT_SOURCE_DIR}/src/core/hle/service/vi/conductor.cpp" conductor_source)
if(PS5_NATIVE AND EDEN_PS5_VULKAN)
    # Count the guest VI periods, including periods with no new framebuffer.
    eden_replace_exact(conductor_source conductor.cpp 1 "void Conductor::ProcessVsync() {"
        "void Conductor::ProcessVsync() {\n    ::Eden::Display::vi_tick.fetch_add(1, std::memory_order_relaxed);")
endif()
# Vsync composition delay (every build, multicore; performance.h compose_delay_us): signal the
# guest vsync first and compose later, so a frame the game queues in response to the vsync is
# latched at that same vsync.
set(compose_old "    for (auto& [display_id, manager] : m_vsync_managers) {
        m_container.ComposeOnDisplay(&m_swap_interval, &m_compose_speed_scale, display_id);
        manager.SignalVsync(m_system.Kernel());
    }")
eden_patch(conductor_source "${compose_old}"
    "    if (const int compose_delay = ::Eden::Performance::compose_delay_us.load(std::memory_order_relaxed);
        compose_delay > 0 && m_system.IsMulticore()) {
        for (auto& [display_id, manager] : m_vsync_managers) {
            manager.SignalVsync(m_system.Kernel());
        }
        std::this_thread::sleep_for(std::chrono::microseconds(compose_delay));
        for (auto& [display_id, manager] : m_vsync_managers) {
            m_container.ComposeOnDisplay(&m_swap_interval, &m_compose_speed_scale, display_id);
        }
        return;
    }
${compose_old}"
    "Pinned VI conductor composition loop changed")
string(PREPEND conductor_source "#include \"${EDEN_PORT_DIR}/display_refresh.h\"\n#include <thread>\n#include \"${EDEN_PORT_DIR}/performance.h\"\n")
eden_patch(conductor_source
    "    const f32 effective_fps = 60.f / static_cast<f32>(m_swap_interval);\n    return static_cast<s64>(speed_scale * (1000000000.f / effective_fps));"
    [=[    const f32 effective_fps = 60.f / static_cast<f32>(m_swap_interval);
    ::Eden::Display::game_millihertz.store(static_cast<int>(effective_fps * 1000.f / speed_scale),
                                           std::memory_order_relaxed);
    return static_cast<s64>(speed_scale * (1000000000.f / effective_fps));]=])
write_derived("${PORT_BUILD_DIR}/vi_conductor.cpp" "${conductor_source}")
eden_source_override(core hle/service/vi/conductor.cpp "${PORT_BUILD_DIR}/vi_conductor.cpp")

# Nvdrv sessions borrow process memory until their final handles are unmapped.
# Retain the process across that interval, including service shutdown ordering.
file(READ "${PROJECT_SOURCE_DIR}/src/core/hle/service/nvdrv/core/container.cpp" nvcontainer)
string(PREPEND nvcontainer "#include \"core/core.h\"\n#include <utility>\n")
# Host1x::System() is the VideoCore::Host interface; the emulator's one implementation is
# Core::System, which carries the kernel the process reference needs.
eden_replace_exact(nvcontainer container.cpp 1 "    session.is_active = true;"
    "    process->Open(static_cast<Core::System&>(impl->host1x.System()).Kernel()); // Paired with the final CloseSession after SMMU unregistration.\n    session.is_active = true;")
eden_replace_exact(nvcontainer container.cpp 1
    "void Container::CloseSession(SessionId session_id) {\n    std::scoped_lock lk(impl->session_guard);"
    "void Container::CloseSession(SessionId session_id) {\n    std::unique_lock lk(impl->session_guard);")
eden_replace_exact(nvcontainer container.cpp 1 "    impl->id_pool.emplace_front(session_id.id);"
    [=[    impl->id_pool.emplace_front(session_id.id);
    auto* process = std::exchange(session.process, nullptr);
    lk.unlock(); // Process finalization may close other services.
    process->Close(static_cast<Core::System&>(impl->host1x.System()).Kernel());]=])
write_derived("${PORT_BUILD_DIR}/nvdrv_container.cpp" "${nvcontainer}")
eden_source_override(core hle/service/nvdrv/core/container.cpp "${PORT_BUILD_DIR}/nvdrv_container.cpp")
# Finalize alone leaves both event references and its owner process open.
# Use the same paired close as the other HID event owners.
file(READ "${PROJECT_SOURCE_DIR}/src/core/hle/service/hid/resource_manager.cpp" hid_source)
eden_replace_exact(hid_source resource_manager.cpp 1
    "input_event->Finalize(system.Kernel());" "service_context.CloseEvent(input_event);")
write_derived("${PORT_BUILD_DIR}/resource_manager.cpp" "${hid_source}")
eden_source_override(core hle/service/hid/resource_manager.cpp "${PORT_BUILD_DIR}/resource_manager.cpp")

# Clang 18 trips over libstdc++ range constraints for implicit vector-to-span
# conversions inside these generic lambdas. Use the equivalent pointer/count
# constructor for every variable-argument wrapper.
set(ioctl_header "core/hle/service/nvdrv/devices/ioctl_serialization.h")
file(READ "${PROJECT_SOURCE_DIR}/src/${ioctl_header}" ioctl_source)
eden_replace_exact(ioctl_source ioctl_serialization.h 1
    "(fixed, inl_out," "(fixed, std::span<InlOutVarArg>{inl_out.data(), inl_out.size()},")
eden_replace_exact(ioctl_source ioctl_serialization.h 1
    "(var, std::forward" "(std::span<VarArg>{var.data(), var.size()}, std::forward")
eden_replace_exact(ioctl_source ioctl_serialization.h 1
    "(fixed, var," "(fixed, std::span<VarArg>{var.data(), var.size()},")
eden_replace_exact(ioctl_source ioctl_serialization.h 1
    "(fixed, inl_in," "(fixed, std::span<InlInVarArg>{inl_in.data(), inl_in.size()},")
write_derived("${PORT_BUILD_DIR}/include/${ioctl_header}" "${ioctl_source}")
target_include_directories(core BEFORE PRIVATE "${PORT_BUILD_DIR}/include")
