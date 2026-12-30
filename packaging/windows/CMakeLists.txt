find_program(OE_ISCC ISCC HINTS "$ENV{LOCALAPPDATA}/Programs/Inno Setup 7" "C:/Program Files/Inno Setup 7" REQUIRED)
set(preview "${PROJECT_VERSION}-alpha.1")
set(installer_name "OpenEmery-${preview}-win64-setup")
set(installer "${CMAKE_BINARY_DIR}/${installer_name}.exe")

function(preview_app target description icon)
  set(icon "${CMAKE_CURRENT_SOURCE_DIR}/${icon}.ico")
  target_compile_definitions(${target} PRIVATE OE_WINDOWS_PREVIEW)
  target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
  configure_file(OpenEmery.rc.in "${target}.rc" @ONLY)
  target_sources(${target} PRIVATE installed_game.cpp "${CMAKE_CURRENT_BINARY_DIR}/${target}.rc")
endfunction()

preview_app(oe-game "OpenEmery" OpenEmery)
preview_app(oe-bugsquasher "OpenEmery Bug Squasher" OpenEmery)
preview_app(oe-setup "OpenEmery Setup" OpenEmery)
if(TARGET oe-editor)
  preview_app(oe-editor "OpenEmery Editor" OpenEmeryEditor)
  # Keep the console for developer builds of the editor only.
  set_target_properties(oe-editor PROPERTIES WIN32_EXECUTABLE ON)
  target_link_options(oe-editor PRIVATE /ENTRY:mainCRTStartup)
  set(editor_args "/DEditor=$<SHELL_PATH:$<TARGET_FILE:oe-editor>>")
endif()

set(notices "${CMAKE_CURRENT_BINARY_DIR}/ThirdParty.txt")
file(WRITE "${notices}" "OpenEmery ${preview} - third-party notices\n")
function(notice name path)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
  file(READ "${path}" license)
  file(APPEND "${notices}" "\n===== ${name} =====\n\n${license}\n")
endfunction()
notice("CINT" "${PROJECT_SOURCE_DIR}/third_party/cint/COPYING")
notice("SMAA" "${PROJECT_SOURCE_DIR}/third_party/smaa/LICENSE.txt")
notice("utf8proc" "${utf8proc_SOURCE_DIR}/LICENSE.md")
notice("zlib" "${zlib_SOURCE_DIR}/LICENSE")
notice("pugixml" "${pugixml_SOURCE_DIR}/LICENSE.md")
notice("toml++" "${tomlplusplus_SOURCE_DIR}/LICENSE")
notice("stb" "${stb_SOURCE_DIR}/LICENSE")
notice("SDL3" "${sdl3_SOURCE_DIR}/LICENSE.txt")
notice("Dear ImGui" "${imgui_SOURCE_DIR}/LICENSE.txt")
notice("Jolt Physics" "${joltphysics_SOURCE_DIR}/LICENSE")
notice("Recast Navigation" "${recastnavigation_SOURCE_DIR}/License.txt")
notice("FreeType" "${freetype_SOURCE_DIR}/docs/FTL.TXT")
notice("RmlUi" "${rmlui_SOURCE_DIR}/LICENSE.txt")
notice("QuickJS-ng" "${quickjs_SOURCE_DIR}/LICENSE")
if(TARGET lunasvg)
  notice("LunaSVG" "${lunasvg_SOURCE_DIR}/LICENSE")
  notice("PlutoVG" "${lunasvg_SOURCE_DIR}/plutovg/LICENSE")
endif()
notice("cgltf" "${cgltf_SOURCE_DIR}/LICENSE")
notice("pl_mpeg" "${CMAKE_CURRENT_SOURCE_DIR}/pl_mpeg.txt")
notice("minimp3" "${minimp3_SOURCE_DIR}/LICENSE")
notice("Boost" "${boost_SOURCE_DIR}/LICENSE_1_0.txt")
notice("LibreSSL" "${libressl_SOURCE_DIR}/COPYING")
notice("mdns.h" "${mdns_SOURCE_DIR}/LICENSE")

if(TARGET oe-game-online)
  set(online_notices "${CMAKE_CURRENT_BINARY_DIR}/OnlineNotices.txt")
  add_custom_target(oe-windows-online
    COMMAND "${CMAKE_COMMAND}" "-DGO=${OE_GO}" "-DOUTPUT=${online_notices}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/OnlineNotices.cmake"
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/online"
    DEPENDS oe-game-online
    VERBATIM)
  set(online_args "/DOnline=$<SHELL_PATH:$<TARGET_FILE_DIR:oe-game>/oe-online.exe>"
                  "/DOnlineNotices=$<SHELL_PATH:${online_notices}>")
endif()

file(GLOB_RECURSE engine_data CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/data/engine/*")
# The mod SDK: what a mod author needs to build shaders, without a source checkout.
file(GLOB shader_sources CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/src/drivers/shaders/*")
add_custom_target(oe-windows-installer
  COMMAND "${OE_ISCC}" /Q "/O$<SHELL_PATH:${CMAKE_BINARY_DIR}>" "/F${installer_name}"
          "/DGame=$<SHELL_PATH:$<TARGET_FILE:oe-game>>" "/DSetup=$<SHELL_PATH:$<TARGET_FILE:oe-setup>>"
          "/DSquasher=$<SHELL_PATH:$<TARGET_FILE:oe-bugsquasher>>" "/DNotices=$<SHELL_PATH:${notices}>"
          "/DRoot=$<SHELL_PATH:${PROJECT_SOURCE_DIR}>"
          ${editor_args} ${online_args}
          "/DVersion=${preview}" "/DNumericVersion=${PROJECT_VERSION}.1"
          "${CMAKE_CURRENT_SOURCE_DIR}/OpenEmery.iss"
  DEPENDS oe-game oe-bugsquasher oe-setup OpenEmery.iss OpenEmery.ico ReadMe.txt "${notices}" "${PROJECT_SOURCE_DIR}/LICENSE" ${engine_data}
          ${shader_sources} "${PROJECT_SOURCE_DIR}/tools/compile_mod_shaders.py"
          "${PROJECT_SOURCE_DIR}/src/render/include/oe/render/ray_shared.h"
          "${PROJECT_SOURCE_DIR}/tools/compile_shaders.py" "${PROJECT_SOURCE_DIR}/docs/modding/graphics.md"
  BYPRODUCTS "${installer}"
  VERBATIM)
if(TARGET oe-editor)
  add_dependencies(oe-windows-installer oe-editor)
endif()
if(TARGET oe-windows-online)
  add_dependencies(oe-windows-installer oe-windows-online)
endif()
