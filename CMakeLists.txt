cmake_minimum_required(VERSION 3.22)

#
# This file is generated only once,
# and is not re-generated if converter is called multiple times.
#
# User is free to modify the file as much as necessary
#

# Setup compiler settings
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)


# Define the build type
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Debug")
endif()

# Set the project name
set(CMAKE_PROJECT_NAME F767IGT6-RTOS-LVGL-LCD-DCMI)

# Enable compile command to ease indexing with e.g. clangd
set(CMAKE_EXPORT_COMPILE_COMMANDS TRUE)

# Core project settings
project(${CMAKE_PROJECT_NAME})
message("Build type: " ${CMAKE_BUILD_TYPE})

# Enable CMake support for ASM and C languages
enable_language(C ASM)

# Create an executable object type
add_executable(${CMAKE_PROJECT_NAME})

# Add STM32CubeMX generated sources
add_subdirectory(cmake/stm32cubemx)

# ---------------------------------------------------------------------------
# 应用层与中间件
# 应用与 bootloader 共用 GCC/CMake 工具链，源文件清单集中维护在本文件及
# cmake/stm32cubemx/CMakeLists.txt。
# ---------------------------------------------------------------------------
set(APP_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/App/app_tasks.c
    ${CMAKE_CURRENT_SOURCE_DIR}/App/led/app_led.c
    ${CMAKE_CURRENT_SOURCE_DIR}/App/log/app_log.c
    ${CMAKE_CURRENT_SOURCE_DIR}/App/ota/app_ota.c
    ${CMAKE_CURRENT_SOURCE_DIR}/App/ota/ota_crc.c
    ${CMAKE_CURRENT_SOURCE_DIR}/App/ota/ota_storage.c
    ${CMAKE_CURRENT_SOURCE_DIR}/App/ota/qspi_nor.c
    ${CMAKE_CURRENT_SOURCE_DIR}/App/lvgl/app_lvgl.c
    ${CMAKE_CURRENT_SOURCE_DIR}/App/lvgl/app_font_cn_14.c
    ${CMAKE_CURRENT_SOURCE_DIR}/App/lvgl/app_font_cn_24.c
    ${CMAKE_CURRENT_SOURCE_DIR}/App/touch/touch_detect.c
    ${CMAKE_CURRENT_SOURCE_DIR}/App/camera/app_camera.c
    ${CMAKE_CURRENT_SOURCE_DIR}/App/camera/camera_util.c
    ${CMAKE_CURRENT_SOURCE_DIR}/App/camera/sccb.c
    ${CMAKE_CURRENT_SOURCE_DIR}/App/camera/pcf8574.c
    ${CMAKE_CURRENT_SOURCE_DIR}/App/camera/ov2640.c
    ${CMAKE_CURRENT_SOURCE_DIR}/App/sensor/app_sensor.c
    ${CMAKE_CURRENT_SOURCE_DIR}/App/sensor/rs485_port.c
    ${CMAKE_CURRENT_SOURCE_DIR}/App/sensor/modbus_rtu.c
    ${CMAKE_CURRENT_SOURCE_DIR}/App/sensor/weather.c
    ${CMAKE_CURRENT_SOURCE_DIR}/App/sensor/inclinometer.c
    ${CMAKE_CURRENT_SOURCE_DIR}/App/sensor/anemometer.c
    ${CMAKE_CURRENT_SOURCE_DIR}/App/sensor/tts_cx815s.c
    ${CMAKE_CURRENT_SOURCE_DIR}/App/sensor/tts_report.c
)

set(FREERTOS_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/FreeRTOS/Source/tasks.c
    ${CMAKE_CURRENT_SOURCE_DIR}/FreeRTOS/Source/queue.c
    ${CMAKE_CURRENT_SOURCE_DIR}/FreeRTOS/Source/list.c
    ${CMAKE_CURRENT_SOURCE_DIR}/FreeRTOS/Source/timers.c
    ${CMAKE_CURRENT_SOURCE_DIR}/FreeRTOS/Source/event_groups.c
    ${CMAKE_CURRENT_SOURCE_DIR}/FreeRTOS/Source/stream_buffer.c
    ${CMAKE_CURRENT_SOURCE_DIR}/FreeRTOS/Source/portable/GCC/ARM_CM7/r0p1/port.c
    ${CMAKE_CURRENT_SOURCE_DIR}/FreeRTOS/Source/portable/MemMang/heap_4.c
)

