CPMAddPackage(
    NAME doctest
    GITHUB_REPOSITORY doctest/doctest
    GIT_TAG v2.5.3
    EXCLUDE_FROM_ALL YES)

# doctest main is built once and shared by every test executable
add_library(pi_doctest_main STATIC unit.cpp)
target_include_directories(pi_doctest_main INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(pi_doctest_main PUBLIC project_options doctest::doctest)
target_compile_definitions(pi_doctest_main INTERFACE DOCTEST_CONFIG_SUPER_FAST_ASSERTS)

file(GLOB suites CONFIGURE_DEPENDS unit-*.cpp)
foreach(source IN LISTS suites)
    get_filename_component(stem "${source}" NAME_WLE)
    string(REGEX REPLACE "^unit-" "" name "${stem}")

    add_executable(test-pi-${name} "${source}")
    target_link_libraries(test-pi-${name} PRIVATE pi_doctest_main pi::pi project_warnings)
    add_test(NAME pi-${name} COMMAND test-pi-${name} --no-skip)
    set_tests_properties(pi-${name} PROPERTIES LABELS libpi)
endforeach()
