cmake_minimum_required(VERSION 3.10)

project(imx6-edge-gw
    VERSION 1.0.0
    LANGUAGES C CXX
)

set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(CMAKE_CROSSCOMPILING)
    set(DEFAULT_MOCK OFF)
    set(LIBMODBUS_PREFIX "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libmodbus/install-arm")
else()
    set(DEFAULT_MOCK ON)
    set(LIBMODBUS_PREFIX "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libmodbus/install-x86")
endif()

option(ENABLE_MOCK "Enable x86 mock HAL backend instead of real i.MX6ULL devices" ${DEFAULT_MOCK})

find_package(Threads REQUIRED)

# === 内嵌 SQLite3 Amalgamation 静态库 ===
set(SQLITE3_SRC "${CMAKE_CURRENT_SOURCE_DIR}/third_party/sqlite3/sqlite3.c")
if(NOT EXISTS "${SQLITE3_SRC}")
    message(FATAL_ERROR
        "Missing ${SQLITE3_SRC}. Please run: bash third_party/fetch_sqlite3.sh")
endif()

add_library(sqlite3_embed STATIC
    ${SQLITE3_SRC}
)
target_include_directories(sqlite3_embed PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/sqlite3
)
target_compile_definitions(sqlite3_embed PRIVATE
    SQLITE_THREADSAFE=1
    SQLITE_OMIT_LOAD_EXTENSION=1
)
set_source_files_properties(${SQLITE3_SRC} PROPERTIES COMPILE_FLAGS "-w")
target_link_libraries(sqlite3_embed PUBLIC
    Threads::Threads
)

# === 交叉编译 libmodbus 静态库 ===
set(LIBMODBUS_ARCHIVE "${LIBMODBUS_PREFIX}/lib/libmodbus.a")
if(NOT EXISTS "${LIBMODBUS_ARCHIVE}")
    message(FATAL_ERROR
        "Missing ${LIBMODBUS_ARCHIVE}. Please run: bash third_party/build_libmodbus.sh")
endif()

if(ENABLE_MOCK)
    set(HAL_SOURCE app/src/hal/hal_mock.cpp)
else()
    set(HAL_SOURCE app/src/hal/hal_imx6.cpp)
endif()

add_executable(imx6-edge-gw
    app/src/main.cpp
    app/src/core/logger.cpp
    app/src/core/rule_engine.cpp
    app/src/core/crash_handler.cpp
    app/src/network/protocol.cpp
    app/src/network/tcp_client.cpp
    app/src/storage/offline_store.cpp
    app/src/collector/modbus_collector.cpp
    app/src/watchdog/watchdog_guard.cpp
    app/src/core/ipc_server.cpp
    ${HAL_SOURCE}
)

target_include_directories(imx6-edge-gw PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/app/include
    ${LIBMODBUS_PREFIX}/include
)

# -g -funwind-tables -fno-omit-frame-pointer 与 -rdynamic 保证 ARM backtrace + addr2line 精确反解行号
target_compile_options(imx6-edge-gw PRIVATE
    -Wall
    -Wextra
    -g
    -funwind-tables
    -fno-omit-frame-pointer
)

target_compile_definitions(imx6-edge-gw PRIVATE
    GW_VERSION="${PROJECT_VERSION}"
)

if(ENABLE_MOCK)
    target_compile_definitions(imx6-edge-gw PRIVATE GW_ENABLE_MOCK=1)
else()
    target_compile_definitions(imx6-edge-gw PRIVATE GW_ENABLE_MOCK=0)
endif()

target_link_libraries(imx6-edge-gw PRIVATE
    -rdynamic
    sqlite3_embed
    ${LIBMODBUS_ARCHIVE}
    Threads::Threads
)

message(STATUS "=== imx6-edge-gw Build Summary ===")
message(STATUS "  Version        : ${PROJECT_VERSION}")
message(STATUS "  Cross-compiling: ${CMAKE_CROSSCOMPILING}")
message(STATUS "  CXX Compiler   : ${CMAKE_CXX_COMPILER}")
message(STATUS "  ENABLE_MOCK    : ${ENABLE_MOCK}")
message(STATUS "  HAL Backend    : ${HAL_SOURCE}")
message(STATUS "  libmodbus      : ${LIBMODBUS_ARCHIVE}")

