# The official SQLite amalgamation. See README.md for the version and how to update it.
add_library(brain-sqlite STATIC sqlite3.c sqlite3.h)

target_include_directories(brain-sqlite PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

target_compile_definitions(brain-sqlite
    PUBLIC
        SQLITE_ENABLE_FTS5
        SQLITE_THREADSAFE=1
        SQLITE_DQS=0
        SQLITE_OMIT_LOAD_EXTENSION
        SQLITE_DEFAULT_FOREIGN_KEYS=1
    PRIVATE
        SQLITE_DEFAULT_FILE_PERMISSIONS=0600
)

# Not our code: no warnings from it in our build.
if(MSVC)
    target_compile_options(brain-sqlite PRIVATE /w)
else()
    target_compile_options(brain-sqlite PRIVATE -w)
endif()

set_target_properties(brain-sqlite PROPERTIES
    C_STANDARD 99
    POSITION_INDEPENDENT_CODE ON
    AUTOMOC OFF
)

find_package(Threads REQUIRED)
target_link_libraries(brain-sqlite PUBLIC Threads::Threads)
if(UNIX AND NOT APPLE)
    target_link_libraries(brain-sqlite PUBLIC m)
endif()
