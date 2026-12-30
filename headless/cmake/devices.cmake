# SPDX-License-Identifier: GPL-3.0-or-later
# Replace SDL audio with the optional native sink; the renderer stays null.
get_target_property(audio_sources audio_core SOURCES)
list(FILTER audio_sources EXCLUDE REGEX "sink/sdl3_sink\\.")
set_property(TARGET audio_core PROPERTY SOURCES "${audio_sources}")
get_target_property(audio_definitions audio_core COMPILE_DEFINITIONS)
list(REMOVE_ITEM audio_definitions HAVE_SDL3)
set_property(TARGET audio_core PROPERTY COMPILE_DEFINITIONS "${audio_definitions}")
get_target_property(audio_libraries audio_core LINK_LIBRARIES)
list(REMOVE_ITEM audio_libraries SDL3::SDL3)
set_property(TARGET audio_core PROPERTY LINK_LIBRARIES "${audio_libraries}")
get_target_property(audio_interface audio_core INTERFACE_LINK_LIBRARIES)
list(REMOVE_ITEM audio_interface SDL3::SDL3 "$<LINK_ONLY:SDL3::SDL3>")
set_property(TARGET audio_core PROPERTY INTERFACE_LINK_LIBRARIES "${audio_interface}")

# Reuse the independently authored native ABI contracts from the research.
set(device_contracts "${PORT_ROOT}/third_party")
file(SHA256 "${device_contracts}/ps5_pad.hpp" pad_hash)
file(SHA256 "${device_contracts}/native_audio.hpp" audio_hash)
if(NOT pad_hash STREQUAL "6a9708fe7ab59afa69899e1981e84decf1492a97e8ebd08194f8e27841a00ee0" OR
   NOT audio_hash STREQUAL "54627379f641d608a9a5c6a96ebdfc543a0dbb8a1e843e0ce08cb6e3adb93528")
    message(FATAL_ERROR "Native device contracts changed; review the adapter ABI first.")
endif()
# Guest rumble: with no mapped buttons (this frontend binds the virtual_gamepad engine), send each
# player's left and right vibration to the PS5 controller engine (headless/pad.cpp).
file(READ "${PROJECT_SOURCE_DIR}/src/hid_core/frontend/emulated_controller.cpp" controller_source)
set(rumble_outputs "    output_params[LeftIndex] = left_joycon;\n    output_params[RightIndex] = right_joycon;\n")
eden_patch(controller_source "${rumble_outputs}"
    "${rumble_outputs}    if (output_params[LeftIndex].Get(\"engine\", \"\").empty()) {\n        const auto rumble_port = std::to_string(Service::HID::NpadIdTypeToIndex(npad_id_type));\n        output_params[LeftIndex] = Common::ParamPackage{\"engine:virtual_gamepad,port:\" + rumble_port + \",pad:1\"};\n        output_params[RightIndex] = Common::ParamPackage{\"engine:virtual_gamepad,port:\" + rumble_port + \",pad:2\"};\n    }\n"
    "Pinned controller output parameters changed")
write_derived("${PORT_BUILD_DIR}/emulated_controller.cpp" "#include <string>\n${controller_source}")
eden_source_override(hid_core frontend/emulated_controller.cpp "${PORT_BUILD_DIR}/emulated_controller.cpp")
# A controller update reaches every applet resource that is assigned. One that is assigned but not
# activated yet has no controllers set up (NPad::Activate fills them in), and upstream calls
# through its null device. Buttons rarely changed in that window; the motion sensors change with
# every sample, so a game that registers a second applet resource crashed a few seconds after it
# started (seen on the console: page fault in NPad::ControllerUpdate from the pad thread).
file(READ "${PROJECT_SOURCE_DIR}/src/core/hle/service/hid/resources/npad/npad.cpp" npad_source)
set(npad_update "        auto& controller = controller_data[aruid_index][controller_idx];\n        const auto is_connected = controller.device->IsConnected();")
eden_patch(npad_source "${npad_update}"
    [=[        auto& controller = controller_data[aruid_index][controller_idx];
        if (controller.device == nullptr) {
            continue;  // ProsperoEden: this applet resource is not activated yet
        }
        const auto is_connected = controller.device->IsConnected();]=]
    "Pinned NPad controller update changed")
# Since 67bada77 the NPad registers its controller callbacks in its constructor, before the HID
# service hands it an applet resource: a motion sample from the pad thread in that window called
# through the null resource (page fault in NPad::ControllerUpdate at boot, seen on the console).
set(npad_entry "void NPad::ControllerUpdate(Kernel::KernelCore& kernel, Core::HID::ControllerTriggerType type, std::size_t controller_idx) {\n")
eden_patch(npad_source "${npad_entry}"
    "${npad_entry}    if (applet_resource_holder.applet_resource == nullptr) {\n        return;  // ProsperoEden: the HID service has not set this NPad up yet\n    }\n"
    "Pinned NPad::ControllerUpdate changed")
write_derived("${PORT_BUILD_DIR}/npad.cpp" "${npad_source}")
eden_source_override(core hle/service/hid/resources/npad/npad.cpp "${PORT_BUILD_DIR}/npad.cpp")
add_library(eden-pad STATIC "${EDEN_PORT_DIR}/pad.cpp"
    "${EDEN_PORT_DIR}/pad_buttons.cpp" "${EDEN_PORT_DIR}/pad_haptics.cpp"
    "${PROJECT_SOURCE_DIR}/src/input_common/input_engine.cpp"
    "${PROJECT_SOURCE_DIR}/src/input_common/input_poller.cpp"
    "${PROJECT_SOURCE_DIR}/src/input_common/drivers/virtual_gamepad.cpp")
