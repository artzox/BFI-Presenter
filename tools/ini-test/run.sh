#!/bin/sh
# Builds and runs the ini test with the settings code as it is in the sources (MinGW-w64, python3, Wine).
set -e
cd "$(dirname "$0")"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
python3 make.py ../.. "$T"
x86_64-w64-mingw32-g++ -std=c++17 -O1 -static -I "$T" ini_test.cpp -o "$T/ini_test.exe"
cp ../../BFIPresenter.example.ini "$T/"
cd "$T" && WINEDEBUG=-all wine ini_test.exe BFIPresenter.example.ini
