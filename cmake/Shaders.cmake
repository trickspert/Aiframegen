# Compiles shaders/*.comp to SPIR-V and emits <name>.spv.inc (comma-separated
# uint32 words) that C++ includes into a static array. Works with either
# glslangValidator (desktop) or glslc (Android NDK shader-tools).
function(afg_compile_shaders target src_dir out_dir)
  find_program(AFG_GLSLC glslc HINTS
    ${ANDROID_NDK}/shader-tools/linux-x86_64 ${ANDROID_NDK}/shader-tools/darwin-x86_64
    ${ANDROID_NDK}/shader-tools/windows-x86_64 ${CMAKE_ANDROID_NDK}/shader-tools/linux-x86_64)
  find_program(AFG_GLSLANG glslangValidator)
  file(GLOB shaders ${src_dir}/*.comp)
  file(GLOB includes ${src_dir}/*.glsl)
  file(MAKE_DIRECTORY ${out_dir})
  set(outputs)
  foreach(sh ${shaders})
    get_filename_component(name ${sh} NAME_WE)
    set(out ${out_dir}/${name}.spv.inc)
    if(AFG_GLSLC)
      add_custom_command(OUTPUT ${out}
        COMMAND ${AFG_GLSLC} --target-env=vulkan1.1 -O -mfmt=num -I${src_dir} -o ${out} ${sh}
        DEPENDS ${sh} ${includes} VERBATIM)
    elseif(AFG_GLSLANG)
      add_custom_command(OUTPUT ${out}
        COMMAND ${AFG_GLSLANG} --target-env vulkan1.1 -x -I${src_dir} -o ${out} ${sh}
        DEPENDS ${sh} ${includes} VERBATIM)
    else()
      message(FATAL_ERROR "Need glslc or glslangValidator to compile shaders")
    endif()
    list(APPEND outputs ${out})
  endforeach()
  add_custom_target(${target} DEPENDS ${outputs})
endfunction()

# HLSL path (Windows/D3D11). Shaders are written once in GLSL; SPIRV-Cross
# turns the SPIR-V into cs_5_0 HLSL (see cmake/gen_hlsl.py).
#   afg_hlsl_d3d:       <name>.hlsl.inc raw-string includes for windows/
#   afg_hlsl_roundtrip: the same HLSL compiled back to SPIR-V by glslang's HLSL
#                       front end, emitted as <name>.spv.inc so the Vulkan engine
#                       and its tests can run the exact HLSL the Windows build ships.
function(_afg_hlsl_tools)
  find_program(AFG_SPIRV_CROSS spirv-cross REQUIRED)
  find_program(AFG_GLSLANG glslangValidator REQUIRED)
  find_package(Python3 COMPONENTS Interpreter REQUIRED)
  set(AFG_PY ${Python3_EXECUTABLE} PARENT_SCOPE)
endfunction()

function(afg_hlsl_shaders target src_dir out_dir mode)
  _afg_hlsl_tools()
  file(GLOB shaders ${src_dir}/*.comp)
  file(GLOB includes ${src_dir}/*.glsl)
  file(MAKE_DIRECTORY ${out_dir})
  set(gen ${CMAKE_SOURCE_DIR}/cmake/gen_hlsl.py)
  set(outputs)
  foreach(sh ${shaders})
    get_filename_component(name ${sh} NAME_WE)
    set(spv ${out_dir}/${name}.glsl.spv)
    if(mode STREQUAL "d3d")
      set(out ${out_dir}/${name}.hlsl.inc)
      add_custom_command(OUTPUT ${out}
        COMMAND ${AFG_GLSLANG} --target-env vulkan1.1 -DAFG_NO_AI -I${src_dir} -o ${spv} ${sh}
        COMMAND ${AFG_PY} ${gen} ${AFG_SPIRV_CROSS} ${spv} ${out} d3d
        DEPENDS ${sh} ${includes} ${gen} VERBATIM)
    else()
      set(hl ${out_dir}/${name}.vk.hlsl)
      set(out ${out_dir}/${name}.spv.inc)
      add_custom_command(OUTPUT ${out}
        COMMAND ${AFG_GLSLANG} --target-env vulkan1.1 -I${src_dir} -o ${spv} ${sh}
        COMMAND ${AFG_PY} ${gen} ${AFG_SPIRV_CROSS} ${spv} ${hl} vk
        COMMAND ${AFG_GLSLANG} -D -S comp -e main --target-env vulkan1.1 -x -o ${out} ${hl}
        DEPENDS ${sh} ${includes} ${gen} VERBATIM)
    endif()
    list(APPEND outputs ${out})
  endforeach()
  add_custom_target(${target} DEPENDS ${outputs})
endfunction()
