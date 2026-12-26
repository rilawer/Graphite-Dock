@echo off
setlocal
pushd "%~dp0" || exit /b 1
if not defined ISCC set "ISCC=%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe"
if not exist "%ISCC%" set "ISCC=%LocalAppData%\Programs\Inno Setup 6\ISCC.exe"
if not exist "%ISCC%" (
  echo Install Inno Setup 6.3+ with Russian language support or set ISCC to ISCC.exe
  goto failed
)
cmake -S windows -B build-windows -G "Visual Studio 17 2022" -A x64 -DGRAPHITE_BUILD_TESTS=ON || goto failed
cmake --build build-windows --config Release --parallel || goto failed
ctest --test-dir build-windows -C Release --output-on-failure || goto failed
if exist stage goto occupied
cmake --install build-windows --config Release --prefix "%CD%\stage" || goto failed
if not exist dist mkdir dist
"%ISCC%" installer\GraphiteDock.iss || goto failed
powershell -NoProfile -Command "$ErrorActionPreference='Stop'; Compress-Archive -Path 'stage\*' -DestinationPath 'dist\GraphiteDock-Portable.zip' -Force; Get-FileHash -Path 'dist\GraphiteDock-Setup.exe','dist\GraphiteDock-Portable.zip' | ForEach-Object { $_.Hash + '  ' + (Split-Path $_.Path -Leaf) } | Set-Content -Encoding ASCII dist\SHA256SUMS.txt" || goto failed
move stage "build-windows\packaged-%RANDOM%-%RANDOM%" >nul || goto failed
echo Packages ready in dist
popd
exit /b 0
:occupied
echo Move the existing stage folder before packaging.
:failed
popd
if not defined CI pause
exit /b 1
