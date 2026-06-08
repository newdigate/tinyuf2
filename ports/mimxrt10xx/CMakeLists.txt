cmake_minimum_required(VERSION 3.17)

include(${CMAKE_CURRENT_LIST_DIR}/../family_support.cmake)

project(tinyuf2 C ASM)
set(CMAKE_EXECUTABLE_SUFFIX .elf)

#------------------------------------
# TinyUF2
#------------------------------------
add_executable(tinyuf2
  board_flash.c
  boards.c
  romapi_flash.c
  ${TOP}/lib/tinyusb/src/portable/chipidea/ci_hs/dcd_ci_hs.c
  )
# Track C closed-loop: -DQEMU_XIP=1 links the bootloader XIP-resident in the
# FlexSPI NOR window (so the modelled boot ROM can dispatch to it at reset),
# instead of the OCRAM RAM layout used for plain QEMU bring-up.
set(TUF2_CHIP_LD "${MCU_VARIANT}_ram.ld")
if (QEMU_XIP)
  set(TUF2_CHIP_LD "${MCU_VARIANT}_xip.ld")
endif ()
target_link_options(tinyuf2 PUBLIC
  "LINKER:--script=${CMAKE_CURRENT_LIST_DIR}/linker/${TUF2_CHIP_LD}"
  "LINKER:--script=${CMAKE_CURRENT_LIST_DIR}/linker/boot.ld"
  "LINKER:--script=${CMAKE_CURRENT_LIST_DIR}/linker/common.ld"
  )

# QEMU bring-up: when -DQEMU_SIM=1 (or -DQEMU_XIP=1) is passed at configure time,
# compile sim-only shims that bypass hardware-only spin-waits (USB PHY PLL lock)
# and replace the BootROM FlexSPI flash backend with RAM-backed writes into the
# 0x30000000 window. Real-hardware builds (defaults unset) are unaffected.
if (QEMU_SIM OR QEMU_XIP)
  target_compile_definitions(tinyuf2 PRIVATE QEMU_SIM=1)
  message(STATUS "QEMU_SIM shims enabled (QEMU_SIM/QEMU_XIP)")
endif ()

family_configure_tinyuf2(tinyuf2 OPT_MCU_MIMXRT1XXX)

# Enable on-device raw-.bin drag-and-drop (FAT16 reassembler, ghostfat_bin.c).
target_compile_definitions(tinyuf2 PUBLIC TINYUF2_BIN_SUPPORT=1)

family_flash_sdp(tinyuf2)
family_flash_jlink(tinyuf2 hex)

# erase first 64KB to ensure clean state for UF2 update
math(EXPR ERASE_END_ADDR "( ${FLASH_BASE} + 0x10000 )" OUTPUT_FORMAT HEXADECIMAL)
family_jlink_erase_external(tinyuf2 ${FLASH_BASE} ${ERASE_END_ADDR})

# imxrt run entirely on SRAM and can update its self using uf2
family_gen_uf2_from_bin(tinyuf2 ${UF2_FAMILY_ID} ${FLASH_FCFB_ADDR})
family_flash_uf2(tinyuf2 ${UF2_FAMILY_ID})

# copy to ARTIFACT_PATH
add_custom_command(TARGET tinyuf2 POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE_DIR:tinyuf2>/tinyuf2.uf2 ${ARTIFACT_PATH}/apps/update-tinyuf2.uf2
  VERBATIM)

#------------------------------------
# Application
#------------------------------------
add_subdirectory(${TOP}/apps/blinky ${CMAKE_BINARY_DIR}/apps/blinky)
add_subdirectory(${TOP}/apps/erase_firmware ${CMAKE_BINARY_DIR}/apps/erase_firmware)

if (BOARD STREQUAL metro_m7_1011)
  add_subdirectory(apps/esp32programmer)
  add_subdirectory(apps/factory_test)
elseif (BOARD STREQUAL metro_m7_1011_sd)
  add_subdirectory(apps/factory_test_metro_sd)
endif ()
