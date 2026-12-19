find_package(Qt6 6.4 REQUIRED COMPONENTS Quick QuickControls2)
set(CMAKE_AUTOMOC ON)
add_executable(brain-window MACOSX_BUNDLE main.cpp window.h)
set_target_properties(brain-window PROPERTIES OUTPUT_NAME Brain MACOSX_BUNDLE_GUI_IDENTIFIER "local.brain.desktop"
    MACOSX_BUNDLE_BUNDLE_NAME "Brain"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")
qt_add_resources(brain-window ui PREFIX "/" FILES Main.qml)
target_link_libraries(brain-window PRIVATE brain-runtime Qt6::Quick Qt6::QuickControls2)
brain_enable_warnings(brain-window)
add_dependencies(brain-window brain)
add_custom_target(brain-bundle ALL
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:brain> $<TARGET_FILE_DIR:brain-window>/brain-cli${CMAKE_EXECUTABLE_SUFFIX}
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:brain-embed> $<TARGET_FILE_DIR:brain-window>
        DEPENDS brain-window brain brain-embed VERBATIM)
