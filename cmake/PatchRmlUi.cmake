# In conditions of pages, text is true unless it is empty, "0" or "false", as people who write
# JavaScript expect (data-if="message"). RmlUi 6.3 takes only "1" and "true". Run in RmlUi's source
# folder; running it again changes nothing.
foreach(file Source/Core/DataExpression.cpp Source/Core/DataViewDefault.cpp)
  file(READ "${file}" text)
  string(REGEX REPLACE "([A-Za-z_]+)\\.Get<bool>\\(\\)"
    "\\1.Get<bool>(\\1.GetType() == Variant::STRING && !\\1.Get<String>().empty())" patched "${text}")
  if(NOT patched STREQUAL text)
    file(WRITE "${file}" "${patched}")
  endif()
endforeach()
