cmake_minimum_required(VERSION 3.10)

project(imx6-edge-gw
    VERSION 0.2.0
    LANGUAGES C CXX
)

set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(CMAKE_CROSSCOMPILING)
    set(DEFAULT_MOCK OFF)
else()
    set(DEFAULT_MOCK ON)
endif()

option(ENABLE_MOCK "Enable x86 mock HAL backend instead of real i.MX6ULL devices" ${DEFAULT_MOCK})

find_package(Threads REQUIRED)

if(ENABLE_MOCK)
    set(HAL_SOURCE app/src/hal/hal_mock.cpp)
else()
    set(HAL_SOURCE app/src/hal/hal_imx6.cpp)
endif()

add_executable(imx6-edge-gw
    app/src/main.cpp
    app/src/core/logger.cpp
    app/src/core/rule_engine.cpp
    app/src/network/protocol.cpp
    app/src/network/tcp_client.cpp
    ${HAL_SOURCE}
)

target_include_directories(imx6-edge-gw PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/app/include
)

target_compile_options(imx6-edge-gw PRIVATE
    -Wall
    -Wextra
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
    Threads::Threads
)

message(STATUS "=== imx6-edge-gw Build Summary ===")
message(STATUS "  Version        : ${PROJECT_VERSION}")
message(STATUS "  Cross-compiling: ${CMAKE_CROSSCOMPILING}")
message(STATUS "  CXX Compiler   : ${CMAKE_CXX_COMPILER}")
message(STATUS "  ENABLE_MOCK    : ${ENABLE_MOCK}")
message(STATUS "  HAL Backend    : ${HAL_SOURCE}")
# 仅在宿主机 x86 模式下编译并注册单元测试（方便直接跑 CTest 与 Valgrind）
if(NOT CMAKE_CROSSCOMPILING)
    enable_testing()

    add_executable(test_ring_buffer
        tests/test_ring_buffer.cpp
    )
    target_include_directories(test_ring_buffer PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/app/include
    )
    target_compile_options(test_ring_buffer PRIVATE
        -Wall
        -Wextra
    )
    target_link_libraries(test_ring_buffer PRIVATE
        Threads::Threads
    )

    add_test(NAME test_ring_buffer COMMAND test_ring_buffer)
    add_executable(test_logger
        tests/test_logger.cpp
        app/src/core/logger.cpp
    )
    target_include_directories(test_logger PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/app/include
    )
    target_compile_options(test_logger PRIVATE
        -Wall
        -Wextra
    )
    target_link_libraries(test_logger PRIVATE
        Threads::Threads
    )

    add_test(NAME test_logger COMMAND test_logger)    
    add_executable(test_rule_engine
        tests/test_rule_engine.cpp
        app/src/core/rule_engine.cpp
    )
    target_include_directories(test_rule_engine PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/app/include
    )
    target_compile_options(test_rule_engine PRIVATE
        -Wall
        -Wextra
    )
    add_test(NAME test_rule_engine COMMAND test_rule_engine)
        add_executable(test_protocol
        tests/test_protocol.cpp
        app/src/network/protocol.cpp
    )
    target_include_directories(test_protocol PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/app/include
    )
    target_compile_options(test_protocol PRIVATE
        -Wall
        -Wextra
    )
    add_test(NAME test_protocol COMMAND test_protocol)
endif()