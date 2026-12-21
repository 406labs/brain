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
if(APPLE)
    enable_language(OBJCXX)
endif()
add_subdirectory(app)
if(APPLE)
    add_library(brain-macinstall STATIC tools/macinstall.mm)
    set_target_properties(brain-macinstall PROPERTIES OBJCXX_STANDARD 17)
    target_compile_options(brain-macinstall PRIVATE -fobjc-arc)
    target_include_directories(brain-macinstall PUBLIC tools)
    target_link_libraries(brain-macinstall PUBLIC Qt6::Core "-framework AppKit")
    brain_enable_warnings(brain-macinstall)
    add_executable(brain-installer tools/install.cpp)
    target_link_libraries(brain-installer PRIVATE brain-macinstall)
    add_custom_target(install-brain
        COMMAND brain-installer --install "$<TARGET_BUNDLE_DIR:brain-window>"
        DEPENDS brain-bundle brain-installer VERBATIM)
    add_custom_target(refresh-brain-icon
        COMMAND brain-installer --refresh-icon
        DEPENDS brain-installer VERBATIM)
endif()

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
