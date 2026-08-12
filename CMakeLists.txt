cmake_minimum_required(VERSION 3.20)

project(c33emu LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
  # Ship self-contained Windows executables.  The native application must not
  # depend on a separately installed Visual C++ redistributable.
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

add_library(c33emu_core
  src/c33/bus.cpp
  src/c33/cpu.cpp
  src/c33/disasm.cpp
  src/c33/jit.cpp
  src/c33/vs1003.cpp
)

target_include_directories(c33emu_core PUBLIC src)

add_executable(c33emu
  src/cli/elf_loader.cpp
  src/cli/main.cpp
)
target_link_libraries(c33emu PRIVATE c33emu_core)

if(WIN32)
  add_executable(Dream9288T WIN32
    src/win32/main.cpp
  )
  target_compile_definitions(Dream9288T PRIVATE UNICODE _UNICODE)
  if(MSVC)
    target_compile_options(Dream9288T PRIVATE /utf-8)
  endif()
  target_link_libraries(Dream9288T PRIVATE
    comctl32
    comdlg32
    ole32
    shell32
    winmm
    msimg32
  )
endif()

enable_testing()

add_executable(c33emu_tests
  tests/test_main.cpp
)
target_link_libraries(c33emu_tests PRIVATE c33emu_core)

add_test(NAME c33emu_tests COMMAND c33emu_tests)

if(WIN32)
  set(POWERSHELL_EXE "$ENV{SystemRoot}/System32/WindowsPowerShell/v1.0/powershell.exe")
  if(EXISTS "${POWERSHELL_EXE}")
    add_test(
      NAME c33emu_oracle_cases
      COMMAND "${POWERSHELL_EXE}" -ExecutionPolicy Bypass -File
              "${CMAKE_CURRENT_SOURCE_DIR}/tools/oracle/run_cases.ps1"
              -Emulator "$<TARGET_FILE:c33emu>"
    )
    set_tests_properties(c33emu_oracle_cases PROPERTIES
      WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    if(EXISTS "C:/EPSON/GNU33/xgcc.exe")
      add_test(
        NAME c33emu_c_elf_smoke
        COMMAND "${POWERSHELL_EXE}" -ExecutionPolicy Bypass -File
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/gnu33/run_c_elf_smoke.ps1"
                -Gnu33 "C:/EPSON/GNU33"
                -Emulator "$<TARGET_FILE:c33emu>"
      )
      set_tests_properties(c33emu_c_elf_smoke PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
      )
      add_test(
        NAME c33emu_c_elf_workloads
        COMMAND "${POWERSHELL_EXE}" -ExecutionPolicy Bypass -File
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/gnu33/run_c_elf_workloads.ps1"
                -Gnu33 "C:/EPSON/GNU33"
                -Emulator "$<TARGET_FILE:c33emu>"
      )
      set_tests_properties(c33emu_c_elf_workloads PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
      )
    endif()
    if(EXISTS "C:/EPSON/GNU33/as.exe" AND EXISTS "C:/EPSON/GNU33/ld.exe")
      add_test(
        NAME c33emu_elf_oracle
        COMMAND "${POWERSHELL_EXE}" -ExecutionPolicy Bypass -File
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/gnu33/run_elf_oracle.ps1"
                -Gnu33 "C:/EPSON/GNU33"
                -Emulator "$<TARGET_FILE:c33emu>"
      )
      set_tests_properties(c33emu_elf_oracle PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        DEPENDS "c33emu_oracle_cases"
      )
      add_test(
        NAME c33emu_elf_runtime_probe
        COMMAND "${POWERSHELL_EXE}" -ExecutionPolicy Bypass -File
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/gnu33/run_elf_runtime_probe.ps1"
                -Gnu33 "C:/EPSON/GNU33"
                -Emulator "$<TARGET_FILE:c33emu>"
      )
      set_tests_properties(c33emu_elf_runtime_probe PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
      )
    endif()
    if(EXISTS "C:/EPSON/GNU33/gdb.exe")
      add_test(
        NAME c33emu_gnu33_gdb_gui_probe
        COMMAND "${POWERSHELL_EXE}" -ExecutionPolicy Bypass -File
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/gnu33/run_gdb_gui_probe.ps1"
                -Gnu33 "C:/EPSON/GNU33"
                -CaseName "alu_flags,memory_word_roundtrip,call_ret_stack"
                -GdbTimeoutSeconds 60
                -CommandIntervalSeconds 1
      )
      set_tests_properties(c33emu_gnu33_gdb_gui_probe PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        RUN_SERIAL TRUE
      )
    endif()
    add_test(
      NAME c33emu_isa_runtime_probe
      COMMAND "${POWERSHELL_EXE}" -ExecutionPolicy Bypass -File
              "${CMAKE_CURRENT_SOURCE_DIR}/tools/gnu33/run_isa_runtime_probe.ps1"
              -Emulator "$<TARGET_FILE:c33emu>"
    )
    set_tests_properties(c33emu_isa_runtime_probe PROPERTIES
      WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_test(
      NAME c33emu_runtime_coverage
      COMMAND "${POWERSHELL_EXE}" -ExecutionPolicy Bypass -File
              "${CMAKE_CURRENT_SOURCE_DIR}/tools/gnu33/run_runtime_coverage.ps1"
              -Emulator "$<TARGET_FILE:c33emu>"
    )
    set_tests_properties(c33emu_runtime_coverage PROPERTIES
      WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
      DEPENDS "c33emu_oracle_cases;c33emu_isa_runtime_probe;c33emu_c_elf_smoke;c33emu_c_elf_workloads;c33emu_elf_oracle;c33emu_elf_runtime_probe"
    )
    set(C33EMU_REAL_NAND_DUMP "")
    if(DEFINED ENV{DREAM9288T_NAND_DUMP} AND EXISTS "$ENV{DREAM9288T_NAND_DUMP}")
      set(C33EMU_REAL_NAND_DUMP "$ENV{DREAM9288T_NAND_DUMP}")
    elseif(EXISTS "D:/workspace/retro/bbk_9288T/K9F2G08U0B-PCB0_20230524_215003.bin")
      set(C33EMU_REAL_NAND_DUMP "D:/workspace/retro/bbk_9288T/K9F2G08U0B-PCB0_20230524_215003.bin")
    elseif(EXISTS "D:/Projects/9288T/epson/K9F2G08U0B-PCB0_20230524_215003.bin")
      set(C33EMU_REAL_NAND_DUMP "D:/Projects/9288T/epson/K9F2G08U0B-PCB0_20230524_215003.bin")
    endif()

    if(NOT C33EMU_REAL_NAND_DUMP STREQUAL "")
      add_test(
        NAME c33emu_nand_ecc_verify
        COMMAND "${POWERSHELL_EXE}" -ExecutionPolicy Bypass -File
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/nand/verify_samsung_1bit_ecc.ps1"
                -Dump "${C33EMU_REAL_NAND_DUMP}"
                -OutJson "${CMAKE_CURRENT_SOURCE_DIR}/tools/nand/stage/samsung_1bit_ecc.json"
      )
      set_tests_properties(c33emu_nand_ecc_verify PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
      )
      add_test(
        NAME c33emu_real_nand_smoke
        COMMAND "${POWERSHELL_EXE}" -ExecutionPolicy Bypass -File
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/nand/run_real_nand_smoke.ps1"
                -Emulator "$<TARGET_FILE:c33emu>"
                -Dump "${C33EMU_REAL_NAND_DUMP}"
                -OutJson "${CMAKE_CURRENT_SOURCE_DIR}/tools/nand/stage/real_nand_smoke.json"
                -VramBmp "${CMAKE_CURRENT_SOURCE_DIR}/tools/nand/stage/real_nand_vram_320x240_4bpp.bmp"
      )
      set_tests_properties(c33emu_real_nand_smoke PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        DEPENDS "c33emu_tests"
      )
      add_test(
        NAME c33emu_boot0_boot1_smoke
        COMMAND "${POWERSHELL_EXE}" -ExecutionPolicy Bypass -File
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/nand/run_boot0_boot1_smoke.ps1"
                -Emulator "$<TARGET_FILE:c33emu>"
                -Dump "${C33EMU_REAL_NAND_DUMP}"
                -OutJson "${CMAKE_CURRENT_SOURCE_DIR}/tools/nand/stage/real_nand_boot0_boot1.json"
      )
      set_tests_properties(c33emu_boot0_boot1_smoke PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        DEPENDS "c33emu_tests"
      )
      add_test(
        NAME c33emu_key_wake_smoke
        COMMAND "${POWERSHELL_EXE}" -ExecutionPolicy Bypass -File
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/nand/run_key_wake_smoke.ps1"
                -Emulator "$<TARGET_FILE:c33emu>"
                -Dump "${C33EMU_REAL_NAND_DUMP}"
                -OutJson "${CMAKE_CURRENT_SOURCE_DIR}/tools/nand/stage/real_nand_key_wake.json"
                -DebugOutput "${CMAKE_CURRENT_SOURCE_DIR}/tools/nand/stage/real_nand_key_wake.log"
      )
      set_tests_properties(c33emu_key_wake_smoke PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        DEPENDS "c33emu_real_nand_smoke"
      )
    endif()
  endif()
endif()
