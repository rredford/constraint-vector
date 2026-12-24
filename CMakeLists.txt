# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
cmake_minimum_required(VERSION 3.16)
project(ConstraintVector VERSION 0.41.0 LANGUAGES CXX)
add_compile_definitions(CV_VERSION="${PROJECT_VERSION}")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets Svg Gui Network)
find_package(Eigen3 3.3 REQUIRED NO_MODULE)
find_package(Boost REQUIRED)

# FreeCAD's planegcs constraint solver (LGPL-2.1-or-later), vendored.
add_library(planegcs STATIC
    third_party/planegcs/Constraints.cpp
    third_party/planegcs/GCS.cpp
    third_party/planegcs/Geo.cpp
    third_party/planegcs/SubSystem.cpp
    third_party/planegcs/qp_eq.cpp
)
target_include_directories(planegcs PUBLIC third_party/planegcs third_party/planegcs/shims)
set_target_properties(planegcs PROPERTIES CXX_STANDARD 23)   # FreeCAD 26.3's planegcs uses std::unreachable
target_link_libraries(planegcs PUBLIC Eigen3::Eigen Boost::headers)
if(NOT MSVC)
    target_compile_options(planegcs PRIVATE -w)
endif()

# Our own code builds with -Wall -Wextra and no warnings (planegcs above is vendored as is).
if(NOT MSVC)
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-Wall> $<$<COMPILE_LANGUAGE:CXX>:-Wextra>)
endif()

# Core (no GUI): model, file format, solver bridge.
find_package(ZLIB REQUIRED)
add_library(cvcore STATIC src/Thumbnail.cpp src/Sketch.cpp src/Solver.cpp src/Export.cpp src/Regions.cpp src/Expression.cpp src/FcstdImport.cpp src/FcstdExport.cpp src/SketchTools.cpp
    src/Curves.cpp src/TextPath.cpp src/Import2D.cpp src/DimensionTool.cpp src/RecentFiles.cpp src/Update.cpp)
target_include_directories(cvcore PUBLIC src)
target_link_libraries(cvcore PUBLIC Qt6::Core Qt6::Gui planegcs ZLIB::ZLIB)

# The drawing canvas (shared by the app and the drawing-input tests).
add_library(cvgui STATIC
    src/SketchView.h src/SketchView.cpp src/SketchViewInput.cpp src/SketchViewDimension.cpp
    src/Icons.h src/Icons.cpp
    src/ViewSettings.h src/ViewSettings.cpp
    src/ConstraintDialog.h src/ConstraintDialog.cpp
    src/ConstraintPanel.h src/ConstraintPanel.cpp
    src/ToolbarGroups.h src/ToolbarGroups.cpp
    src/GroupPanel.h src/GroupPanel.cpp
    src/DesktopIntegration.h src/DesktopIntegration.cpp)
target_link_libraries(cvgui PUBLIC Qt6::Widgets Qt6::Svg cvcore)

add_executable(constraint-vector
    src/main.cpp
    src/MainWindow.h src/MainWindow.cpp
    src/PdfExport.h src/PdfExport.cpp
    src/ExportDialog.h src/ExportDialog.cpp
    src/ParameterPanel.h src/ParameterPanel.cpp
    src/ImportDialog.h src/ImportDialog.cpp
    src/SettingsDialog.h src/SettingsDialog.cpp
    src/Theme.h src/Theme.cpp
    src/ElementsPanel.h src/ElementsPanel.cpp
    src/GroupTransformDialog.h src/GroupTransformDialog.cpp
    src/Recovery.h src/Recovery.cpp
    src/UpdateChecker.h src/UpdateChecker.cpp
    resources/icons.qrc
)
target_link_libraries(constraint-vector PRIVATE cvgui Qt6::Network)
set_target_properties(constraint-vector PROPERTIES ENABLE_EXPORTS ON)   # -rdynamic: function names in crash.log
install(TARGETS constraint-vector)
# Desktop integration: the .cov file type (told apart from other programs' .cov files by content)
install(FILES resources/linux/constraint-vector-mime.xml DESTINATION share/mime/packages RENAME constraint-vector.xml)
install(FILES resources/linux/constraint-vector.desktop DESTINATION share/applications)
# The app icon (m40): scalable, and drawn simpler at small sizes
# (m41: also as the icon of .cov files)
install(FILES resources/linux/constraint-vector.svg DESTINATION share/icons/hicolor/scalable/apps)
install(FILES resources/linux/constraint-vector.svg DESTINATION share/icons/hicolor/scalable/mimetypes RENAME application-x-constraint-vector.svg)
foreach(size 16 22 24 32 48 64 128 256 512)
    install(FILES resources/linux/png/constraint-vector-${size}.png DESTINATION share/icons/hicolor/${size}x${size}/apps RENAME constraint-vector.png)
    install(FILES resources/linux/png/constraint-vector-${size}.png DESTINATION share/icons/hicolor/${size}x${size}/mimetypes RENAME application-x-constraint-vector.png)
