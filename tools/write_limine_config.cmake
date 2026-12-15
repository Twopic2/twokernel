configure_file("${INPUT_CONFIG}" "${OUTPUT_CONFIG}" COPYONLY)

set(test_command "$ENV{TWOKERNEL_TEST_COMMAND}")
if(RUN_TESTS AND NOT test_command STREQUAL "")
    if(test_command MATCHES "[\r\n]")
        message(FATAL_ERROR "The kernel test command must fit on one line")
    endif()
    file(APPEND "${OUTPUT_CONFIG}" "    cmdline: ${test_command}\n")
endif()
