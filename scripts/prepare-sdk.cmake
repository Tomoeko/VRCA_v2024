cmake_minimum_required(VERSION 3.20)
# Official archive identities from https://vrchat.github.io/packages/index.json.
set(sdk_version "3.7.2")
get_filename_component(repository "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(destination "${repository}/Files/Toolchains/VRChatSDK-${sdk_version}")
file(MAKE_DIRECTORY "${destination}")

function(fetch_package name sha256)
    set(archive "${destination}/${name}-${sdk_version}.zip")
    if(EXISTS "${archive}")
        file(SHA256 "${archive}" actual)
        if(NOT actual STREQUAL sha256)
            message(FATAL_ERROR "Existing SDK archive has the wrong SHA256: ${archive}")
        endif()
    else()
        file(DOWNLOAD
            "https://github.com/vrchat/packages/releases/download/${sdk_version}/${name}-${sdk_version}.zip"
            "${archive}" EXPECTED_HASH "SHA256=${sha256}" TLS_VERIFY ON STATUS status)
        list(GET status 0 code)
        if(NOT code EQUAL 0)
            message(FATAL_ERROR "SDK download failed: ${status}")
        endif()
    endif()
    if(NOT EXISTS "${destination}/${name}/package.json")
        file(MAKE_DIRECTORY "${destination}/${name}")
        file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${destination}/${name}")
    endif()
endfunction()

fetch_package(com.vrchat.base 6d5ed4b32f05703c9762a85045bd816cf8c6eba8b39102fad46becc576cf366f)
fetch_package(com.vrchat.avatars 9b33b7e8494910e86b99d53a853aea193a0534fbb4df32481c037f9bb0d9f83d)
configure_file("${repository}/resources/vrchat-sdk-3.7.2-scripts.tsv"
               "${destination}/script-map.tsv" COPYONLY)
configure_file("${repository}/resources/vrchat-sdk-3.7.2-manifest.json"
               "${destination}/manifest.json" COPYONLY)
message(STATUS "Prepared VRChat SDK ${sdk_version} at ${destination}")
