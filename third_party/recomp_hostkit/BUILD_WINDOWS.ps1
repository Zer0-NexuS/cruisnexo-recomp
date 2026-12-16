param([string]$Compiler = "clang++.exe", [switch]$Tests)
$ErrorActionPreference = "Stop"
Push-Location $PSScriptRoot
try {
    $buildArgs = @("tools/build.py", "--windows", "--compiler", $Compiler,
        "--sodium-include", "vendor/windows/include",
        "--sodium-library", "vendor/windows/lib/libsodium.a",
        "--sdl-root", "vendor/windows",
        "--sdl-library", "vendor/windows/lib/libSDL3.dll.a")
    if ($Tests) { $buildArgs += @("--test", "--all-tests") }
    else { $buildArgs += "--demo" }
    & python @buildArgs
    if ($LASTEXITCODE -ne 0) { throw "C++ build failed." }
    Copy-Item "vendor/windows/bin/SDL3.dll" "build/windows/SDL3.dll" -Force
    if ($Tests) {
        foreach ($name in @("core_tests", "session_tests", "ui_tests", "ui_bridge_tests")) {
            & "build/windows/$name.exe"
            if ($LASTEXITCODE -ne 0) { throw "$name failed." }
        }
    }
} finally { Pop-Location }
