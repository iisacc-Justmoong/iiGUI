# Build output and temporary installation data have separate owned locations.
foreach(_required SOURCE BUILD RESOURCE_ROOT CORE_BUILD GUI_BUILD)
    if(NOT DEFINED ${_required})
        message(FATAL_ERROR "Missing ${_required}")
    endif()
endforeach()
file(REAL_PATH "${SOURCE}" _source_root)
file(REAL_PATH "${BUILD}" _build_root)
file(REAL_PATH "${RESOURCE_ROOT}" _resource_root)
set(_allowed_build "${_source_root}/build")
set(_allowed_resources "${_source_root}/resources/.state/verification")
cmake_path(IS_PREFIX _allowed_build "${_build_root}" NORMALIZE _inside_build)
cmake_path(IS_PREFIX _allowed_resources "${_resource_root}" NORMALIZE _inside_resources)
if(NOT _inside_build OR _build_root STREQUAL _allowed_build OR
   NOT _inside_resources OR _resource_root STREQUAL _allowed_resources)
    message(FATAL_ERROR "Package verification requires owned build/ and resource-state subdirectories")
endif()
set(_root "${_resource_root}/installed-consumer")
set(_build "${_build_root}")
set(_stage "${_root}/stage")
set(_relocated "${_root}/relocated")
file(MAKE_DIRECTORY "${_root}")
if(EXISTS "${_relocated}")
    message(FATAL_ERROR "Consumer verification destination already exists; use another build/ location")
endif()
foreach(_project IN ITEMS "${CORE_BUILD}" "${GUI_BUILD}")
    execute_process(COMMAND "${CMAKE_COMMAND}" --install "${_project}" --prefix "${_stage}"
        RESULT_VARIABLE _result OUTPUT_VARIABLE _output ERROR_VARIABLE _error)
    if(NOT _result EQUAL 0)
        message(FATAL_ERROR "Install failed: ${_output}\n${_error}")
    endif()
endforeach()
file(RENAME "${_stage}" "${_relocated}")
file(COPY "${SOURCE}/tests/consumer/" DESTINATION "${_root}/source")
set(_toolchain_args)
set(_clean_env "${CMAKE_COMMAND}" -E env --unset=CPATH --unset=CPLUS_INCLUDE_PATH
    --unset=C_INCLUDE_PATH --unset=LIBRARY_PATH --unset=LD_LIBRARY_PATH
    --unset=DYLD_LIBRARY_PATH --unset=DYLD_FALLBACK_LIBRARY_PATH
    --unset=DYLD_FRAMEWORK_PATH --unset=DYLD_FALLBACK_FRAMEWORK_PATH)
if(DEFINED TOOLCHAIN AND NOT TOOLCHAIN STREQUAL "")
    list(APPEND _toolchain_args "-DCMAKE_TOOLCHAIN_FILE=${TOOLCHAIN}")
    list(APPEND _clean_env --unset=PKG_CONFIG_PATH)
endif()
list(APPEND _clean_env --)
set(_vulkan_args)
foreach(_variable Vulkan_INCLUDE_DIR Vulkan_LIBRARY)
    # Native SDK dependencies are external to the relocated Core/iiGUI prefix.
    # Reuse this kit's target paths, never discover a different host Vulkan SDK.
    file(STRINGS "${GUI_BUILD}/CMakeCache.txt" _cache_line REGEX "^${_variable}:[^=]*=")
    if(_cache_line)
        string(REGEX REPLACE "^[^=]*=" "" _value "${_cache_line}")
        list(APPEND _vulkan_args "-D${_variable}=${_value}")
    endif()
endforeach()
execute_process(COMMAND ${_clean_env} "${CMAKE_COMMAND}" -S "${_root}/source" -B "${_build}" -G Ninja
    ${_toolchain_args} ${_vulkan_args}
    "-DCMAKE_PREFIX_PATH=${_relocated}" -DCMAKE_BUILD_TYPE=Release
    -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
    -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF
    -DCMAKE_DISABLE_FIND_PACKAGE_LVUI=ON -DCMAKE_DISABLE_FIND_PACKAGE_Qt5=ON -DCMAKE_DISABLE_FIND_PACKAGE_Qt6=ON
    -DCMAKE_DISABLE_FIND_PACKAGE_iiFileProviderNative=ON
    -DCMAKE_DISABLE_FIND_PACKAGE_iiFileProviderCoreIO=ON
    RESULT_VARIABLE _result OUTPUT_VARIABLE _output ERROR_VARIABLE _error)
