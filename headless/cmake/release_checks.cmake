# SPDX-License-Identifier: GPL-3.0-or-later
# These fixtures read the checked-out sources and configure-time derivatives.
# Ninja can run them alongside the build, sharing its job limit. Always run
# each selected check, even on a fully cached build.
set(pe_checks
    jit-allocator crash-report load-failure nso-memory performance
    startup-performance worker-affinity tsc-fallback jit-protection
    jit-patch-lookup jit-assert system-keyboard hud game-frame-summary)
if(EDEN_PS5_OPENGL)
    list(APPEND pe_checks
        native-gpu-thread gpu-producer-stop gpu-sync-stop nvdrv-process-lifetime
        integer-buffer-clear game-capture-shutdown)
endif()

set_property(GLOBAL APPEND PROPERTY JOB_POOLS pe_checks=4)
add_custom_target(pe-release-checks)
foreach(check IN LISTS pe_checks)
    add_custom_target("pe-check-${check}"
        COMMAND python3 -B "tools/check-${check}.py"
        WORKING_DIRECTORY "${PORT_ROOT}"
        JOB_POOL pe_checks
        COMMENT "Checking PE ${check}"
        VERBATIM)
    add_dependencies(pe-release-checks "pe-check-${check}")
endforeach()
