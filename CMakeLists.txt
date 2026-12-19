cmake_minimum_required(VERSION 3.21)

project(Brain VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

find_package(Qt6 6.4 REQUIRED COMPONENTS Core)

# -Wall -Wextra on our own targets only; third_party is compiled with warnings off.
function(brain_enable_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
endfunction()

include(CTest)

add_subdirectory(third_party/sqlite)
add_subdirectory(core)
add_subdirectory(runtime)
add_subdirectory(cli)
add_subdirectory(app)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
