# Called in online/ after building the helper. Match the actual Go module graph.
set(ENV{CGO_ENABLED} 0)
execute_process(COMMAND "${GO}" env GOROOT OUTPUT_VARIABLE root
                OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${GO}" list -mod=readonly -deps -f
                "{{if and .Module (not .Module.Main)}}{{.Module.Dir}}{{end}}" ./cmd/oe-online
                OUTPUT_VARIABLE dirs OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
string(REPLACE "\n" ";" dirs "${dirs}")
list(REMOVE_DUPLICATES dirs)
file(READ "${root}/LICENSE" license)
file(WRITE "${OUTPUT}" "Go runtime and standard library\n\n${license}\n")
foreach(dir IN LISTS dirs)
  file(TO_CMAKE_PATH "${dir}" path)
  file(READ "${path}/LICENSE" license)
  get_filename_component(name "${path}" NAME)
  file(APPEND "${OUTPUT}" "\n===== ${name} =====\n\n${license}\n")
  file(GLOB extras "${path}/LICENSES/*.txt")
  foreach(extra IN LISTS extras)
    file(READ "${extra}" license)
    file(APPEND "${OUTPUT}" "\n${license}\n")
  endforeach()
endforeach()
