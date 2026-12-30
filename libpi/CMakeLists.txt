##
## Small qt-free lib/backend. For now mostly copy of GUCC code.
##
set(CMAKE_AUTOMOC OFF)
set(CMAKE_AUTOUIC OFF)
set(CMAKE_AUTORCC OFF)

include(CheckCXXSymbolExists)
include(CMakePushCheckState)

cmake_push_check_state(RESET)
set(CMAKE_REQUIRED_LIBRARIES PkgConfig::LIBALPM)
check_cxx_symbol_exists(alpm_option_get_physical_architectures "alpm.h" PI_HAVE_ALPM_PHYSICAL_ARCHS)
check_cxx_symbol_exists(alpm_pkg_get_installed_db "alpm.h" PI_HAVE_ALPM_INSTALLED_DB)
cmake_pop_check_state()

add_compile_definitions(
    $<$<BOOL:${PI_HAVE_ALPM_PHYSICAL_ARCHS}>:PI_HAVE_ALPM_PHYSICAL_ARCHS>
    $<$<BOOL:${PI_HAVE_ALPM_INSTALLED_DB}>:PI_HAVE_ALPM_INSTALLED_DB>)

# header-only
add_library(pi_names INTERFACE include/pi/cctype_wrapper.hpp include/pi/names.hpp)
add_library(pi::names ALIAS pi_names)
target_include_directories(pi_names INTERFACE include)

add_library(pi STATIC
    include/pi/alpm.hpp src/alpm.cpp
    src/alpm_plan.cpp
    include/pi/conf.hpp src/conf.cpp
    include/pi/error.hpp src/error.cpp
    include/pi/file_utils.hpp src/file_utils.cpp
    include/pi/json.hpp src/json.cpp
    include/pi/pacman_conf.hpp src/pacman_conf.cpp
    include/pi/process.hpp src/process.cpp
    include/pi/ranges_utils.hpp
    include/pi/string_utils.hpp src/string_utils.cpp
    include/pi/theme.hpp include/pi/theme_roles.hpp src/theme.cpp
    include/pi/update_notice.hpp src/update_notice.cpp
    include/pi/url.hpp src/url.cpp)
add_library(pi::pi ALIAS pi)
target_include_directories(pi PUBLIC include)
target_include_directories(pi PRIVATE src)
target_link_libraries(pi PUBLIC pi::names fmt::fmt spdlog::spdlog rapidjson PkgConfig::LIBALPM
    PRIVATE Boost::pfr project_options project_warnings)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
