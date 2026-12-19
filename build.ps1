# Build kyn.exe with the bundled MinGW-w64 toolchain (direct g++ invocation;
# the portable toolchain ships without CMake's module directory).
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$bin  = Join-Path $root "toolchain\mingw64\bin"
$gpp  = Join-Path $bin "g++.exe"
$out  = Join-Path $root "build"
New-Item -ItemType Directory -Force -Path $out | Out-Null
$env:Path = "$bin;$env:Path"

$srcs = @(
  "$root\src\main.cpp",
  "$root\src\webview.cpp",
  "$root\src\server.cpp",
  "$root\src\client.cpp"
)

& $gpp -std=c++17 -O2 -municode -mwindows -static -static-libgcc -static-libstdc++ `
  -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -DNOMINMAX `
  -Wall -Wno-unused-parameter -Wno-missing-field-initializers `
  -I "$root\src" -I "$root\third_party\sdk\build\native\include" `
  @srcs -o "$out\kyn.exe" `
  -lws2_32 -lole32 -loleaut32 -luuid -luser32 -lgdi32 -lshell32 -lshlwapi -ladvapi32
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Copy-Item -Force "$root\third_party\sdk\build\native\x64\WebView2Loader.dll" "$out\WebView2Loader.dll"
Write-Host "Built: $out\kyn.exe"