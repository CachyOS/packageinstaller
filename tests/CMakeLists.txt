find_package(Qt6 REQUIRED COMPONENTS Test)

# Keep executables next to the staged themes
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")

add_pi_helper(cachyos-pi-helper-test)
target_compile_definitions(cachyos-pi-helper-test PRIVATE PI_HELPER_TESTING)

# Shared lib test target
add_library(pi-test-support OBJECT helperpath.cpp)
target_link_libraries(pi-test-support
    PUBLIC pi-frontend
    INTERFACE pi-frontend-plugin Qt6::Test pi_doctest_main)
target_compile_definitions(pi-test-support INTERFACE
    PKGLIST_FILE="${PROJECT_SOURCE_DIR}/pkglist.yaml"
    TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data"
    HELPER="$<TARGET_FILE:cachyos-pi-helper-test>")
add_dependencies(pi-test-support cachyos-pi-helper-test)

# recursively make targets for tests
file(GLOB suites CONFIGURE_DEPENDS test_*.cpp)
foreach(source IN LISTS suites)
    get_filename_component(stem "${source}" NAME_WLE)
    string(REGEX REPLACE "^test_" "" name "${stem}")

    qt_add_executable(test-${name} "${source}")
    target_link_libraries(test-${name} PRIVATE pi-test-support)
    add_test(NAME ${name} COMMAND test-${name} WORKING_DIRECTORY "${PROJECT_BINARY_DIR}")
    # Missing QTEST_MAIN can otherwise run doctest with no tests
    set_tests_properties(${name} PROPERTIES LABELS frontend
        FAIL_REGULAR_EXPRESSION "test cases: +0 [|]"
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endforeach()