endforeach()

enable_testing()
add_executable(test_solver tests/test_solver.cpp)
target_link_libraries(test_solver PRIVATE cvcore)
add_test(NAME solver COMMAND test_solver)
target_compile_definitions(test_solver PRIVATE CV_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests")
add_executable(test_curves tests/test_curves.cpp)
target_link_libraries(test_curves PRIVATE cvcore)
target_compile_definitions(test_curves PRIVATE CV_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests")
add_test(NAME curves COMMAND test_curves)
add_executable(test_import tests/test_import.cpp)
target_link_libraries(test_import PRIVATE cvcore)
target_compile_definitions(test_import PRIVATE CV_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME import COMMAND test_import)
add_executable(test_fcparams tests/test_fcparams.cpp)
target_link_libraries(test_fcparams PRIVATE cvcore)
target_compile_definitions(test_fcparams PRIVATE CV_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests" CV_EXAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/examples")
add_test(NAME fcparams COMMAND test_fcparams)
add_executable(test_draw tests/test_draw.cpp resources/icons.qrc)   # the icons: the panels load them
target_link_libraries(test_draw PRIVATE cvgui)
target_compile_definitions(test_draw PRIVATE CV_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests")
add_test(NAME draw COMMAND test_draw)
# The final drawing (examples/robot): built through the canvas and the tools, checked at every step.
add_executable(test_robot tests/test_robot.cpp resources/icons.qrc)
target_link_libraries(test_robot PRIVATE cvgui)
add_test(NAME robot COMMAND test_robot)
# Drag stress test: every element of the robot and the snowman grabbed and dragged (m34d).
add_executable(test_drag tests/test_drag.cpp)
target_link_libraries(test_drag PRIVATE cvgui)
target_compile_definitions(test_drag PRIVATE CV_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests" CV_EXAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/examples")
add_test(NAME drag COMMAND test_drag)

# FreeCAD comparison runner (see tests/freecad_compare)
add_executable(cv-optest tests/freecad_compare/cv_runner.cpp)
target_link_libraries(cv-optest PRIVATE cvcore)

# Command-line check: cv-info file.cov (degrees of freedom, conflicts, what can still move)
add_executable(cv-info tools/cv-info.cpp)
target_link_libraries(cv-info PRIVATE cvcore Qt6::Gui)

# Command-line export: cv-export in.cov out.svg|out.dxf|out.pdf
add_executable(cv-export tools/cv-export.cpp src/PdfExport.cpp)
target_link_libraries(cv-export PRIVATE cvcore Qt6::Gui)
# Import comparison with FreeCAD (tests/freecad_compare/import_compare.py)
add_executable(cv-import-dump tools/cv-import-dump.cpp)
target_link_libraries(cv-import-dump PRIVATE cvcore Qt6::Gui)


# Drag timing: cv-bench file.cov [steps] (not run by build.sh)
add_executable(cv-bench tools/cv-bench.cpp)
target_link_libraries(cv-bench PRIVATE cvcore Qt6::Gui)
