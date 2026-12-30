cmake_minimum_required(VERSION 3.14)
project(prevabs_integration_tests NONE)

enable_testing()

# Path to prevabs must be supplied by the caller (-DPREVABS=<path>).
set(PREVABS "" CACHE FILEPATH "Path to prevabs executable")
set(PREVABS_ARGS "" CACHE STRING "Extra arguments passed to prevabs")
if(NOT EXISTS "${PREVABS}")
    message(FATAL_ERROR
        "prevabs executable not found. Supply its path:\n"
        "  cmake -S . -B build -DPREVABS=../../build_msvc/Release/prevabs.exe")
endif()

# Parse one INDEX.txt and register a CTest entry for every file under 'main'.
function(register_tests dir_name)
    set(test_dir   "${CMAKE_SOURCE_DIR}/${dir_name}")
    set(index_file "${test_dir}/INDEX.txt")
    if(NOT EXISTS "${index_file}")
        return()
    endif()

    file(READ "${index_file}" content)
    string(REPLACE "\r\n" "\n" content "${content}")
    string(REPLACE "\r"   "\n" content "${content}")
    string(REPLACE "\n"   ";"  lines   "${content}")

    set(in_main FALSE)
    foreach(line IN LISTS lines)
        string(STRIP "${line}" line)
        if(line STREQUAL "main")
            set(in_main TRUE)
        elseif(line STREQUAL "support" OR line STREQUAL "")
            set(in_main FALSE)
        elseif(in_main AND line MATCHES "^- ")
            string(SUBSTRING "${line}" 2 -1 xml_file)
            get_filename_component(base "${xml_file}" NAME_WE)
            add_test(
                NAME             "${dir_name}/${base}"
                COMMAND          "${PREVABS}" -i "${xml_file}" --hm ${PREVABS_ARGS}
                WORKING_DIRECTORY "${test_dir}"
            )
            # PREVABS_SEGMENT_PATH makes each laminate segment emit its
            # branch trajectory (<case>.<segment>.segment.path.txt) — which
            # conditional path it took through buildAreas. Cheap: text only,
            # no SVG/JSON dump (that needs PREVABS_SEGMENT_DUMP).
            set_tests_properties("${dir_name}/${base}" PROPERTIES
                TIMEOUT 15
                LABELS  "${dir_name}"
                ENVIRONMENT "PREVABS_SEGMENT_PATH=1"
            )
            # Optional check of the element orientations in <case>.sg.
            if(EXISTS "${test_dir}/${base}.theta1.txt")
                add_test(
                    NAME "${dir_name}/${base}.theta1"
                    COMMAND "${CMAKE_COMMAND}"
                        -DTEST_DIR:PATH=${test_dir}
                        -DCASE_NAME=${base}
                        -P "${CMAKE_SOURCE_DIR}/CheckTheta1.cmake"
                )
                set_tests_properties("${dir_name}/${base}" PROPERTIES
                    FIXTURES_SETUP "${dir_name}/${base}.sg")
                set_tests_properties("${dir_name}/${base}.theta1" PROPERTIES
                    FIXTURES_REQUIRED "${dir_name}/${base}.sg"
                    TIMEOUT 15
                    LABELS "${dir_name}"
                )
            endif()
            message(STATUS "  registered: ${dir_name}/${base}")
        endif()
    endforeach()
endfunction()

function(register_logging_checks dir_name)
    set(test_dir "${CMAKE_SOURCE_DIR}/${dir_name}")
    file(GLOB check_files
        RELATIVE "${test_dir}"
        "${test_dir}/*.check.txt"
    )

    foreach(check_file IN LISTS check_files)
        get_filename_component(case_name "${check_file}" NAME_WE)
        string(REPLACE ".check" "" case_name "${case_name}")
        add_test(
            NAME "${dir_name}/${case_name}.logcheck"
            COMMAND "${CMAKE_COMMAND}"
                -DPREVABS:FILEPATH=${PREVABS}
                "-DPREVABS_ARGS:STRING=${PREVABS_ARGS}"
                -DTEST_DIR:PATH=${test_dir}
                -DCASE_NAME=${case_name}
                -P "${CMAKE_SOURCE_DIR}/RunLoggingCase.cmake"
            WORKING_DIRECTORY "${test_dir}"
        )
        set_tests_properties("${dir_name}/${case_name}.logcheck" PROPERTIES
            TIMEOUT 15
            LABELS  "${dir_name};logging"
        )
        message(STATUS "  registered logcheck: ${dir_name}/${case_name}.logcheck")
    endforeach()
endfunction()

# Command-line conventions (no input file needed). Each passes on its output.
add_test(NAME cli/version COMMAND "${PREVABS}" --version)
add_test(NAME cli/version_short COMMAND "${PREVABS}" -V)
set_tests_properties(cli/version cli/version_short PROPERTIES
    PASS_REGULAR_EXPRESSION "^[0-9]+\\.[0-9]+\\.[0-9]+")
# -v (old --visualize) and --ver (now --solver-version) must be rejected.
add_test(NAME cli/no_short_v
    COMMAND "${PREVABS}" -i none.xml --hm -v)
add_test(NAME cli/no_ver
    COMMAND "${PREVABS}" -i none.xml --hm --ver 3.0)
set_tests_properties(cli/no_short_v cli/no_ver PROPERTIES
    PASS_REGULAR_EXPRESSION "not expected")
set_tests_properties(cli/version cli/version_short cli/no_short_v cli/no_ver
    PROPERTIES TIMEOUT 15 LABELS cli)

# Discover every t* subdirectory and register its tests.
file(GLOB _dirs
    LIST_DIRECTORIES TRUE
    RELATIVE "${CMAKE_SOURCE_DIR}"
    "${CMAKE_SOURCE_DIR}/t*"
)
foreach(_dir IN LISTS _dirs)
    if(IS_DIRECTORY "${CMAKE_SOURCE_DIR}/${_dir}")
        register_tests("${_dir}")
        register_logging_checks("${_dir}")
    endif()
endforeach()
