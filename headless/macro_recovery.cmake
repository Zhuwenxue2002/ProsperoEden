# Keep exceptions on C++ frames: generated macro code has no unwind tables.
include("${CMAKE_CURRENT_LIST_DIR}/cmake/derive.cmake")

file(READ "${MACRO_INPUT}" macro_source)
string(PREPEND macro_source "#include <exception>\n")
# PS5 firmware 7.40 refuses mprotect(RX) on an app that is not jailbroken, so the first
# macro the x64 JIT compiled ended the GPU worker with xbyak's "can't protect". Run the
# few non-HLE macros through the interpreter instead: no executable memory on this path.
eden_patch(macro_source "    if (!is_interpreted)\n        return std::make_unique<MacroJITx64Impl>(system, code);\n"
    "    (void)is_interpreted; // PS5: interpreter only, see above\n")
eden_patch(macro_source "        u32 carry_flag{};"
    "        u32 carry_flag{};\n        std::exception_ptr failure;\n        bool failed{};")
eden_patch(macro_source "    program(&state, parameters.data(), parameters.data() + parameters.size());"
    "    program(&state, parameters.data(), parameters.data() + parameters.size());\n    if (state.failure) std::rethrow_exception(state.failure);")
eden_patch(macro_source "static void MacroJIT_SendThunk(VideoCore::Host* system, Engines::Maxwell3D* maxwell3d, Macro::MethodAddress method_address, u32 value) {\n    maxwell3d->CallMethod(*system, method_address.address, value, true);\n}"
    "static void MacroJIT_SendThunk(MacroJITx64Impl::JITState* state, Macro::MethodAddress method_address, u32 value) noexcept {\n    try {\n        state->maxwell3d->CallMethod(*state->system, method_address.address, value, true);\n    } catch (...) {\n        state->failure = std::current_exception();\n        state->failed = true;\n    }\n}")
eden_patch(macro_source "    mov(Common::X64::ABI_PARAM1, qword[STATE + offsetof(JITState, system)]);\n    mov(Common::X64::ABI_PARAM2, qword[STATE + offsetof(JITState, maxwell3d)]);\n    mov(Common::X64::ABI_PARAM3.cvt32(), METHOD_ADDRESS);\n    mov(Common::X64::ABI_PARAM4.cvt32(), value);"
    "    mov(Common::X64::ABI_PARAM3.cvt32(), value);\n    mov(Common::X64::ABI_PARAM2.cvt32(), METHOD_ADDRESS);\n    mov(Common::X64::ABI_PARAM1, STATE);")
eden_patch(macro_source "    Common::X64::ABI_PopRegistersAndAdjustStack(*this, PersistentCallerSavedRegs(), 0);\n\n    Xbyak::Label dont_process{};"
    "    Common::X64::ABI_PopRegistersAndAdjustStack(*this, PersistentCallerSavedRegs(), 0);\n    cmp(byte[STATE + offsetof(JITState, failed)], 0);\n    jne(end_of_code, T_NEAR);\n\n    Xbyak::Label dont_process{};")
write_derived("${MACRO_OUTPUT}" "${macro_source}")
