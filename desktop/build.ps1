param([string]$Compiler = 'g++')
$ErrorActionPreference = 'Stop'
$compilerPath = (Get-Command $Compiler -CommandType Application).Source
$toolchain = Split-Path -Parent $compilerPath
$env:Path = "$toolchain;$env:Path"
Push-Location $PSScriptRoot
try {
    New-Item -ItemType Directory -Force build | Out-Null
    & (Join-Path $toolchain 'windres.exe') loopcut.rc -O coff -o build/loopcut.res
    if ($LASTEXITCODE) { throw 'Resource compilation failed.' }
    & $compilerPath -std=c++17 -O2 -Wall -Wextra -DNOMINMAX -DUNICODE -D_UNICODE -municode -mwindows -static -s app.cpp media.cpp build/loopcut.res -o build/Loopcut.exe -lmfreadwrite -lmfplat -lmfuuid -lwindowscodecs -lole32 -luuid -lshlwapi -lcomdlg32 -lcomctl32 -lshell32 -lgdi32 -ldwmapi
    if ($LASTEXITCODE) { throw 'C++ compilation failed.' }
    Get-Item build/Loopcut.exe | Select-Object FullName,Length
} finally {
    Pop-Location
}
