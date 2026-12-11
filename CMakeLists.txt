cmake_minimum_required(VERSION 3.22)
project(aero_framegen LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(AFG_BUILD_VULKAN "Build the Vulkan compute engine and GPU tests" ON)
option(AFG_BUILD_TESTS "Build tests" ON)
option(AFG_HLSL_ROUNDTRIP "Also run the GPU tests on the Windows HLSL shaders (needs spirv-cross)" ON)

if(MSVC)
  add_compile_options(/W4)
else()
  add_compile_options(-Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
endif()

# ---- portable core (CPU reference + pacer) ----
add_library(afg_core STATIC core/src/framegen.cpp core/src/pacer.cpp core/src/post.cpp core/src/ai.cpp core/src/neural_look.cpp)
target_include_directories(afg_core PUBLIC core/include)

# ---- Vulkan engine (shared with Android) ----
if(AFG_BUILD_VULKAN)
  find_package(Vulkan REQUIRED)
  include(cmake/Shaders.cmake)
  afg_compile_shaders(afg_shaders ${CMAKE_CURRENT_SOURCE_DIR}/shaders ${CMAKE_CURRENT_BINARY_DIR}/spv)
  add_library(afg_vk STATIC vk/src/engine.cpp vk/src/context.cpp)
  target_include_directories(afg_vk PUBLIC vk/include ${CMAKE_CURRENT_BINARY_DIR}/spv)
  target_link_libraries(afg_vk PUBLIC afg_core Vulkan::Vulkan)
  add_dependencies(afg_vk afg_shaders)
endif()

# ---- Windows overlay app (.exe) ----
if(WIN32)
  include(cmake/Shaders.cmake)
  add_subdirectory(windows)
endif()

# ---- tools ----
add_executable(afg_cli tools/afg_cli.cpp)
target_link_libraries(afg_cli PRIVATE afg_core)
target_include_directories(afg_cli PRIVATE tests)
if(AFG_BUILD_VULKAN)
  target_link_libraries(afg_cli PRIVATE afg_vk)
  target_compile_definitions(afg_cli PRIVATE AFG_HAVE_VK=1)
endif()

# ---- tests ----
if(AFG_BUILD_TESTS)
  enable_testing()
  add_executable(test_core tests/test_core.cpp)
  target_link_libraries(test_core PRIVATE afg_core)
  add_test(NAME core COMMAND test_core)
  if(AFG_BUILD_VULKAN)
    add_executable(test_vk tests/test_vk.cpp)
    target_link_libraries(test_vk PRIVATE afg_vk)
    add_test(NAME vulkan COMMAND test_vk)
    find_program(AFG_HAVE_SPIRV_CROSS spirv-cross)
    if(AFG_HLSL_ROUNDTRIP AND AFG_HAVE_SPIRV_CROSS)
      # Same engine and tests, but the shaders are the HLSL the Windows build ships.
      afg_hlsl_shaders(afg_shaders_hlslrt ${CMAKE_CURRENT_SOURCE_DIR}/shaders ${CMAKE_CURRENT_BINARY_DIR}/spv_hlslrt vk)
      add_library(afg_vk_hlslrt STATIC vk/src/engine.cpp vk/src/context.cpp)
      target_include_directories(afg_vk_hlslrt PUBLIC vk/include ${CMAKE_CURRENT_BINARY_DIR}/spv_hlslrt)
      target_link_libraries(afg_vk_hlslrt PUBLIC afg_core Vulkan::Vulkan)
      add_dependencies(afg_vk_hlslrt afg_shaders_hlslrt)
      add_executable(test_vk_hlsl tests/test_vk.cpp)
      target_link_libraries(test_vk_hlsl PRIVATE afg_vk_hlslrt)
      add_test(NAME vulkan_hlsl COMMAND test_vk_hlsl)
    endif()
  endif()
endif()

# AI blend model: dataset generator / evaluator (see tools/train_ai.py)
add_executable(afg_aidata tools/afg_aidata.cpp)
target_link_libraries(afg_aidata PRIVATE afg_core)
target_include_directories(afg_aidata PRIVATE tests)