target_include_directories(eden-pad PUBLIC "${EDEN_PORT_DIR}" "${device_contracts}" "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(eden-pad PUBLIC common)
target_compile_options(eden-pad PRIVATE -fno-rtti -fwrapv $<$<BOOL:${PS5_NATIVE}>:-femulated-tls> -mcx16)
set_property(TARGET eden-pad PROPERTY CXX_SCAN_FOR_MODULES ON)
set_source_files_properties("${EDEN_PORT_DIR}/pad_buttons.cpp" "${EDEN_PORT_DIR}/pad_haptics.cpp"
    PROPERTIES CXX_SCAN_FOR_MODULES OFF)
target_sources(audio_core PRIVATE "${EDEN_PORT_DIR}/audio.cpp")
# audio.cpp defines the global classes declared by audio_devices.h. Eden's
# included headers still import common modules.
set_property(TARGET audio_core PROPERTY CXX_SCAN_FOR_MODULES ON)
target_include_directories(audio_core PRIVATE "${EDEN_PORT_DIR}" "${device_contracts}")
file(READ "${PROJECT_SOURCE_DIR}/src/audio_core/sink/sink_details.cpp" sink_source)
eden_replace_exact(sink_source sink_details.cpp 1
    "    return GetOutputSinkDetails(sink_id).factory(device_id);"
    "    if (device_id == \"ps5\") return std::make_unique<Eden::AudioSink>();\n    return GetOutputSinkDetails(sink_id).factory(device_id);")
write_derived("${PORT_BUILD_DIR}/sink_details.cpp" "#include \"audio_devices.h\"\n${sink_source}")
# Mirror mono PCM into both hardware channels in the existing upmix path.
file(READ "${PROJECT_SOURCE_DIR}/src/audio_core/sink/sink_stream.cpp" stream_source)
eden_replace_exact(stream_source sink_stream.cpp 1 "    if (type == StreamType::In)\n        return;"
    [=[    if (type == StreamType::In)
        return;
    static_assert(std::is_same_v<decltype(samples_buffer), Common::RingBuffer<s16, 0x10000>>);
    if (buffer.frames * device_channels > 0x10000 - samples_buffer.Size())
        throw std::overflow_error("Audio PCM queue capacity exceeded");]=])
eden_replace_exact(stream_source sink_stream.cpp 1 "        samples_buffer.Push(new_samples);"
    [=[        if (system_channels == 1 && device_channels == 2) {
            for (std::size_t i = 0; i < new_samples.size(); i += 2) new_samples[i + 1] = new_samples[i];
        }
        samples_buffer.Push(new_samples);]=])
# Refresh the held frame before a partial hardware block underruns.
eden_replace_exact(stream_source sink_stream.cpp 1
    "    std::memcpy(last_frame.data(), &output_buffer[(frames_written - 1) * frame_size], frame_size_bytes);" "")
eden_replace_exact(stream_source sink_stream.cpp 1
    "        samples_buffer.Pop(&output_buffer[frames_written * frame_size], frames_available * frame_size);"
    "        samples_buffer.Pop(&output_buffer[frames_written * frame_size], frames_available * frame_size);\n        if (frames_available) std::memcpy(last_frame.data(), &output_buffer[(frames_written + frames_available - 1) * frame_size], frame_size_bytes);")
write_derived("${PORT_BUILD_DIR}/sink_stream.cpp" "#include <stdexcept>\n${stream_source}")
# A bitfield expression yields 0/1, so explicitly restore the SRC flag's bit position.
file(READ "${PROJECT_SOURCE_DIR}/src/audio_core/renderer/voice/voice_info.cpp" voice_source)
set(old_voice_flag "flags |= u16(params.flags.IsVoicePitchAndSrcSkippedSupported);")
eden_patch(voice_source "${old_voice_flag}"
    "flags |= u16(params.flags.IsVoicePitchAndSrcSkippedSupported) << 1;"
    "Pinned voice flag assignment changed; review the correction.")
write_derived("${PORT_BUILD_DIR}/voice_info.cpp" "${voice_source}")
eden_source_override(audio_core sink/sink_details.cpp "${PORT_BUILD_DIR}/sink_details.cpp")
eden_source_override(audio_core sink/sink_stream.cpp "${PORT_BUILD_DIR}/sink_stream.cpp")
eden_source_override(audio_core renderer/voice/voice_info.cpp "${PORT_BUILD_DIR}/voice_info.cpp")
if(PS5_NATIVE)
    target_link_libraries(eden-pad PUBLIC "${sdk}/target/lib/libScePad.so" "${sdk}/target/lib/libSceUserService.so" "${sdk}/target/lib/libSceAudioOut.so")
    target_link_libraries(audio_core PUBLIC "${sdk}/target/lib/libSceAudioOut.so")
else()
    add_library(eden-device-mock STATIC "${EDEN_PORT_DIR}/mock_devices.cpp")
    target_include_directories(eden-device-mock PUBLIC "${EDEN_PORT_DIR}" "${device_contracts}")
    target_include_directories(eden-device-mock PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(eden-device-mock PRIVATE common)
    target_link_libraries(audio_core PUBLIC eden-device-mock)
endif()
