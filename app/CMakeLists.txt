find_package(Qt6 6.4 REQUIRED COMPONENTS Quick QuickControls2)
set(CMAKE_AUTOMOC ON)
add_library(brain-composer STATIC documentdraft.cpp documentdraft.h)
target_link_libraries(brain-composer PUBLIC brain-core Qt6::Gui)
if(APPLE)
    enable_language(OBJCXX)
    target_sources(brain-composer PRIVATE documentreader.mm desktop.mm desktop.h)
    set_source_files_properties(documentreader.mm desktop.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(brain-composer PRIVATE "-framework PDFKit" "-framework Vision" "-framework AppKit")
    set_target_properties(brain-composer PROPERTIES OBJCXX_STANDARD 17)
endif()
add_executable(brain-window MACOSX_BUNDLE main.cpp window.h cortex.cpp cortex.h atlaslayout.cpp atlaslayout.h)
if(APPLE)
    set_source_files_properties(icon/Brain.icns PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    target_sources(brain-window PRIVATE icon/Brain.icns)
    set_target_properties(brain-window PROPERTIES MACOSX_BUNDLE_ICON_FILE Brain.icns)
    configure_file(atlas/LICENSE Nilearn-LICENSE.txt COPYONLY)
    set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/Nilearn-LICENSE.txt" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    target_sources(brain-window PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/Nilearn-LICENSE.txt")
endif()
set_target_properties(brain-window PROPERTIES OUTPUT_NAME Brain MACOSX_BUNDLE_GUI_IDENTIFIER "local.brain.desktop"
    MACOSX_BUNDLE_BUNDLE_NAME "Brain"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")
qt_add_resources(brain-window ui PREFIX "/" FILES Main.qml SettingsView.qml MemoryMap.qml LiveAccess.qml FloatingMap.qml CollectionView.qml Glyph.qml atlas/cortex.bin atlas/LICENSE)
target_link_libraries(brain-window PRIVATE brain-composer brain-runtime Qt6::Quick Qt6::QuickControls2)
brain_enable_warnings(brain-window)
add_dependencies(brain-window brain)
add_custom_target(brain-bundle ALL
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:brain> $<TARGET_FILE_DIR:brain-window>/brain-cli${CMAKE_EXECUTABLE_SUFFIX}
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:brain-embed> $<TARGET_FILE_DIR:brain-window>
        DEPENDS brain-window brain brain-embed VERBATIM)
