add_library(brain-core STATIC
    include/brain/documents.h
    src/documents.cpp
    include/brain/maplinks.h
    src/maplinks.cpp
    include/brain/area.h
    include/brain/backup.h
    include/brain/clock.h
    include/brain/contenthash.h
    include/brain/database.h
    include/brain/embedder.h
    include/brain/exporter.h
    include/brain/ids.h
    include/brain/paths.h
    include/brain/privacy.h
    include/brain/recallbudget.h
    include/brain/recallstats.h
    include/brain/proposalflags.h
    include/brain/result.h
    include/brain/scopes.h
    include/brain/search.h
    include/brain/secretfilter.h
    include/brain/store.h
    include/brain/types.h
    include/brain/version.h
    src/area.cpp
    src/backup.cpp
    src/clock.cpp
    src/contenthash.cpp
    src/database.cpp
    src/exporter.cpp
    src/ids.cpp
    src/internal_p.h
    src/migrations.cpp
    src/migrations_p.h
    src/paths.cpp
    src/privacy.cpp
    src/recallbudget.cpp
    src/recallstats.cpp
    src/provider.cpp
    include/brain/provider.h
    src/proposalflags.cpp
    src/reconcile.cpp
    include/brain/reconcile.h
    src/review.cpp
    include/brain/review.h
    src/batches.cpp
    include/brain/batches.h
    src/result.cpp
    src/scopes.cpp
    src/search.cpp
    src/searchterms.cpp
    src/searchterms_p.h
    src/secretfilter.cpp
    src/sqliteutil.cpp
    src/sqliteutil_p.h
    src/store.cpp
    src/types.cpp
    src/validation.cpp
    src/validation_p.h
    include/brain/t3threads.h
    src/t3threads.cpp
    src/version.cpp
    include/brain/notifications.h
    src/notifications.cpp
    include/brain/notechecks.h
    src/notechecks.cpp
    include/brain/audit.h
    src/audit.cpp
)

target_include_directories(brain-core
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_compile_definitions(brain-core PRIVATE BRAIN_VERSION="${PROJECT_VERSION}")

# SQLite stays private: nothing outside brain-core talks to the database directly.
target_link_libraries(brain-core
    PUBLIC Qt6::Core
    PRIVATE brain-sqlite
)

brain_enable_warnings(brain-core)
target_sources(brain-core PRIVATE src/imports.cpp src/learning.cpp src/refine.cpp)
