@echo off
cd /d "%~dp0"
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
if errorlevel 1 exit /b 1
cmake --build build --config Release --target ChannelEQ_VST3 eq_tests
if errorlevel 1 exit /b 1
ctest --test-dir build -C Release --output-on-failure
