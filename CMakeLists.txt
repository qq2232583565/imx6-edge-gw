cmake_minimum_required(VERSION 3.10)

project(imx6-edge-gw
    VERSION 0.1.0
    LANGUAGES C CXX
)

# 统一使用 C++11（Linaro gcc 4.9.4 对 C++11 支持完整，不支持 C++17）
set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 默认策略：交叉编译到板子时关闭 Mock；本机 x86 编译时默认开启 Mock
if(CMAKE_CROSSCOMPILING)
    set(DEFAULT_MOCK OFF)
else()
    set(DEFAULT_MOCK ON)
endif()

option(ENABLE_MOCK "Enable x86 mock HAL backend instead of real i.MX6ULL devices" ${DEFAULT_MOCK})

# 查找线程库（为 v0.2 多线程提前打底）
find_package(Threads REQUIRED)

# 主程序目标
add_executable(imx6-edge-gw
    app/src/main.cpp
)

target_include_directories(imx6-edge-gw PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/app/include
)

# 开启严格编译警告，编译期尽早暴露低级错误
target_compile_options(imx6-edge-gw PRIVATE
    -Wall
    -Wextra
)

# 将版本号和运行模式宏注入 C++ 源码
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

# 打印构建摘要，每次 cmake 配置一眼确认是否选对了编译器和模式
message(STATUS "=== imx6-edge-gw Build Summary ===")
message(STATUS "  Version        : ${PROJECT_VERSION}")
message(STATUS "  Cross-compiling: ${CMAKE_CROSSCOMPILING}")
message(STATUS "  CXX Compiler   : ${CMAKE_CXX_COMPILER}")
message(STATUS "  ENABLE_MOCK    : ${ENABLE_MOCK}")