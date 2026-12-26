cmake_minimum_required(VERSION 3.16)
project(nexus_rt LANGUAGES C CXX)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)

add_library(nexus_r5_router_sil STATIC
    firmware/r5_router/nexus_r5_router.cpp
)
target_include_directories(nexus_r5_router_sil PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/shared/include
    ${CMAKE_CURRENT_SOURCE_DIR}/firmware/r5_router
)
target_compile_options(nexus_r5_router_sil PRIVATE -O3 -fno-exceptions -fno-rtti -Wall -Wextra)

add_library(nexus_core STATIC
    a53/src/layer1/hw_profiler_mmio.cpp
    a53/src/layer1/openamp_bus.cpp
    a53/src/layer2/node_controller.cpp
    a53/src/layer2/openamp_gateway.cpp
    a53/src/layer3/topology_fsm.cpp
    a53/src/layer3/nexus_runtime.cpp
)
target_include_directories(nexus_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/shared/include
    ${CMAKE_CURRENT_SOURCE_DIR}/firmware/r5_router
    ${CMAKE_CURRENT_SOURCE_DIR}/a53/include/layer1
    ${CMAKE_CURRENT_SOURCE_DIR}/a53/include/layer2
    ${CMAKE_CURRENT_SOURCE_DIR}/a53/include/layer2/primitives
    ${CMAKE_CURRENT_SOURCE_DIR}/a53/include/layer3
)
target_compile_options(nexus_core PRIVATE -O3 -Wall -Wextra)
target_link_libraries(nexus_core PUBLIC nexus_r5_router_sil Threads::Threads)
if(UNIX)
    target_link_libraries(nexus_core PUBLIC rt)
endif()

add_executable(nexus_daemon a53/apps/nexus_daemon.cpp)
target_link_libraries(nexus_daemon PRIVATE nexus_core)
if(WIN32)
    target_link_libraries(nexus_daemon PRIVATE ws2_32)
endif()

add_executable(nexus_scale_bench a53/apps/nexus_scale_bench.cpp)
target_link_libraries(nexus_scale_bench PRIVATE nexus_core)

add_executable(nexus_eval_bench a53/apps/nexus_eval_bench.cpp)
target_link_libraries(nexus_eval_bench PRIVATE nexus_core)
if(WIN32)
    target_link_libraries(nexus_eval_bench PRIVATE ws2_32)
endif()

# ThrowTheSwitch Unity v2.6.1 (MIT) with RAII-safe C++20 adapter
add_library(nexus_unity_cpp20 STATIC
    third_party/unity/src/unity.c
    tests/unity_cpp/unity_cpp_bridge.cpp
)
target_include_directories(nexus_unity_cpp20 PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/unity_cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/unity/src
)
target_compile_definitions(nexus_unity_cpp20 PUBLIC UNITY_INCLUDE_CONFIG_H)
target_compile_options(nexus_unity_cpp20 PRIVATE -O2 -fexceptions -Wall -Wextra)

enable_testing()

foreach(suite
    unity_test_primitives
    unity_test_openamp_vring
    unity_test_dynamic_topology
    unity_test_hw_profiler
    unity_test_scaling_model
    unity_test_lean_equivalence
)
    add_executable(${suite} tests/${suite}.cpp)
    target_link_libraries(${suite} PRIVATE nexus_core nexus_unity_cpp20)
    target_compile_options(${suite} PRIVATE -O2 -Wall -Wextra)
    add_test(NAME ${suite} COMMAND ${suite})
endforeach()
