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
