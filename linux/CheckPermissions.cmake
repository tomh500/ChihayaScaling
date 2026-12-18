# DrvFS without metadata reports even installed /usr directories as world writable.
execute_process(COMMAND find "${CPACK_TEMPORARY_DIRECTORY}/usr" -perm /0022 -print -quit
                OUTPUT_VARIABLE unsafe COMMAND_ERROR_IS_FATAL ANY)
if(unsafe)
  message(FATAL_ERROR "Unsafe package permissions at ${unsafe}Use cmake --build . --target deb or cpack -B on a POSIX filesystem.")
endif()
