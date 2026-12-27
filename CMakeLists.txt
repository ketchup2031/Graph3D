cmake_minimum_required(VERSION 3.24)
project(Graph3D VERSION 0.5.0 LANGUAGES CXX)

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Network)
if(Qt6_VERSION VERSION_GREATER_EQUAL 7)
    message(FATAL_ERROR "Graph3D requires Qt 6")
endif()
find_package(OpenCASCADE REQUIRED COMPONENTS
    FoundationClasses ModelingData ModelingAlgorithms Visualization ApplicationFramework DataExchange)
if(NOT OpenCASCADE_MAJOR_VERSION EQUAL 7 OR OpenCASCADE_MINOR_VERSION LESS 9)
    message(FATAL_ERROR "Graph3D requires Open CASCADE Technology 7.9 or newer within 7.x")
endif()

add_library(graph3d_geometry STATIC
    src/geometry/PreviewBox.cpp
    src/geometry/Primitives.cpp
    src/geometry/SketchModeling.cpp
    src/geometry/SketchCurves.cpp
    src/geometry/SketchConstraints.cpp
    src/geometry/PartFeatures.cpp
    src/geometry/DirectFeatures.cpp
    src/geometry/Fastener.cpp
    src/geometry/SheetMetal.cpp
    src/geometry/SurfaceModeling.cpp
    src/geometry/AdvancedModeling.cpp
    src/geometry/BodyTransform.cpp
    src/geometry/Assembly.cpp src/geometry/AssemblyMates.cpp)
target_compile_features(graph3d_geometry PUBLIC cxx_std_20)
set_target_properties(graph3d_geometry PROPERTIES CXX_EXTENSIONS OFF)
if(WIN32)
    # OCCT 7 headers use M_PI and related constants from the Windows CRT.
    target_compile_definitions(graph3d_geometry PUBLIC _USE_MATH_DEFINES)
endif()
target_include_directories(graph3d_geometry PUBLIC src)
target_include_directories(graph3d_geometry SYSTEM PUBLIC "${OpenCASCADE_INCLUDE_DIR}")
target_link_libraries(graph3d_geometry PUBLIC TKBRep TKMath TKernel PRIVATE TKPrim TKTopAlgo TKBO TKFillet TKShHealing TKG3d TKOffset TKGeomBase TKGeomAlgo)