if(NOT CMAKE_CROSSCOMPILING)
    enable_testing()

    add_executable(test_ring_buffer tests/test_ring_buffer.cpp)
    target_include_directories(test_ring_buffer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/app/include)
    target_compile_options(test_ring_buffer PRIVATE -Wall -Wextra)
    target_link_libraries(test_ring_buffer PRIVATE Threads::Threads)
    add_test(NAME test_ring_buffer COMMAND test_ring_buffer)

    add_executable(test_logger tests/test_logger.cpp app/src/core/logger.cpp)
    target_include_directories(test_logger PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/app/include)
    target_compile_options(test_logger PRIVATE -Wall -Wextra)
    target_link_libraries(test_logger PRIVATE Threads::Threads)
    add_test(NAME test_logger COMMAND test_logger)

    add_executable(test_rule_engine tests/test_rule_engine.cpp app/src/core/rule_engine.cpp)
    target_include_directories(test_rule_engine PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/app/include)
    target_compile_options(test_rule_engine PRIVATE -Wall -Wextra)
    add_test(NAME test_rule_engine COMMAND test_rule_engine)

    add_executable(test_protocol tests/test_protocol.cpp app/src/network/protocol.cpp)
    target_include_directories(test_protocol PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/app/include)
    target_compile_options(test_protocol PRIVATE -Wall -Wextra)
    add_test(NAME test_protocol COMMAND test_protocol)

    add_executable(test_offline_store
        tests/test_offline_store.cpp
        app/src/storage/offline_store.cpp
    )
    target_include_directories(test_offline_store PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/app/include)
    target_compile_options(test_offline_store PRIVATE -Wall -Wextra)
    target_link_libraries(test_offline_store PRIVATE sqlite3_embed Threads::Threads)
    add_test(NAME test_offline_store COMMAND test_offline_store)

    add_executable(test_reliability
        tests/test_reliability.cpp
        app/src/core/logger.cpp
        app/src/core/crash_handler.cpp
        app/src/watchdog/watchdog_guard.cpp
    )
    target_include_directories(test_reliability PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/app/include)
    target_compile_options(test_reliability PRIVATE -Wall -Wextra -g -funwind-tables)
    target_link_libraries(test_reliability PRIVATE -rdynamic Threads::Threads)
    add_test(NAME test_reliability COMMAND test_reliability)
endif()
    add_executable(test_ipc_server
        tests/test_ipc_server.cpp
        app/src/core/logger.cpp
        app/src/core/ipc_server.cpp
    )
    target_include_directories(test_ipc_server PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/app/include)
    target_compile_options(test_ipc_server PRIVATE -Wall -Wextra)
    target_link_libraries(test_ipc_server PRIVATE Threads::Threads)
    add_test(NAME test_ipc_server COMMAND test_ipc_server)
    # === 可选编译：LVGL 8.3.11 工业触摸屏监控看板 APP (imx6-edge-gw-ui) ===
set(LVGL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lvgl")
if(EXISTS "${LVGL_DIR}/lvgl.h")
    file(GLOB_RECURSE LVGL_SOURCES "${LVGL_DIR}/src/*.c")
    add_library(lvgl_embed STATIC ${LVGL_SOURCES})
    target_include_directories(lvgl_embed PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/ui
        ${LVGL_DIR}
    )
    target_compile_definitions(lvgl_embed PUBLIC LV_CONF_INCLUDE_SIMPLE)
    target_compile_options(lvgl_embed PRIVATE -O2 -std=gnu99 -w)

    add_executable(imx6-edge-gw-ui
        ui/ui_main.cpp
        ui/fb_evdev_hal.cpp
    )
    target_include_directories(imx6-edge-gw-ui PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/ui
        ${LVGL_DIR}
    )
    target_compile_options(imx6-edge-gw-ui PRIVATE -Wall -Wextra -O2)
    target_link_libraries(imx6-edge-gw-ui PRIVATE
        lvgl_embed
        m
        Threads::Threads
    )
    message(STATUS "  LVGL HMI UI    : ENABLED (imx6-edge-gw-ui)")
endif()