# LVGL 源码树含 483 个 .c，其中大量是其他芯片/OS 的移植分支，
# 在本工程中只会被预处理成空对象（实测空对象占 72%）。
# 采用"排除法"而不是白名单：保留全部通用代码，只剔除明确的平台分支，
# 避免漏掉 lv_init 无条件引用的模块（如 lv_bin_decoder）导致链接失败。
file(GLOB_RECURSE LVGL_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/LVGL/lvgl/src/*.c
)

# 平台驱动（Linux/SDL/X11/Wayland/Windows/UEFI/NuttX/QNX/MIPI 屏/NXP/Renesas/ST LTDC）
# 注意：fs 不能排除 —— lv_init 无条件调用 lv_fs_init，lv_bin_decoder 也依赖 lv_fs_*。
list(FILTER LVGL_SOURCES EXCLUDE REGEX "/src/(drivers|libs|debugging|others)/")
# 芯片专属 2D 加速（convert 不能排除：lv_draw_buf 依赖 lv_draw_buf_convert_premultiply）
list(FILTER LVGL_SOURCES EXCLUDE REGEX
    "/src/draw/(nanovg|nema_gfx|vg_lite|nxp|eve|renesas|sifli|espressif|opengles|sdl|dma2d)/")
list(FILTER LVGL_SOURCES EXCLUDE REGEX "/src/draw/sw/blend/(arm2d|neon|riscv_v|sve2)/")
# 非 LV_OS_NONE 的操作系统适配
list(FILTER LVGL_SOURCES EXCLUDE REGEX
    "/src/osal/lv_(freertos|cmsis_rtos2|linux|mqx|pthread|rtthread|sdl2|windows)\\.c$")
# 未启用的字体引擎与字体文件（lv_conf.h 只开 Montserrat 14 与 20）
list(FILTER LVGL_SOURCES EXCLUDE REGEX
    "/src/font/(freetype|tiny_ttf|imgfont|binfont_loader|font_manager)/")
list(FILTER LVGL_SOURCES EXCLUDE REGEX
    "/src/font/lv_font_(montserrat_(8|10|12|16|18|22|24|26|28|28_compressed|30|32|34|36|38|40|42|44|46|48|14_aligned)|dejavu_16_persian_hebrew|source_han_sans_sc_1[46]_cjk|unscii_(8|16))\\.c$")
# widgets 与 layouts 不能排除：
#   - LV_USE_THEME_DEFAULT 的 theme_apply 引用 menu/tabview/spinbox/tileview/win/led/scale/msgbox 等控件类
#   - lv_init 无条件调用 lv_span_stack_init
#   - lv_layout_init 无条件调用 lv_flex_init / lv_grid_init，且 app_lvgl.c 的启动动画使用 flex 布局
# 非 builtin 的标准库实现
list(FILTER LVGL_SOURCES EXCLUDE REGEX "/src/stdlib/(clib|micropython|rtthread|uefi)/")
# 未启用的图片解码器
list(FILTER LVGL_SOURCES EXCLUDE REGEX "/src/image/svg/")
list(FILTER LVGL_SOURCES EXCLUDE REGEX
    "/src/image/lv_(libjpeg_turbo|libpng|libwebp|lodepng|tjpgd)\\.c$")

list(APPEND LVGL_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/LVGL/lv_port_disp.c
    ${CMAKE_CURRENT_SOURCE_DIR}/LVGL/lv_port_indev.c
)
list(LENGTH LVGL_SOURCES LVGL_SOURCE_COUNT)
message("LVGL compile units after filtering: " ${LVGL_SOURCE_COUNT})

# Link directories setup
target_link_directories(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined library search paths
)

# Add sources to executable
target_sources(${CMAKE_PROJECT_NAME} PRIVATE
    ${APP_SOURCES}
    ${FREERTOS_SOURCES}
    ${LVGL_SOURCES}
)

# Add include paths
target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/App
    ${CMAKE_CURRENT_SOURCE_DIR}/FreeRTOS/Source/include
    ${CMAKE_CURRENT_SOURCE_DIR}/FreeRTOS/Source/portable/GCC/ARM_CM7/r0p1
    ${CMAKE_CURRENT_SOURCE_DIR}/FreeRTOS/Config
    ${CMAKE_CURRENT_SOURCE_DIR}/LVGL
    ${CMAKE_CURRENT_SOURCE_DIR}/LVGL/lvgl
    ${CMAKE_CURRENT_SOURCE_DIR}/LVGL/lvgl/include
)

# Add project symbols (macros)
target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined symbols
)

# Remove wrong libob.a library dependency when using cpp files
list(REMOVE_ITEM CMAKE_C_IMPLICIT_LINK_LIBRARIES ob)

# Add linked libraries
target_link_libraries(${CMAKE_PROJECT_NAME}
    stm32cubemx

    # Add user defined libraries
)

target_link_options(${CMAKE_PROJECT_NAME} PRIVATE
    "-T${CMAKE_CURRENT_SOURCE_DIR}/STM32F767xx_FLASH.ld"
    "-Wl,-Map=${CMAKE_PROJECT_NAME}.map"
)

if(CMAKE_OBJCOPY)
    add_custom_command(TARGET ${CMAKE_PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary
                "$<TARGET_FILE:${CMAKE_PROJECT_NAME}>"
                "${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_PROJECT_NAME}.bin"
        BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_PROJECT_NAME}.bin"
        VERBATIM
    )
endif()

option(BUILD_BOOTLOADER "Build the resident OTA bootloader" ON)
if(BUILD_BOOTLOADER)
    add_executable(F767IGT6-Bootloader
        ${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/Src/main.c
        ${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/Src/clock.c
        ${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/Src/interrupts.c
        ${CMAKE_CURRENT_SOURCE_DIR}/Core/Src/quadspi.c
        ${CMAKE_CURRENT_SOURCE_DIR}/App/ota/ota_crc.c
        ${CMAKE_CURRENT_SOURCE_DIR}/App/ota/ota_storage.c
        ${CMAKE_CURRENT_SOURCE_DIR}/App/ota/qspi_nor.c
        ${CMAKE_CURRENT_SOURCE_DIR}/startup_stm32f767xx.s
    )

    target_include_directories(F767IGT6-Bootloader PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/App
    )

    target_compile_options(F767IGT6-Bootloader PRIVATE
        -Wall
        -fdata-sections
        -ffunction-sections
        -fstack-usage
    )

    target_link_libraries(F767IGT6-Bootloader PRIVATE
        stm32cubemx
        STM32_Drivers
        ${TOOLCHAIN_LINK_LIBRARIES}
    )

    target_link_options(F767IGT6-Bootloader PRIVATE
        "-T${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/STM32F767xx_BOOT.ld"
        "-Wl,-Map=F767IGT6-Bootloader.map"
    )

    set_target_properties(F767IGT6-Bootloader PROPERTIES
        ADDITIONAL_CLEAN_FILES F767IGT6-Bootloader.map
    )
endif()

find_program(OPENOCD_EXECUTABLE NAMES openocd)
if(NOT OPENOCD_EXECUTABLE)
    set(OPENOCD_EXECUTABLE openocd)
endif()
set(OPENOCD_CONFIG ${CMAKE_CURRENT_SOURCE_DIR}/OpenOCD/stm32f767igt6.cfg)

add_custom_target(flash-app
    COMMAND ${OPENOCD_EXECUTABLE}
            -f ${OPENOCD_CONFIG}
            -c "init"
            -c "reset halt"
            -c "program $<TARGET_FILE:${CMAKE_PROJECT_NAME}> verify reset exit"
    DEPENDS ${CMAKE_PROJECT_NAME}
    USES_TERMINAL
    VERBATIM
)

if(BUILD_BOOTLOADER)
    add_custom_target(flash-bootloader
        COMMAND ${OPENOCD_EXECUTABLE}
                -f ${OPENOCD_CONFIG}
                -c "init"
                -c "reset halt"
                -c "program $<TARGET_FILE:F767IGT6-Bootloader> verify reset exit"
        DEPENDS F767IGT6-Bootloader
        USES_TERMINAL
        VERBATIM
    )

    add_custom_target(flash-all
        COMMAND ${OPENOCD_EXECUTABLE}
                -f ${OPENOCD_CONFIG}
                -c "init"
                -c "reset halt"
                -c "program $<TARGET_FILE:F767IGT6-Bootloader> verify"
                -c "program $<TARGET_FILE:${CMAKE_PROJECT_NAME}> verify reset exit"
        DEPENDS F767IGT6-Bootloader ${CMAKE_PROJECT_NAME}
        USES_TERMINAL
        VERBATIM
    )
endif()
