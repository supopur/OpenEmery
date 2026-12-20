find_program(OE_MAKENSIS makensis HINTS "C:/Program Files (x86)/NSIS" REQUIRED)
set(preview "${PROJECT_VERSION}-alpha.1")
set(installer "${CMAKE_BINARY_DIR}/OpenEmery-${preview}-win64-setup.exe")

# Use the normal C runtime startup and main(argc, argv), without a console window.
set_target_properties(oe-game PROPERTIES WIN32_EXECUTABLE ON)
target_link_options(oe-game PRIVATE /ENTRY:mainCRTStartup)
target_compile_definitions(oe-game PRIVATE OE_WINDOWS_PREVIEW)
configure_file(OpenEmery.rc.in OpenEmery.rc @ONLY)
target_sources(oe-game PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/OpenEmery.rc")

set(notices "${CMAKE_CURRENT_BINARY_DIR}/ThirdParty.txt")
file(WRITE "${notices}" "OpenEmery ${preview} - third-party notices\n")
function(notice name path)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
  file(READ "${path}" license)
  file(APPEND "${notices}" "\n===== ${name} =====\n\n${license}\n")
endfunction()
notice("CINT" "${PROJECT_SOURCE_DIR}/third_party/cint/COPYING")
notice("SMAA" "${PROJECT_SOURCE_DIR}/third_party/smaa/LICENSE.txt")
notice("zlib" "${zlib_SOURCE_DIR}/LICENSE")
notice("pugixml" "${pugixml_SOURCE_DIR}/LICENSE.md")
notice("toml++" "${tomlplusplus_SOURCE_DIR}/LICENSE")
notice("stb" "${stb_SOURCE_DIR}/LICENSE")
notice("SDL3" "${sdl3_SOURCE_DIR}/LICENSE.txt")
notice("Dear ImGui" "${imgui_SOURCE_DIR}/LICENSE.txt")
notice("Jolt Physics" "${joltphysics_SOURCE_DIR}/LICENSE")
notice("cgltf" "${cgltf_SOURCE_DIR}/LICENSE")
notice("pl_mpeg" "${CMAKE_CURRENT_SOURCE_DIR}/pl_mpeg.txt")
notice("minimp3" "${minimp3_SOURCE_DIR}/LICENSE")
notice("Boost" "${boost_SOURCE_DIR}/LICENSE_1_0.txt")
notice("LibreSSL" "${libressl_SOURCE_DIR}/COPYING")
notice("mdns.h" "${mdns_SOURCE_DIR}/LICENSE")

add_custom_command(OUTPUT "${installer}"
  COMMAND "${OE_MAKENSIS}" /V2 /WX "/DOUTPUT=$<SHELL_PATH:${installer}>"
          "/DGAME=$<SHELL_PATH:$<TARGET_FILE:oe-game>>" "/DNOTICES=$<SHELL_PATH:${notices}>"
          "/DVERSION=${preview}" "/DNUMERIC_VERSION=${PROJECT_VERSION}.1"
          "${CMAKE_CURRENT_SOURCE_DIR}/OpenEmery.nsi"
  DEPENDS oe-game OpenEmery.nsi ReadMe.txt "${notices}" "${PROJECT_SOURCE_DIR}/LICENSE"
  VERBATIM)
add_custom_target(oe-windows-installer DEPENDS "${installer}")
