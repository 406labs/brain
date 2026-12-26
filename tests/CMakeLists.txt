find_package(Qt6 6.4 REQUIRED COMPONENTS Test)

set(CMAKE_AUTOMOC ON)

# One Qt Test executable per area. Every test points BRAIN_DATA_DIR and BRAIN_CACHE_DIR at a
# temporary folder itself (see testsupport.h); the environment below is a second guard so that
# nothing can reach the real data folder even if a test forgets.
function(brain_add_test name)
    add_executable(${name} ${name}.cpp testsupport.h)
    target_link_libraries(${name} PRIVATE ${ARGN} brain-core Qt6::Test)
    brain_enable_warnings(${name})
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES
        ENVIRONMENT "BRAIN_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/unused-data;BRAIN_CACHE_DIR=${CMAKE_CURRENT_BINARY_DIR}/unused-cache"
        TIMEOUT 600
    )
endfunction()

brain_add_test(tst_foundation)
brain_add_test(tst_maplinks)
brain_add_test(tst_secretfilter)
brain_add_test(tst_store)
brain_add_test(tst_proposals)
brain_add_test(tst_concurrency)
brain_add_test(tst_scopes)
brain_add_test(tst_search)
brain_add_test(tst_backup)
brain_add_test(tst_export)
brain_add_test(tst_reconcile)
brain_add_test(tst_batches)
brain_add_test(tst_notechecks)
brain_add_test(tst_audit)
brain_add_test(tst_notifications)
brain_add_test(tst_stats)
brain_add_test(tst_learning brain-runtime)
brain_add_test(tst_integration brain-runtime)
target_sources(tst_integration PRIVATE ../cli/integration.cpp ../cli/guidance.cpp)
target_compile_definitions(tst_learning PRIVATE CLI_PATH="$<TARGET_FILE:brain>")
add_dependencies(tst_learning brain)

# The migration tests build a foreign SQLite file and run a failing migration, so they alone
# reach under brain-core's public interface.
brain_add_test(tst_migrations)
target_include_directories(tst_migrations PRIVATE "${PROJECT_SOURCE_DIR}/core/src" "${PROJECT_SOURCE_DIR}/third_party/sqlite")

brain_add_test(tst_cli)
target_compile_definitions(tst_cli PRIVATE CLI_PATH="$<TARGET_FILE:brain>" WINDOW_PATH="$<TARGET_FILE:brain-window>")
add_dependencies(tst_cli brain-window)

find_package(Qt6 6.4 REQUIRED COMPONENTS Quick QuickControls2)
brain_add_test(tst_window brain-composer brain-runtime Qt6::Quick Qt6::QuickControls2)
target_sources(tst_window PRIVATE ../app/window.h ../app/cortex.h ../app/cortex.cpp ../app/atlaslayout.cpp)
target_include_directories(tst_window PRIVATE ../app)
qt_add_resources(tst_window test_ui PREFIX "/" BASE "../app" FILES "../app/Main.qml" "../app/SettingsView.qml" "../app/MemoryMap.qml" "../app/LiveAccess.qml" "../app/FloatingMap.qml" "../app/CollectionView.qml" "../app/Glyph.qml" "../app/atlas/cortex.bin" "../app/atlas/LICENSE")
set_property(TEST tst_window APPEND PROPERTY ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")
if(APPLE)
    target_link_libraries(tst_window PRIVATE "-framework CoreServices")
endif()

if(APPLE)
    add_executable(tst_desktop tst_desktop.mm)
    set_target_properties(tst_desktop PROPERTIES OBJCXX_STANDARD 17)
    target_compile_options(tst_desktop PRIVATE -fobjc-arc)
    target_include_directories(tst_desktop PRIVATE ../app)
    target_link_libraries(tst_desktop PRIVATE brain-composer Qt6::Gui Qt6::Test "-framework AppKit")
    add_test(NAME tst_desktop COMMAND tst_desktop)
    set_tests_properties(tst_desktop PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

    add_executable(tst_macinstall tst_macinstall.mm)
    set_target_properties(tst_macinstall PROPERTIES OBJCXX_STANDARD 17)
    target_compile_options(tst_macinstall PRIVATE -fobjc-arc)
    target_link_libraries(tst_macinstall PRIVATE brain-macinstall brain-core Qt6::Test)
    add_dependencies(tst_macinstall brain-bundle)
    add_test(NAME tst_macinstall COMMAND tst_macinstall "$<TARGET_BUNDLE_DIR:brain-window>")
    set_tests_properties(tst_macinstall PROPERTIES TIMEOUT 60)
    add_test(NAME bundle_smoke COMMAND /bin/bash "${CMAKE_CURRENT_SOURCE_DIR}/bundle.sh"
             "$<TARGET_BUNDLE_DIR:brain-window>")
    set_tests_properties(bundle_smoke PROPERTIES TIMEOUT 60)
endif()

# Opt-in evaluation with locally staged weights, separate from the offline suite.
add_executable(recall_eval EXCLUDE_FROM_ALL recall_eval.cpp)
target_link_libraries(recall_eval PRIVATE brain-runtime Qt6::Test)
target_compile_definitions(recall_eval PRIVATE CLI_PATH="$<TARGET_FILE:brain>")
add_dependencies(recall_eval brain)
brain_enable_warnings(recall_eval)
