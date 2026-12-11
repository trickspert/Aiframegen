# Aero FrameGen for Windows (overlay .exe). Build from Linux with MinGW-w64:
#   cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake -DAFG_BUILD_VULKAN=OFF
#   cmake --build build-win --target AeroFrameGen
# or natively with MSVC/MinGW on Windows. Needs glslangValidator, spirv-cross and
# Python 3 on the build machine (to generate the HLSL); nothing at runtime
# beyond Windows 10 2004+ (d3dcompiler_47.dll ships with the OS).
afg_hlsl_shaders(afg_hlsl_d3d ${CMAKE_SOURCE_DIR}/shaders ${CMAKE_CURRENT_BINARY_DIR}/hlsl d3d)

add_executable(AeroFrameGen WIN32
  src/main.cpp src/session.cpp src/d3d_engine.cpp src/capture.cpp src/overlay.cpp src/games.cpp src/selftest.cpp
  app.rc)
add_dependencies(AeroFrameGen afg_hlsl_d3d)
target_include_directories(AeroFrameGen PRIVATE src ${CMAKE_CURRENT_BINARY_DIR}/hlsl ${CMAKE_SOURCE_DIR}/tests
  ${CMAKE_SOURCE_DIR}/tools/neural_look)  # app.rc embeds neural_look_xl.nlk (AI realism XL)
set_source_files_properties(app.rc PROPERTIES OBJECT_DEPENDS ${CMAKE_SOURCE_DIR}/tools/neural_look/neural_look_xl.nlk)
target_compile_definitions(AeroFrameGen PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
target_link_libraries(AeroFrameGen PRIVATE afg_core d3d11 dxgi dcomp gdiplus ole32 shell32 uuid)
if(MINGW)
  # One self-contained .exe: no libstdc++/winpthread DLLs to ship.
  target_link_options(AeroFrameGen PRIVATE -municode -static -static-libgcc -static-libstdc++ -s)
endif()
