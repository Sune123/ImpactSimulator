@echo off
setlocal
cd /d "%~dp0"
set "ROOT=%CD%"

rem --- Toolchain locations (CUDA 10.1 needs the MSVC 14.16 headers/toolset) ---
set "VC=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.16.27023"
set "K=C:\Program Files (x86)\Windows Kits\10"
set "SDKV=10.0.26100.0"
set "CUDAROOT=C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA\v10.1"

rem --- Space-free junctions for -Xcompiler /I include paths ---
set "TC=%TEMP%\impact_build_tc"
if not exist "%TC%" mkdir "%TC%"
if not exist "%TC%\v141\include" mklink /J "%TC%\v141" "%VC%" >nul 2>nul
if not exist "%TC%\sdk10\Include" mklink /J "%TC%\sdk10" "%K%" >nul 2>nul

set "PATH=%VC%\bin\Hostx64\x64;%K%\bin\%SDKV%\x64;%CUDAROOT%\bin;%PATH%"
set "INCLUDE=%VC%\include;%K%\Include\%SDKV%\ucrt;%K%\Include\%SDKV%\shared;%K%\Include\%SDKV%\um;%K%\Include\%SDKV%\winrt;%CUDAROOT%\include"
set "LIB=%VC%\lib\x64;%K%\Lib\%SDKV%\ucrt\x64;%K%\Lib\%SDKV%\um\x64;%CUDAROOT%\lib\x64"

if not exist build\obj mkdir build\obj

set "NVINC=-Xcompiler /MD -Xcompiler /X -Xcompiler /I%TC%\v141\include -Xcompiler /I%TC%\sdk10\Include\%SDKV%\ucrt -Xcompiler /I%TC%\sdk10\Include\%SDKV%\shared -Xcompiler /I%TC%\sdk10\Include\%SDKV%\um -Xcompiler /I%TC%\sdk10\Include\%SDKV%\winrt -Xcompiler /I%ROOT%\src"

echo [1/4] Compiling CUDA kernels...
rem --- GPU targets: native SASS for Pascal/Volta/Turing, plus PTX 6.1 that newer drivers JIT-compile for any newer GPU ---
nvcc -c -O3 -std=c++14 -gencode arch=compute_61,code=sm_61 -gencode arch=compute_70,code=sm_70 -gencode arch=compute_75,code=sm_75 -gencode arch=compute_61,code=compute_61 %NVINC% "%ROOT%\src\sim_cuda.cu" -o "%ROOT%\build\obj\sim_cuda.obj"
if errorlevel 1 goto :fail

echo [2/4] Compiling application...
set "HOSTFLAGS=/nologo /O2 /MD /EHsc /std:c++17 /D_CRT_SECURE_NO_WARNINGS /I%ROOT%\src /I%ROOT%\third_party\imgui /I%ROOT%\third_party\imgui\backends"
for %%F in (main ui renderer gl_loader scenario) do (
  cl %HOSTFLAGS% /c "%ROOT%\src\%%F.cpp" /Fo"%ROOT%\build\obj\%%F.obj"
  if errorlevel 1 goto :fail
)

echo [3/4] Compiling ImGui...
for %%F in (imgui imgui_draw imgui_tables imgui_widgets) do (
  cl %HOSTFLAGS% /c "%ROOT%\third_party\imgui\%%F.cpp" /Fo"%ROOT%\build\obj\%%F.obj"
  if errorlevel 1 goto :fail
)
cl %HOSTFLAGS% /c "%ROOT%\third_party\imgui\backends\imgui_impl_win32.cpp" /Fo"%ROOT%\build\obj\imgui_impl_win32.obj"
if errorlevel 1 goto :fail
cl %HOSTFLAGS% /c "%ROOT%\third_party\imgui\backends\imgui_impl_opengl3.cpp" /Fo"%ROOT%\build\obj\imgui_impl_opengl3.obj"
if errorlevel 1 goto :fail

echo [4/4] Linking...
cl /nologo /Fe:"%ROOT%\build\ImpactSimulator.exe" "%ROOT%\build\obj\*.obj" /link /SUBSYSTEM:WINDOWS /LIBPATH:"%CUDAROOT%\lib\x64" cudart_static.lib user32.lib gdi32.lib opengl32.lib shell32.lib
if errorlevel 1 goto :fail

echo.
echo Build OK: %ROOT%\build\ImpactSimulator.exe
exit /b 0

:fail
echo.
echo BUILD FAILED
exit /b 1
