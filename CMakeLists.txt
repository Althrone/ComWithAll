cmake_minimum_required(VERSION 3.10)
project(ComWithAll C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

# ------------------------------------------------------------
# 构建类型: Debug(可gdb调试) / Release
#   -DCMAKE_BUILD_TYPE=Debug  →  -O0 -g3
#   -DCMAKE_BUILD_TYPE=Release→  -O2 -g
# ------------------------------------------------------------
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type: Debug or Release" FORCE)
endif()
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(PROJ_COMPILE_FLAGS -O0 -g3 -Wall -Wextra)
else()
    set(PROJ_COMPILE_FLAGS -O2 -g -Wall -Wextra)
endif()

if(CMAKE_C_COMPILER MATCHES "MSVC")
    message(FATAL_ERROR "请使用 MinGW-W64 编译器构建, 例如: cmake -G \"MinGW Makefiles\" -DCMAKE_C_COMPILER=...\\gcc.exe")
endif()

# MinGW-W64 工具链路径 (可 -DMINGW_BIN=... 覆盖)
set(MINGW_BIN "D:/Software/Work/Qt/Qt5.14.2/Tools/mingw730_64/bin" CACHE STRING "MinGW-W64 bin 目录")

# 输出目录统一为 bin/ (Debug/Release 共用, 保证 ini 配置一致)
set(BIN_OUT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/bin")

set(PROJECT_DIR "${CMAKE_CURRENT_SOURCE_DIR}")

# ------------------------------------------------------------
# 目标
# ------------------------------------------------------------
set(SOURCES
    src/main.c
    src/config.c
    src/fdcanfmt.c
    src/log.c
    src/randgen.c
    src/serial.c
    src/timer.c
    src/zcan.c
)

add_executable(comwithall ${SOURCES})

target_include_directories(comwithall PRIVATE
    "${PROJECT_DIR}/src"
    "${PROJECT_DIR}/zlgcan_x64"
    "${PROJECT_DIR}/CSerialPort"
)

target_compile_options(comwithall PRIVATE ${PROJ_COMPILE_FLAGS})

target_link_libraries(comwithall PRIVATE winmm)
set_target_properties(comwithall PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${BIN_OUT_DIR}"
    LINK_FLAGS "${PROJECT_DIR}/CSerialPort/libcserialport.dll ${PROJECT_DIR}/zlgcan_x64/zlgcan.dll"
)

# ------------------------------------------------------------
# 构建后拷贝运行时 DLL(已禁用) / kerneldlls 到输出目录
# ------------------------------------------------------------
add_custom_command(TARGET comwithall POST_BUILD
    # DLL 平铺到 bin/ 根 (exe 运行时直接在当前目录查找)
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${PROJECT_DIR}/CSerialPort/libcserialport.dll" "$<TARGET_FILE_DIR:comwithall>"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${PROJECT_DIR}/zlgcan_x64/zlgcan.dll" "$<TARGET_FILE_DIR:comwithall>"
    # ZLG 驱动 kerneldlls 也平铺到 bin/kerneldlls (与 zlgcan.dll 同 bin 根)
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${PROJECT_DIR}/zlgcan_x64/kerneldlls" "$<TARGET_FILE_DIR:comwithall>/kerneldlls"
    COMMENT "拷贝运行时 DLL(平铺)"
)

# ------------------------------------------------------------
# 单元测试 (可选)
# ------------------------------------------------------------
option(COMWITHALL_BUILD_TESTS "构建单元测试与工具" ON)
if(COMWITHALL_BUILD_TESTS)
    add_executable(unit_test
        tools/unit_test.c
        src/fdcanfmt.c
        src/randgen.c
    )
    target_include_directories(unit_test PRIVATE "${PROJECT_DIR}/src")
    target_compile_options(unit_test PRIVATE ${PROJ_COMPILE_FLAGS})
    set_target_properties(unit_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${BIN_OUT_DIR}")

    add_executable(serial_test
        tools/serial_test.c
        src/serial.c
        src/fdcanfmt.c
        src/timer.c
        src/config.c
        src/randgen.c
    )
    target_include_directories(serial_test PRIVATE "${PROJECT_DIR}/src" "${PROJECT_DIR}/CSerialPort")
    target_compile_options(serial_test PRIVATE ${PROJ_COMPILE_FLAGS})
    target_link_libraries(serial_test PRIVATE "${PROJECT_DIR}/CSerialPort/libcserialport.dll" winmm)
    set_target_properties(serial_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${BIN_OUT_DIR}")
endif()
