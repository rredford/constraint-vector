#!/usr/bin/env bash
# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
# Build Constraint Vector.
#   ./build.sh            build (Release) and run the solver self-test
#   ./build.sh --deps     install build dependencies first (apt, dnf or pacman; uses sudo)
#   ./build.sh --clean    delete the build folder first
#   ./build.sh --debug    Debug build
#   ./build.sh --run      start the app after building
set -euo pipefail
cd "$(dirname "$0")"

BUILD_TYPE=Release
DEPS=0; CLEAN=0; RUN=0
for arg in "$@"; do
    case "$arg" in
        --deps) DEPS=1 ;;
        --clean) CLEAN=1 ;;
        --debug) BUILD_TYPE=Debug ;;
        --run) RUN=1 ;;
        -h|--help) sed -n '4,9p' "$0"; exit 0 ;;
        *) echo "unknown option: $arg (try --help)"; exit 2 ;;
    esac
done

if [ "$DEPS" = 1 ]; then
    if command -v apt-get >/dev/null; then
        sudo apt-get install -y cmake g++ qt6-base-dev qt6-svg-dev libeigen3-dev libboost-dev zlib1g-dev
    elif command -v dnf >/dev/null; then
        sudo dnf install -y cmake gcc-c++ qt6-qtbase-devel qt6-qtsvg-devel eigen3-devel boost-devel zlib-devel
    elif command -v pacman >/dev/null; then
        sudo pacman -S --needed cmake gcc qt6-base qt6-svg eigen boost zlib
    else
        echo "Unknown package manager. Install: cmake, a C++20 compiler, Qt 6 (base + svg), Eigen 3, Boost headers, zlib."
        exit 1
    fi
fi

for tool in cmake c++; do
    command -v "$tool" >/dev/null || { echo "Missing '$tool'. Run ./build.sh --deps"; exit 1; }
done

[ "$CLEAN" = 1 ] && rm -rf build
cmake -S . -B build -DCMAKE_BUILD_TYPE="$BUILD_TYPE" -Wno-dev
cmake --build build -j"$(nproc 2>/dev/null || echo 4)"
./build/test_solver
./build/test_curves
./build/test_import
./build/test_draw
./build/test_fcparams
CV_ROBOT_OUT=examples/robot ./build/test_robot   # also writes examples/robot/robot.cov and .svg
./build/test_drag   # every element of the robot and the snowman dragged (about a minute)
if command -v python3 >/dev/null; then   # same operations as FreeCAD 26.3, against its recorded results
    R=tests/freecad_compare/reference
    ./build/cv-optest "$R/cases.json" build/cv_results.json
    python3 tests/freecad_compare/compare.py "$R/fc_results.json" build/cv_results.json --equivalent="$R/equivalent.json"
    # SVG/DXF import against FreeCAD 26.3's own importers (about a minute)
    mkdir -p build/import_cv
    for f in resources/icons/*.svg examples/face/face.svg tests/freecad_compare/import_files/*; do
        ./build/cv-import-dump "$f" "build/import_cv/$(basename "$f").json" 2>/dev/null
    done
    python3 tests/freecad_compare/import_compare.py "$R/fc_import.json.gz" build/import_cv "$R/import_expected.json" | tail -1
fi

echo
echo "Built: ./build/constraint-vector   (try: ./build/constraint-vector examples/bracket.cov)"
echo "CLI:   ./build/cv-export in.cov out.svg   (or .dxf / .pdf / .FCStd)"
[ "$RUN" = 1 ] && exec ./build/constraint-vector
exit 0