add_library(graph3d_document STATIC src/document/Document.cpp src/document/Flange.cpp src/document/Formula.cpp src/document/Configuration.cpp src/document/MaterialsAnnotations.cpp)
set_target_properties(graph3d_document PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(graph3d_document PUBLIC graph3d_geometry)

add_library(graph3d_drawing STATIC src/drawing/Lettering.cpp src/drawing/Projection.cpp src/drawing/ProjectedEdges.cpp src/drawing/ModelReference.cpp src/drawing/ModelViews.cpp src/drawing/DrawingSheet.cpp src/drawing/Draft.cpp src/drawing/DraftCurves.cpp src/drawing/Specification.cpp src/drawing/SpecificationDocument.cpp)
qt_add_resources(graph3d_drawing drawing_fonts PREFIX "/" FILES
    resources/fonts/Graph3DTechnical-Italic.ttf
    resources/fonts/DejaVuSans.ttf resources/fonts/DejaVuSans-Bold.ttf
    resources/fonts/DejaVuSans-Oblique.ttf resources/fonts/DejaVuSans-BoldOblique.ttf
    resources/fonts/DejaVuSerif.ttf resources/fonts/DejaVuSerif-Bold.ttf
    resources/fonts/DejaVuSerif-Italic.ttf resources/fonts/DejaVuSerif-BoldItalic.ttf
    resources/fonts/DejaVuSansMono.ttf resources/fonts/DejaVuSansMono-Bold.ttf
    resources/fonts/DejaVuSansMono-Oblique.ttf resources/fonts/DejaVuSansMono-BoldOblique.ttf)
set_target_properties(graph3d_drawing PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(graph3d_drawing PUBLIC graph3d_geometry Qt6::Gui PRIVATE TKHLR TKG3d TKTopAlgo TKGeomBase TKPrim TKBO)

add_library(graph3d_io STATIC src/io/FileIO.cpp src/io/ProjectIO.cpp src/io/LinkedComponents.cpp src/io/PortableAssembly.cpp src/io/Exchange.cpp src/io/StructuredExchange.cpp src/io/DraftIO.cpp src/io/DxfIO.cpp src/io/DwgIO.cpp src/io/ModelViewsIO.cpp src/io/AssemblyDrawingIO.cpp src/io/SpecificationIO.cpp src/io/FlatDrawing.cpp src/io/BatchExport.cpp src/io/ModelCheck.cpp)
set_target_properties(graph3d_io PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(graph3d_io PUBLIC graph3d_document Qt6::Core
    PRIVATE graph3d_drawing TKDESTEP TKDEIGES TKDESTL TKXCAF TKLCAF TKXSBase TKMesh TKTopAlgo)

add_executable(Graph3D WIN32 src/app/main.cpp)
set_target_properties(Graph3D PROPERTIES CXX_EXTENSIONS OFF)
target_compile_definitions(Graph3D PRIVATE GRAPH3D_VERSION="${PROJECT_VERSION}")
qt_add_resources(Graph3D app_icon PREFIX "/" FILES resources/icons/graph3d.png)
if(WIN32)
    enable_language(RC)
    set(GRAPH3D_ICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/graph3d.ico")
    configure_file(resources/Graph3D.rc.in Graph3D.rc @ONLY)
    set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/Graph3D.rc"
        PROPERTIES OBJECT_DEPENDS "${GRAPH3D_ICON}")
    target_sources(Graph3D PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/Graph3D.rc")
endif()
add_library(graph3d_model_tools STATIC src/mcp/ModelTools.cpp)
set_target_properties(graph3d_model_tools PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(graph3d_model_tools PUBLIC graph3d_document PRIVATE graph3d_io graph3d_drawing Qt6::Gui TKTopAlgo TKGeomBase)

add_library(graph3d_ui STATIC src/gui/DocumentWindow.cpp src/gui/DocumentWindow.h src/gui/MainWindow.cpp src/gui/SketchEditor.cpp
    src/gui/AiChatDock.cpp src/gui/AiChatDock.h src/ai/ChatPlan.cpp
    src/gui/SketchEditor.h src/gui/PropertyPanel.cpp src/gui/PropertyPanel.h src/gui/DrawingDialog.cpp
    src/gui/TransformEditor.cpp src/gui/AdvancedDialog.cpp src/gui/FlangeDialog.cpp
    src/gui/AssemblyDialog.cpp src/gui/AssemblyMotion.cpp src/gui/FastenerDialog.cpp src/gui/SpecificationWindow.cpp src/gui/SheetMetalDialog.cpp
    src/gui/SurfaceAnnotationDialog.cpp src/gui/SaveConflict.cpp
    src/gui/SpecificationWindow.h
    src/gui/StartPage.cpp src/gui/StartPage.h
    src/gui/UserPreferences.cpp src/gui/UserPreferences.h src/gui/InterfaceLanguage.cpp
    src/gui/PreferencesDialog.cpp src/gui/Shortcuts.cpp
    src/gui/LineInput.cpp src/gui/LineInput.h src/gui/ConfigurationDialog.cpp
    src/gui/DraftCanvas.cpp src/gui/DraftCanvas.h src/gui/DraftWindow.cpp src/gui/DraftWindow.h src/gui/DraftAssembly.cpp src/gui/DraftViews.cpp src/gui/DraftTools.cpp
    src/viewport/Viewport.cpp
    src/viewport/Viewport.h)
qt_add_resources(graph3d_ui start_examples PREFIX "/" FILES
    examples/flange.graph3d examples/stepped-bushing.graph3d examples/angle-bracket.graph3d
    examples/parametric-flange.graph3d examples/bushing-family.graph3d)
add_library(graph3d_language STATIC src/i18n/Language.cpp)
target_compile_features(graph3d_language PUBLIC cxx_std_20)
target_include_directories(graph3d_language PUBLIC src)
target_link_libraries(graph3d_language PUBLIC Qt6::Core)
qt_add_resources(graph3d_language interface_language PREFIX "/" FILES
    resources/translations/ru.json resources/translations/de.json resources/translations/es.json)
set_target_properties(graph3d_ui PROPERTIES AUTOMOC ON CXX_EXTENSIONS OFF)
target_link_libraries(graph3d_ui PUBLIC Qt6::Widgets graph3d_document graph3d_language
    PRIVATE graph3d_model_tools graph3d_io graph3d_drawing Qt6::Network TKV3d TKOpenGl TKService)
target_link_libraries(Graph3D PRIVATE graph3d_ui)

add_executable(graph3d-mcp src/mcp/main.cpp)
set_target_properties(graph3d-mcp PROPERTIES CXX_EXTENSIONS OFF)
target_compile_definitions(graph3d-mcp PRIVATE GRAPH3D_VERSION="${PROJECT_VERSION}")
target_link_libraries(graph3d-mcp PRIVATE graph3d_model_tools graph3d_io Qt6::Gui)

add_executable(graph3d-cli src/app/CommandLine.cpp src/io/ExchangeReport.cpp)
set_target_properties(graph3d-cli PROPERTIES CXX_EXTENSIONS OFF)
target_compile_definitions(graph3d-cli PRIVATE GRAPH3D_VERSION="${PROJECT_VERSION}")
target_link_libraries(graph3d-cli PRIVATE graph3d_io graph3d_drawing graph3d_language Qt6::Gui TKTopAlgo TKGeomBase TKBO)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    include(GNUInstallDirs)
    install(TARGETS Graph3D graph3d-mcp graph3d-cli RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    install(FILES packaging/linux/graph3d.desktop DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/applications")
    install(FILES resources/icons/graph3d.png DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/icons/hicolor/512x512/apps")
    install(FILES THIRD_PARTY_NOTICES.md docs/mcp.md docs/automation.md docs/ai-chat.md resources/fonts/DejaVu-LICENSE.txt resources/fonts/Graph3DTechnical-OFL.txt DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/doc/graph3d")
    install(DIRECTORY examples/ DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/graph3d/examples" FILES_MATCHING PATTERN "*.graph3d")
    install(FILES examples/mcp/openai_client.py examples/mcp/http_gateway.py examples/mcp/requirements.txt
        DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/graph3d/examples/mcp")

    set(CPACK_GENERATOR DEB)
    set(CPACK_PACKAGE_NAME graph3d)
    set(CPACK_PACKAGE_VENDOR "ketchup2031")
    set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/ketchup2031/Graph3D")
    set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Parametric CAD for mechanical design")
    set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
    set(CPACK_DEBIAN_PACKAGE_MAINTAINER "Graph3D maintainers")
    set(CPACK_DEBIAN_PACKAGE_SECTION graphics)
    set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
    set(CPACK_DEBIAN_PACKAGE_DEPENDS "qt6-qpa-plugins")
    include(CPack)
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(ai_chat_test tests/gui/AiChatTest.cpp)
    set_target_properties(ai_chat_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(ai_chat_test PRIVATE graph3d_ui graph3d_io Qt6::Network TKTopAlgo)
    add_test(NAME ai_chat COMMAND ai_chat_test "${CMAKE_CURRENT_SOURCE_DIR}/examples/bushing-family.graph3d")
    set_tests_properties(ai_chat PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 100)

    add_executable(automation_test tests/io/AutomationTest.cpp)
    set_target_properties(automation_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(automation_test PRIVATE graph3d_io graph3d_drawing TKTopAlgo)
    add_test(NAME automation COMMAND automation_test "$<TARGET_FILE:graph3d-cli>"
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/bushing-family.graph3d")
    set_tests_properties(automation PROPERTIES TIMEOUT 120)

    add_executable(mcp_model_test tests/mcp/ModelToolsTest.cpp)
    set_target_properties(mcp_model_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(mcp_model_test PRIVATE graph3d_io)
    add_test(NAME mcp_model COMMAND mcp_model_test "$<TARGET_FILE:graph3d-mcp>")
    set_tests_properties(mcp_model PROPERTIES TIMEOUT 90)

    add_executable(preview_box_test tests/geometry/PreviewBoxTest.cpp)
    set_target_properties(preview_box_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(preview_box_test PRIVATE graph3d_geometry)
    add_test(NAME preview_box COMMAND preview_box_test)

    add_executable(primitives_test tests/geometry/PrimitivesTest.cpp)
    set_target_properties(primitives_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(primitives_test PRIVATE graph3d_geometry TKTopAlgo)
    add_test(NAME primitives COMMAND primitives_test)

    add_executable(sketch_modeling_test tests/geometry/SketchModelingTest.cpp)
    set_target_properties(sketch_modeling_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(sketch_modeling_test PRIVATE graph3d_geometry TKTopAlgo)
    add_test(NAME sketch_modeling COMMAND sketch_modeling_test)

    add_executable(document_test tests/document/DocumentTest.cpp)
    set_target_properties(document_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(document_test PRIVATE graph3d_document TKTopAlgo)
    add_test(NAME document COMMAND document_test)

    add_executable(exchange_test tests/io/ExchangeTest.cpp)
    set_target_properties(exchange_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(exchange_test PRIVATE graph3d_io TKTopAlgo)
    add_test(NAME exchange COMMAND exchange_test)

    add_executable(interchange_sheet_test tests/io/InterchangeSheetTest.cpp)
    set_target_properties(interchange_sheet_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(interchange_sheet_test PRIVATE graph3d_io Qt6::Gui)
    add_test(NAME interchange_sheet COMMAND interchange_sheet_test)
    set_tests_properties(interchange_sheet PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    add_executable(surface_materials_test tests/io/SurfaceMaterialsTest.cpp)
    set_target_properties(surface_materials_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(surface_materials_test PRIVATE graph3d_io Qt6::Gui)
    add_test(NAME surface_materials COMMAND surface_materials_test)
    set_tests_properties(surface_materials PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(part_features_test tests/geometry/PartFeaturesTest.cpp)
    set_target_properties(part_features_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(part_features_test PRIVATE graph3d_io TKTopAlgo)
    add_test(NAME part_features COMMAND part_features_test)

    add_executable(body_transform_test tests/geometry/BodyTransformTest.cpp)
    set_target_properties(body_transform_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(body_transform_test PRIVATE graph3d_io TKTopAlgo)
    add_test(NAME body_transform COMMAND body_transform_test)

    add_executable(assembly_test tests/document/AssemblyTest.cpp)
    set_target_properties(assembly_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(assembly_test PRIVATE graph3d_io TKTopAlgo)
    add_test(NAME assembly COMMAND assembly_test)

    add_executable(drawing_test tests/drawing/DrawingTest.cpp)
    set_target_properties(drawing_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(drawing_test PRIVATE graph3d_drawing graph3d_io TKTopAlgo)
    add_test(NAME drawing COMMAND drawing_test "${CMAKE_CURRENT_SOURCE_DIR}/examples")
    set_tests_properties(drawing PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(flange_test tests/document/FlangeTest.cpp)
    set_target_properties(flange_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(flange_test PRIVATE graph3d_io TKTopAlgo)
    add_test(NAME parametric_flange COMMAND flange_test "${CMAKE_CURRENT_SOURCE_DIR}/examples/parametric-flange.graph3d")
    set_tests_properties(parametric_flange PROPERTIES TIMEOUT 90)

    add_executable(family_machining_test tests/document/FamilyMachiningTest.cpp)
    set_target_properties(family_machining_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(family_machining_test PRIVATE graph3d_io graph3d_drawing TKTopAlgo TKPrim)
    add_test(NAME family_machining COMMAND family_machining_test "${CMAKE_CURRENT_SOURCE_DIR}/examples/bushing-family.graph3d")
    set_tests_properties(family_machining PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(specification_test tests/drawing/SpecificationTest.cpp)
    set_target_properties(specification_test PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(specification_test PRIVATE graph3d_io graph3d_drawing TKTopAlgo)
    add_test(NAME specification COMMAND specification_test)
    set_tests_properties(specification PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    option(GRAPH3D_GUI_TESTS "Run GUI tests on an interactive OpenGL desktop" OFF)
    if(GRAPH3D_GUI_TESTS)
        find_package(Qt6 REQUIRED COMPONENTS Test)
        add_executable(viewport_test tests/viewport/ViewportTest.cpp)
        qt_add_resources(viewport_test motion_example PREFIX "/" FILES examples/screw-drive.graph3d)
        set_target_properties(viewport_test PROPERTIES AUTOMOC ON CXX_EXTENSIONS OFF)
        target_link_libraries(viewport_test PRIVATE graph3d_ui Qt6::Test)
        add_test(NAME viewport COMMAND viewport_test)
        set_tests_properties(viewport PROPERTIES TIMEOUT 120)
    endif()
endif()
