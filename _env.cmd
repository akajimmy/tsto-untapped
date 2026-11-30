@echo off
rem _env.cmd -- build environment for tstorecomp on this PC (not part of upstream):
rem Visual Studio 2022 Build Tools (Windows SDK, C runtime) + LLVM 23 clang-cl, and the cmake/ninja that
rem ACNHRecomp's environment already carries. vcpkg is our own copy under _deps (SDL2, zlib).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
rem our own Python environment first (capstone, pyelftools); ACNHRecomp's only lends ninja and cmake
set PATH=D:\GAMES\_MODDING\tstorecomp\.venv\Scripts;D:\GAMES\_MODDING\ACNHRecomp-src\private\third_party\llvm-23.1.3\bin;D:\GAMES\_MODDING\ACNHRecomp-src\private\venv\Lib\site-packages\cmake\data\bin;%PATH%
set PATH=%PATH%;D:\GAMES\_MODDING\ACNHRecomp-src\private\venv\Scripts
set VCPKG_TOOLCHAIN=D:/GAMES/_MODDING/tstorecomp/_deps/vcpkg/scripts/buildsystems/vcpkg.cmake
set CC=clang-cl
set CXX=clang-cl
