# SPDX-License-Identifier: GPL-3.0-or-later
# inject.cmake includes this file after Eden creates its targets. Keep the overlays
# in the same directory scope and use EDEN_PORT_DIR for files in this checkout.
set(PORT_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")
set(PORT_BUILD_DIR "${CMAKE_BINARY_DIR}/headless")
file(MAKE_DIRECTORY "${PORT_BUILD_DIR}")
file(GLOB overlay_inputs CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/*.inc")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${overlay_inputs})

option(EDEN_PS5_OPENGL "Use the PS5 EGL/OpenGL frontend" OFF)
option(EDEN_PS5_VULKAN "Build the native Vulkan renderer alongside OpenGL" OFF)
set(EDEN_VULKAN_DRIVER "CUSTOM" CACHE STRING "Native Vulkan driver: CUSTOM or RADV")
set_property(CACHE EDEN_VULKAN_DRIVER PROPERTY STRINGS CUSTOM RADV)
if(NOT EDEN_VULKAN_DRIVER MATCHES "^(CUSTOM|RADV)$")
    message(FATAL_ERROR "EDEN_VULKAN_DRIVER must be CUSTOM or RADV")
endif()
option(EDEN_DEV_PROFILE "Development-only autoboot, timed input replay and profiling" OFF)

include("${EDEN_PORT_DIR}/cmake/derive.cmake")
include("${EDEN_PORT_DIR}/cmake/compiler.cmake")
include("${EDEN_PORT_DIR}/cmake/common.cmake")

# The PS5 socket overrides in platform.cmake read these multiplayer derivatives.
set(MULTIPLAYER_SOURCE "${PROJECT_SOURCE_DIR}")
set(MULTIPLAYER_OUTPUT "${PORT_BUILD_DIR}/multiplayer")
include("${EDEN_PORT_DIR}/multiplayer_packets.cmake")

# Configure Dynarmic before the core's ARM wrappers and memory consumers.
include("${EDEN_PORT_DIR}/cmake/dynarmic.cmake")
include("${EDEN_PORT_DIR}/cmake/arm.cmake")
include("${EDEN_PORT_DIR}/cmake/core.cmake")
include("${EDEN_PORT_DIR}/cmake/loader.cmake")
include("${EDEN_PORT_DIR}/cmake/services.cmake")
include("${EDEN_PORT_DIR}/cmake/kernel.cmake")
include("${EDEN_PORT_DIR}/cmake/devices.cmake")
include("${EDEN_PORT_DIR}/cmake/video.cmake")

# Create the native or host executable, then attach the frontend and its bridges.
include("${EDEN_PORT_DIR}/cmake/platform.cmake")
include("${EDEN_PORT_DIR}/cmake/frontend.cmake")

if(PS5_NATIVE)
    include("${EDEN_PORT_DIR}/cmake/release_checks.cmake")
endif()
