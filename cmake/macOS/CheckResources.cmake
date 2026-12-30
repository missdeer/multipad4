# Check the staged application, including builds supplied to package-macos.sh.
set(config "${CMAKE_CURRENT_LIST_DIR}/../../config")
file(GLOB themes RELATIVE "${config}" "${config}/themes/*.xml")
if(NOT themes OR NOT IS_DIRECTORY "${resources}/themes")
  message(FATAL_ERROR "Missing MultiPad4 themes in ${resources}")
endif()
foreach(file IN ITEMS languages/default.xml ${themes})
  string(REGEX REPLACE "^languages/" "" target "${file}")
  execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${config}/${file}" "${resources}/${target}"
                  RESULT_VARIABLE mismatch)
  if(mismatch)
    message(FATAL_ERROR "Missing or outdated MultiPad4 resource: ${resources}/${target}")
  endif()
endforeach()
