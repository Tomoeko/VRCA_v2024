cmake_minimum_required(VERSION 3.20)
if(NOT EXISTS "${UNITY_EDITOR}" OR NOT DEFINED TEST_DIRECTORY)
    message(FATAL_ERROR "Set UNITY_EDITOR and a new TEST_DIRECTORY")
endif()
get_filename_component(test_directory "${TEST_DIRECTORY}" ABSOLUTE)
if(EXISTS "${test_directory}")
    message(FATAL_ERROR "Refusing an existing test directory: ${test_directory}")
endif()
get_filename_component(repository "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
file(MAKE_DIRECTORY "${test_directory}/Assets/Editor" "${test_directory}/ProjectSettings"
                    "${test_directory}/Packages")
file(WRITE "${test_directory}/ProjectSettings/ProjectVersion.txt" "m_EditorVersion: 2022.3.22f1\n")
file(WRITE "${test_directory}/Packages/manifest.json" "{\"dependencies\":{}}\n")
configure_file("${repository}/resources/ShaderEditing.cs"
               "${test_directory}/Assets/Editor/VrcaShaderEditing.cs" COPYONLY)
configure_file("${CMAKE_CURRENT_LIST_DIR}/ShaderEditingTests.cs"
               "${test_directory}/Assets/Editor/VrcaShaderEditingTests.cs" COPYONLY)
execute_process(COMMAND "${UNITY_EDITOR}" -batchmode -nographics -quit
    -projectPath "${test_directory}" -executeMethod VrcaShaderEditingTests.Run
    -logFile "${test_directory}/unity.log"
    RESULT_VARIABLE result TIMEOUT 300)
if(NOT result STREQUAL "0" OR NOT EXISTS "${test_directory}/passed.json")
    message(FATAL_ERROR "Shader editing checks failed (${result}); see ${test_directory}/unity.log")
endif()
file(READ "${test_directory}/passed.json" report)
string(JSON passed GET "${report}" passed)
string(JSON checks GET "${report}" checks)
if(NOT passed OR NOT checks EQUAL 8)
    message(FATAL_ERROR "Incomplete shader editing checks")
endif()
message(STATUS "Passed ${checks} shader editing checks")
