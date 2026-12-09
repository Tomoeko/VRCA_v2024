cmake_minimum_required(VERSION 3.20)
project(VrcaTools VERSION 0.1.0 LANGUAGES C CXX)

include(CTest)
find_package(ZLIB REQUIRED)
add_subdirectory(tools/unity-cache-bridge)
if(APPLE)
    set(_vrca_cache_platform OSX)
elseif(WIN32)
    set(_vrca_cache_platform Windows)
else()
    set(_vrca_cache_platform Linux)
endif()
add_custom_target(vrca_cache_resources
    COMMAND "${CMAKE_COMMAND}" "-DPLUGIN=$<TARGET_FILE:vrca_unity_cache>"
        "-DDESTINATION=${CMAKE_BINARY_DIR}/share/vrca/cache-bridge"
        "-DPLATFORM=${_vrca_cache_platform}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/unity-cache-bridge/package.cmake"
    DEPENDS vrca_unity_cache VERBATIM)
option(VRCA_SANITIZERS "Enable address and undefined behavior sanitizers" OFF)
set(_vrca_testing ${BUILD_TESTING})
set(BUILD_TESTING OFF)
add_subdirectory(external/UnityCommon EXCLUDE_FROM_ALL)
set(BUILD_TESTING ${_vrca_testing})

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    resources/UnityValidation.cs resources/ShaderValidation.cs resources/ShaderVariantFilter.cs
    resources/ShaderInputValidation.cs resources/ShaderEditing.cs resources/MeshCache.cs
    resources/AnimationCache.cs)
file(READ resources/UnityValidation.cs VRCA_VALIDATION_CS)
file(READ resources/ShaderValidation.cs VRCA_SHADER_VALIDATION_CS)
file(READ resources/ShaderVariantFilter.cs VRCA_SHADER_FILTER_CS)
file(READ resources/ShaderInputValidation.cs VRCA_SHADER_INPUT_CS)
file(READ resources/ShaderEditing.cs VRCA_SHADER_EDITING_CS)
file(READ resources/MeshCache.cs VRCA_MESH_CACHE_CS)
file(READ resources/AnimationCache.cs VRCA_ANIMATION_CACHE_CS)
configure_file(resources/editor_resources.hpp.in generated/vrca_editor_resources.hpp @ONLY)

add_library(vrca_core
    src/name_references.cpp
    src/unity_common_bridge.c
    src/binary.cpp
    src/bundle.cpp
    src/serialized_file.cpp
    src/value.cpp
    src/inventory.cpp
    src/animation.cpp
    src/animation_compare.cpp
    src/animation_cache.cpp
    src/animation_hash.cpp
    src/controller.cpp
    src/controller_compare.cpp
    src/unity_yaml.cpp
    src/publication.cpp
    src/project.cpp
    src/project_names.cpp
    src/project_identity.cpp
    src/shader_compare.cpp
    src/shader_metadata_compare.cpp
    src/shader_export.cpp
    src/shader_input.cpp
    src/shader_catalog.cpp
    src/shader_editor.cpp
    src/shader_workflow.cpp
    src/mesh_cache.cpp
    src/cache_support.cpp
    src/shaders.cpp)
add_dependencies(vrca_core vrca_cache_resources)
target_compile_features(vrca_core PUBLIC cxx_std_20)
set_target_properties(vrca_core PROPERTIES CXX_EXTENSIONS OFF)
target_include_directories(vrca_core PUBLIC include PRIVATE src external/UnityCommon/src
    "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(vrca_core PRIVATE UnityCommon::serialized ZLIB::ZLIB)
if(MSVC)
    target_compile_options(vrca_core PRIVATE /W4 /WX)
else()
    target_compile_options(vrca_core PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
if(VRCA_SANITIZERS AND NOT MSVC)
    target_compile_options(vrca_core PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(vrca_core PUBLIC -fsanitize=address,undefined)
endif()
set(VRCA_DXBCSANDBOX_DIR "${CMAKE_CURRENT_SOURCE_DIR}/external/DXBCSandbox" CACHE PATH "Pinned first-party DXBCSandbox checkout")
if(EXISTS "${VRCA_DXBCSANDBOX_DIR}/CMakeLists.txt")
    set(_vrca_testing ${BUILD_TESTING})
    set(BUILD_TESTING OFF)
    add_subdirectory("${VRCA_DXBCSANDBOX_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/dxbc" EXCLUDE_FROM_ALL)
    set(BUILD_TESTING ${_vrca_testing})
    target_link_libraries(vrca_core PRIVATE DXBCSandbox::core)
    target_compile_definitions(vrca_core PUBLIC VRCA_WITH_DXBC=1)
endif()
add_executable(vrca src/main.cpp)
target_link_libraries(vrca PRIVATE vrca_core)
install(TARGETS vrca RUNTIME DESTINATION bin)
install(DIRECTORY "${CMAKE_BINARY_DIR}/share/vrca/cache-bridge" DESTINATION share/vrca)

if(BUILD_TESTING)
    add_executable(vrca_core_tests tests/core_tests.cpp)
    target_link_libraries(vrca_core_tests PRIVATE vrca_core)
    add_test(NAME vrca_core_tests COMMAND vrca_core_tests)
    add_executable(vrca_value_tests tests/value_tests.cpp)
    target_link_libraries(vrca_value_tests PRIVATE vrca_core)
    add_test(NAME vrca_value_tests COMMAND vrca_value_tests)
    add_executable(vrca_recovery_tests tests/recovery_tests.cpp)
    target_link_libraries(vrca_recovery_tests PRIVATE vrca_core)
    add_test(NAME vrca_recovery_tests COMMAND vrca_recovery_tests)
    add_executable(vrca_shader_input_tests tests/shader_input_tests.cpp)
    target_link_libraries(vrca_shader_input_tests PRIVATE vrca_core ZLIB::ZLIB)
    add_test(NAME vrca_shader_input_tests COMMAND vrca_shader_input_tests)
endif()
foreach(_vrca_target vrca vrca_core_tests vrca_value_tests vrca_recovery_tests vrca_shader_input_tests)
    if(TARGET ${_vrca_target})
        if(MSVC)
            target_compile_options(${_vrca_target} PRIVATE /W4 /WX)
        else()
            target_compile_options(${_vrca_target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
        endif()
    endif()
endforeach()
