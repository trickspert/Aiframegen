cmake_minimum_required(VERSION 3.22)
project(aero_framegen_android LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Repository root: core/, vk/, shaders/ are shared with the desktop build.
get_filename_component(AFG_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../../../.. ABSOLUTE)

include(${AFG_ROOT}/cmake/Shaders.cmake)
afg_compile_shaders(afg_shaders ${AFG_ROOT}/shaders ${CMAKE_CURRENT_BINARY_DIR}/spv)

add_library(afg_core STATIC ${AFG_ROOT}/core/src/framegen.cpp ${AFG_ROOT}/core/src/pacer.cpp ${AFG_ROOT}/core/src/post.cpp ${AFG_ROOT}/core/src/ai.cpp ${AFG_ROOT}/core/src/neural_look.cpp)
target_include_directories(afg_core PUBLIC ${AFG_ROOT}/core/include)

add_library(aerofg SHARED
  jni_bridge.cpp
  presenter.cpp
  ${AFG_ROOT}/vk/src/engine.cpp
  ${AFG_ROOT}/vk/src/context.cpp)
add_dependencies(aerofg afg_shaders)
target_include_directories(aerofg PRIVATE ${AFG_ROOT}/vk/include ${CMAKE_CURRENT_BINARY_DIR}/spv)
# Newer-than-minSdk NDK APIs are weak and guarded with __builtin_available.
target_compile_definitions(aerofg PRIVATE VK_USE_PLATFORM_ANDROID_KHR=1 __ANDROID_UNAVAILABLE_SYMBOLS_ARE_WEAK__)
target_compile_options(aerofg PRIVATE -Werror=unguarded-availability)
target_compile_options(aerofg PRIVATE -Wall -Wno-missing-field-initializers -Wno-unused-parameter)
target_link_libraries(aerofg afg_core vulkan android mediandk nativewindow log)
# 16 KB page-size compatibility (required for new Play uploads, harmless otherwise).
target_link_options(aerofg PRIVATE "-Wl,-z,max-page-size=16384")
