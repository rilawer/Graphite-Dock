@echo off
setlocal
pushd "%~dp0" || exit /b 1
set "OUT=build-windows"
cmake -S windows -B "%OUT%" -G "Visual Studio 17 2022" -A x64 -DGRAPHITE_BUILD_TESTS=ON || goto failed
cmake --build "%OUT%" --config Release --parallel || goto failed
ctest --test-dir "%OUT%" -C Release --output-on-failure || goto failed
echo Build and tests passed. Open %OUT%\Release\GraphiteDock.exe
start "" explorer.exe "%CD%\%OUT%\Release"
popd
exit /b 0
:failed
echo Build or tests failed. See the messages above.
popd
pause
exit /b 1
