# RMFloppyEmulator - a Raspberry Pi Pico 2 replacement for the RML 480Z's disk unit
# Copyright (C) 2026 Daniel Jameson
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.

cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD pico2 CACHE STRING "Board type")

include(pico_sdk_import.cmake)

# The version is kept in src/core/version.h alone; the release binaries are named from it.
file(STRINGS src/core/version.h RMFE_VERSION_LINE REGEX "^#define RMFE_VERSION ")
# Configure again when it changes, or picotool's version record keeps the old one while the code has the new.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/core/version.h)
string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" RMFE_VERSION "${RMFE_VERSION_LINE}")
project(rmfloppyemulator VERSION ${RMFE_VERSION} LANGUAGES C CXX ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

# Paths in the binary (__FILE__ in asserts, debug info) relative to the source and the SDK, so a release says nothing
# about the machine it was built on.
add_compile_options("-ffile-prefix-map=${CMAKE_SOURCE_DIR}/=" "-ffile-prefix-map=${PICO_SDK_PATH}/=pico-sdk/")

pico_sdk_init()

include(cmake/core.cmake)
rmfe_add_core_library()
include(cmake/fatfs_sd.cmake)
rmfe_add_fatfs_sd_library()

set(RMFE_PICO_SOURCES
    src/pico/main.c
    src/pico/assert_hook.c
    src/pico/link_uart.c
    src/pico/fault.c
    src/pico/flash_store.c
    src/pico/fw_update.c
    src/pico/sd_hw_config.c
    src/pico/sd_store.c
    src/pico/font_8x13.c
    src/pico/font_7x13b.c
    src/pico/font_5x8.c
    src/pico/font_4x6.c
    src/pico/oled.c
    src/pico/mailbox.c
    src/pico/menu_host.c
    src/pico/panel.c
    src/pico/stack_meter.c
    src/pico/tft.c
    src/pico/usb_disk.c
    src/pico/usb_serial.c
)

add_executable(rmfloppyemulator ${RMFE_PICO_SOURCES})

# src/pico/usb: TinyUSB's configuration (tusb_config.h), which its sources include by that name.
target_include_directories(rmfloppyemulator PRIVATE src src/pico/usb)
# The SDK's sources are compiled inside this target, so the strict warnings go on our files only.
set_source_files_properties(${RMFE_PICO_SOURCES} PROPERTIES COMPILE_OPTIONS "${RMFE_WARNINGS};-Werror")
target_link_libraries(rmfloppyemulator rmfe_core rmfe_fatfs_sd pico_stdlib pico_multicore hardware_spi hardware_dma
                      hardware_pwm hardware_i2c tinyusb_device pico_unique_id pico_flash)

# Core 0's stack: the whole 4 KB of SCRATCH_Y (nothing else uses it), with the Cortex-M33's hardware stack
# limit at its bottom, so an overflow faults at once (src/pico/fault.c) rather than overwriting core 1's
# stack or the heap. The SDK's default is a nominal 2 KB with no limit. docs/plan.md, milestone 6.
# Core 1's (the display and menu, src/pico/main.c): the same, in SCRATCH_X. The SDK puts its limit at its bottom too.
target_compile_definitions(rmfloppyemulator PRIVATE PICO_STACK_SIZE=0x1000 PICO_CORE1_STACK_SIZE=0x1000
                                               PICO_USE_STACK_GUARDS=1)

# Debug console: UART0 on GP0/GP1, which the probe bridges to its USB serial port
pico_enable_stdio_uart(rmfloppyemulator 1)
pico_enable_stdio_usb(rmfloppyemulator 0)

# What picotool info shows
pico_set_program_name(rmfloppyemulator "RMFloppyEmulator")
pico_set_program_version(rmfloppyemulator "${PROJECT_VERSION}")
pico_set_program_url(rmfloppyemulator "https://github.com/drdpj/RMFloppyEmulator")

# Updating from the SD card (docs/firmware.md; src/pico/fw_update.c). The flash holds a partition table with two
# slots, A and B (src/pico/partitions.json); an update goes into the slot not running, and the boot ROM starts it
# with a flash update boot. Its .uf2 marked try-before-you-buy (below), the new firmware must call explicit_buy
# within 16.7 s or the boot ROM goes back to the old one (RP2350 datasheet 5.1.17). The IMAGE_DEF's VERSION item, by which the boot ROM
# picks the newer slot at a normal boot, is X.Y.Z encoded as major X, minor Y * 1000 + Z (core/fw_image.h,
# fw_image_version_encode, which checks an update's against its version string).
math(EXPR RMFE_IMAGE_MINOR "${PROJECT_VERSION_MINOR} * 1000 + ${PROJECT_VERSION_PATCH}")
target_compile_definitions(rmfloppyemulator PRIVATE PICO_CRT0_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
                                               PICO_CRT0_VERSION_MINOR=${RMFE_IMAGE_MINOR})

# For the bench's test of the fall back only (docs/testing.md, "Firmware updates"): a firmware that never confirms
# itself, so the boot ROM goes back to the one before.
option(RMFE_FW_TEST_NO_BUY "Test build: never confirm a newly installed firmware" OFF)
if(RMFE_FW_TEST_NO_BUY)
    target_compile_definitions(rmfloppyemulator PRIVATE RMFE_FW_TEST_NO_BUY=1)
endif()

pico_add_extra_outputs(rmfloppyemulator)

# The try-before-you-buy mark goes on the .uf2 only (tools/fwinfo/mark_tbyb.py says why): the image is built without
# it, so the .elf and .bin start at once when a debugger flashes them.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_custom_command(TARGET rmfloppyemulator POST_BUILD
                   COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/fwinfo/mark_tbyb.py
                           rmfloppyemulator.uf2
                   COMMENT "Marking rmfloppyemulator.uf2 try-before-you-buy")

# The partition table, for installing it once (docs/firmware.md): as a UF2 for BOOTSEL, and as a .bin for the
# bench's OpenOCD (tests/pico/install_slots.py).
set(RMFE_PT_JSON ${CMAKE_CURRENT_SOURCE_DIR}/src/pico/partitions.json)
add_custom_command(OUTPUT rmfloppyemulator-partitions.uf2 rmfloppyemulator-partitions.bin
                   COMMAND picotool partition create ${RMFE_PT_JSON} rmfloppyemulator-partitions.uf2
                   COMMAND picotool partition create ${RMFE_PT_JSON} rmfloppyemulator-partitions.bin
                   DEPENDS ${RMFE_PT_JSON}
                   COMMENT "Partition table (src/pico/partitions.json)")
add_custom_target(rmfloppyemulator_partitions ALL DEPENDS rmfloppyemulator-partitions.uf2
                                                          rmfloppyemulator-partitions.bin)