if(NOT _result EQUAL 0)
    message(FATAL_ERROR "Consumer configure failed: ${_output}\n${_error}")
endif()
file(STRINGS "${_build}/CMakeCache.txt" _gui_dir REGEX "^iiGUI_DIR:PATH=")
file(STRINGS "${_build}/CMakeCache.txt" _core_dir REGEX "^iiSDKCore_DIR:PATH=")
if(NOT _gui_dir STREQUAL "iiGUI_DIR:PATH=${_relocated}/lib/cmake/iiGUI" OR
   NOT _core_dir STREQUAL "iiSDKCore_DIR:PATH=${_relocated}/lib/cmake/iiSDKCore")
    message(FATAL_ERROR "Consumer resolved a package outside its relocated prefix: ${_gui_dir}; ${_core_dir}")
endif()
execute_process(COMMAND ${_clean_env} "${CMAKE_COMMAND}" --build "${_build}" --parallel 4
    RESULT_VARIABLE _result OUTPUT_VARIABLE _output ERROR_VARIABLE _error)
if(NOT _result EQUAL 0)
    message(FATAL_ERROR "Consumer build failed: ${_output}\n${_error}")
endif()
file(STRINGS "${_build}/compile_commands.json" _commands)
if(_commands MATCHES "${SOURCE}/include" OR _commands MATCHES "${SOURCE}/src")
    message(FATAL_ERROR "Installed consumer accessed iiGUI source-tree headers")
endif()
# A stale cached Painter package must not override the bundled dependency.
set(_foreign_painter "${_root}/foreign-painter")
file(MAKE_DIRECTORY "${_foreign_painter}")
file(WRITE "${_foreign_painter}/iiGUIPainterConfig.cmake" "message(FATAL_ERROR \"Foreign Painter was selected\")\n")
execute_process(COMMAND ${_clean_env} "${CMAKE_COMMAND}" -S "${_root}/source" -B "${_build}/painter-check" -G Ninja
    ${_toolchain_args} ${_vulkan_args} "-DCMAKE_PREFIX_PATH=${_relocated}"
    "-DiiGUIPainter_DIR=${_foreign_painter}"
    RESULT_VARIABLE _result OUTPUT_VARIABLE _output ERROR_VARIABLE _error)
if(NOT _result EQUAL 0)
    message(FATAL_ERROR "Bundled Painter selection failed: ${_output}\n${_error}")
endif()
# Verify same-version header drift in a disposable copy, never the installed SDK.
set(_overlay "${_root}/alternate-core")
file(COPY "${_relocated}/include/iiSDKCore/Runtime/Execution.h" DESTINATION "${_overlay}/iiSDKCore/Runtime")
file(APPEND "${_overlay}/iiSDKCore/Runtime/Execution.h" "\n// Alternate execution contract\n")
execute_process(COMMAND ${_clean_env} "${CMAKE_COMMAND}" -S "${_root}/source" -B "${_build}/abi-check" -G Ninja
    ${_toolchain_args} ${_vulkan_args} "-DCMAKE_PREFIX_PATH=${_relocated}" "-DTEST_CORE_OVERLAY=${_overlay}"
    RESULT_VARIABLE _result OUTPUT_VARIABLE _output ERROR_VARIABLE _error)
if(_result EQUAL 0 OR NOT _error MATCHES "Runtime/Execution.h differs")
    message(FATAL_ERROR "Expected Core ABI mismatch: ${_output}\n${_error}")
endif()
if(SKIP_EXECUTION)
    message(STATUS "Installed C++23 consumer COMPILED using relocated packages: ${_relocated}; execution explicitly NOT RUN")
else()
    execute_process(COMMAND ${_clean_env} "${CMAKE_CTEST_COMMAND}" --test-dir "${_build}" --output-on-failure
        --output-junit "${_root}/tests.xml"
        RESULT_VARIABLE _result OUTPUT_VARIABLE _output ERROR_VARIABLE _error)
    if(NOT _result EQUAL 0)
        message(FATAL_ERROR "Consumer execution failed: ${_output}\n${_error}")
    endif()
    message(STATUS "${_output}")
    message(STATUS "Installed C++23 consumer passed using relocated packages: ${_relocated}")
endif()
