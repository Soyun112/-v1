@echo off
setlocal
if "%EMSDK%"=="" set "EMSDK=C:\emsdk"
if not exist "%EMSDK%\emsdk_env.bat" (
  echo Emscripten SDK not found: %EMSDK%
  echo Install once:
  echo   git clone https://github.com/emscripten-core/emsdk.git C:\emsdk
  echo   cd C:\emsdk
  echo   emsdk install latest
  echo   emsdk activate latest
  exit /b 1
)
call "%EMSDK%\emsdk_env.bat" >nul 2>nul
cd /d "%~dp0"
call emcc main.c -O2 -o ui\engine.js ^
  -sMODULARIZE=1 -sEXPORT_NAME=createEngine ^
  -sENVIRONMENT=web,worker,node ^
  -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576 ^
  -sEXPORTED_FUNCTIONS=_web_load,_web_run,_web_basic,_web_verify,_web_free ^
  -sEXPORTED_RUNTIME_METHODS=ccall,UTF8ToString
if errorlevel 1 (
  echo Build failed
  exit /b 1
)
echo Built ui\engine.js and ui\engine.wasm
