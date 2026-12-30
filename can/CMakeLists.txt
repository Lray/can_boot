cmake_minimum_required(VERSION 3.22)

#
# This file is generated only once,
# and is not re-generated if converter is called multiple times.
#
# User is free to modify the file as much as necessary
#

# driftregion/iso14229 uses C11 static assertions in its official amalgamation.
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)


# Define the build type
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Debug")
endif()

set(CAN_SLOT "0" CACHE STRING "0=A, 1=B")
set_property(CACHE CAN_SLOT PROPERTY STRINGS 0 1)
if(CAN_SLOT STREQUAL "0")
    set(CAN_FLASH_ORIGIN "0x08010400")
elseif(CAN_SLOT STREQUAL "1")
    set(CAN_FLASH_ORIGIN "0x08210400")
else()
    message(FATAL_ERROR "CAN_SLOT must be 0 or 1")
endif()
set(CAN_FLASH_LENGTH "0x1F7B0")

# Set the project name
set(CMAKE_PROJECT_NAME Can)

# Enable compile command to ease indexing with e.g. clangd
set(CMAKE_EXPORT_COMPILE_COMMANDS TRUE)

# Core project settings
project(${CMAKE_PROJECT_NAME} LANGUAGES C ASM)
message("Build type: " ${CMAKE_BUILD_TYPE})

# Create an executable object type
add_executable(${CMAKE_PROJECT_NAME})

# Configure a per-build linker script so boot-slot presets cannot modify the
# canonical linker-script template used by normal firmware builds.
set(CAN_FLASH_LINKER_SCRIPT "${CMAKE_BINARY_DIR}/STM32U5a9xx_FLASH.ld")
configure_file(
    "${CMAKE_SOURCE_DIR}/STM32U5a9xx_FLASH.ld"
    "${CAN_FLASH_LINKER_SCRIPT}"
    @ONLY
)
target_link_options(${CMAKE_PROJECT_NAME} PRIVATE "-T${CAN_FLASH_LINKER_SCRIPT}")
set_property(TARGET ${CMAKE_PROJECT_NAME} APPEND PROPERTY LINK_DEPENDS
    "${CAN_FLASH_LINKER_SCRIPT}")

# Add STM32CubeMX generated sources
add_subdirectory(cmake/stm32cubemx)

# X-CUBE-EEPROM HAL1 API v9.0.0, https://www.st.com/en/embedded-software/x-cube-eeprom.html
set(st "${CMAKE_CURRENT_SOURCE_DIR}/Middlewares/ST/EEPROM_Emul")
target_sources(${CMAKE_PROJECT_NAME} PRIVATE
    "${st}/Core/eeprom_emul.c" "${st}/Porting/STM32U5/flash_interface.c")
target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE
    "${st}/Core" "${st}/Porting/STM32U5")
target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE FLASH_LINES_128B)

# Third-party libraries
include(cmake/thirdparty.cmake)

# Link directories setup
target_link_directories(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined library search paths
)

# The STM32CubeIDE/CMake toolchain normally provides CMAKE_OBJCOPY.  Resolve a
# PATH-only installation as a fallback, but never silently use the host
# objcopy for an ARM firmware image.
get_property(CAN_ARM_OBJCOPY_CACHE CACHE CAN_ARM_OBJCOPY PROPERTY VALUE)
if(CAN_ARM_OBJCOPY_CACHE AND IS_ABSOLUTE "${CAN_ARM_OBJCOPY_CACHE}")
    set(CMAKE_OBJCOPY "${CAN_ARM_OBJCOPY_CACHE}")
endif()
if(NOT CMAKE_OBJCOPY OR CMAKE_OBJCOPY MATCHES "-NOTFOUND$" OR
   NOT IS_ABSOLUTE "${CMAKE_OBJCOPY}")
    find_program(CAN_OBJCOPY_EXECUTABLE
        NAMES arm-none-eabi-objcopy st-arm-none-eabi-objcopy
    )
    if(CAN_OBJCOPY_EXECUTABLE)
        set(CMAKE_OBJCOPY "${CAN_OBJCOPY_EXECUTABLE}")
    endif()
endif()

if(NOT CMAKE_OBJCOPY OR CMAKE_OBJCOPY MATCHES "-NOTFOUND$")
    message(FATAL_ERROR
        "No ARM objcopy found. Configure STM32CubeIDE's GNU Arm toolchain "
        "or add arm-none-eabi-objcopy to PATH."
    )
endif()

# Add application source files (responsibility-based module directories)
target_sources(${CMAKE_PROJECT_NAME} PRIVATE
    boot/flash_map.c
    download/download.c
    download/erase_job.c
    security/security_access.c
    security/security_access_entropy_stm32.c
    security/security_token.c
    security/security_token_cose.c
    security/security_crypto_port.c
    transport/CO_driver_STM32.c
    transport/isotp_stm32.c
    ../third_party/iso14229/iso14229.c
    uds/uds_server.c
    watchdog/watchdog.c
)

# Add include paths (module directories + CubeMX Core/Inc)
target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/boot
    ${CMAKE_CURRENT_SOURCE_DIR}/download
    ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/iso14229
    ${CMAKE_CURRENT_SOURCE_DIR}/security
    ${CMAKE_CURRENT_SOURCE_DIR}/transport
    ${CMAKE_CURRENT_SOURCE_DIR}/uds
    ${CMAKE_CURRENT_SOURCE_DIR}/watchdog
)

# Add project symbols (macros)
target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE
    BOOT_ACTIVE_SLOT=${CAN_SLOT}
    _POSIX_C_SOURCE=200809L
    UDS_SYS=UDS_SYS_CUSTOM
    UDS_TP_ISOTP_C
    ISO_TP_DEFAULT_BLOCK_SIZE=8U
    ISO_TP_DEFAULT_ST_MIN_US=2000U
    ISO_TP_DEFAULT_RESPONSE_TIMEOUT_US=1000000U
    ISO_TP_FRAME_PADDING
    ISO_TP_FRAME_PADDING_VALUE=0x00
)

# Remove wrong libob.a library dependency when using cpp files
list(REMOVE_ITEM CMAKE_C_IMPLICIT_LINK_LIBRARIES ob)

# Add linked libraries
target_link_libraries(${CMAKE_PROJECT_NAME}
    stm32cubemx
    qbor
    tcose
    tinycrypt
)

# Post-build: generate .bin and .hex for STM32CubeIDE/CubeProgrammer and
# manual bootloader provisioning.
set(CAN_BIN_OUTPUT
    "${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_PROJECT_NAME}.bin"
)
set(CAN_HEX_OUTPUT
    "${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_PROJECT_NAME}.hex"
)
add_custom_command(TARGET ${CMAKE_PROJECT_NAME} POST_BUILD
    COMMAND "${CMAKE_OBJCOPY}" -O binary
            "$<TARGET_FILE:${CMAKE_PROJECT_NAME}>"
            "$<TARGET_FILE_DIR:${CMAKE_PROJECT_NAME}>/$<TARGET_FILE_BASE_NAME:${CMAKE_PROJECT_NAME}>.bin"
    COMMAND "${CMAKE_OBJCOPY}" -O ihex
            "$<TARGET_FILE:${CMAKE_PROJECT_NAME}>"
            "$<TARGET_FILE_DIR:${CMAKE_PROJECT_NAME}>/$<TARGET_FILE_BASE_NAME:${CMAKE_PROJECT_NAME}>.hex"
    BYPRODUCTS
            "${CAN_BIN_OUTPUT}"
            "${CAN_HEX_OUTPUT}"
    VERBATIM
    COMMENT "Generating .bin and .hex"
)
