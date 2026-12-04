param(
    [string]$MinGWPath
)

$ErrorActionPreference = 'Stop'
$sourceDir = Join-Path $PSScriptRoot 'src'

function Find-Compiler([string]$PathValue) {
    if ([string]::IsNullOrWhiteSpace($PathValue)) { return $null }
    $PathValue = $PathValue.Trim().Trim('"')
    $candidates = @($PathValue, (Join-Path $PathValue 'g++.exe'), (Join-Path (Join-Path $PathValue 'bin') 'g++.exe'))
    foreach ($candidate in $candidates) {
        if ((Test-Path -LiteralPath $candidate -PathType Leaf) -and
            ([System.IO.Path]::GetFileName($candidate) -ieq 'g++.exe')) {
            return (Resolve-Path -LiteralPath $candidate).Path
        }
    }
    return $null
}

try {
    foreach ($file in @('ocr.cpp', 'ocr_gui.h', 'ocr_text_ui.h', 'onnxruntime_c_api.h')) {
        if (-not (Test-Path -LiteralPath (Join-Path $sourceDir $file) -PathType Leaf)) {
            throw "Missing source file: $file"
        }
    }

    $compiler = Find-Compiler $MinGWPath
    if (-not $compiler -and -not $MinGWPath) {
        $command = Get-Command g++.exe -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($command) { $compiler = $command.Source }
    }
    while (-not $compiler) {
        if ($MinGWPath) { Write-Warning "未找到 g++.exe：$MinGWPath" }
        $MinGWPath = Read-Host '请输入 MinGW 根目录、bin 目录或 g++.exe 完整路径（直接回车取消）'
        if ([string]::IsNullOrWhiteSpace($MinGWPath)) { throw '未选择 MinGW 编译器。' }
        $compiler = Find-Compiler $MinGWPath
    }

    $oldPath = $env:PATH
    try {
        $env:PATH = "$(Split-Path -Parent $compiler);$oldPath"
        Write-Host "Compiler: $compiler"
        & $compiler --version
        if ($LASTEXITCODE -ne 0) { throw 'Could not run the compiler.' }
        $target = (& $compiler -dumpmachine | Select-Object -First 1)
        if ($LASTEXITCODE -ne 0 -or $target -notmatch '^x86_64.*mingw') {
            throw "A 64-bit MinGW compiler is required. Compiler target: $target"
        }
        $output = Join-Path $PSScriptRoot 'ocr.exe'
        & $compiler -std=c++17 -O2 -municode -static -o $output (Join-Path $sourceDir 'ocr.cpp') -lole32 -lwindowscodecs -luuid -lcomdlg32 -lcomctl32 -lgdi32 -luser32 -lmsimg32
        if ($LASTEXITCODE -ne 0) { throw "Compilation failed (exit code $LASTEXITCODE)." }
        Write-Host "Build succeeded: $output"
        Write-Host 'Running requires model files and the ONNX Runtime and Microsoft C++ runtime DLLs next to ocr.exe.'
    } finally {
        $env:PATH = $oldPath
    }
} catch {
    Write-Error $_
    exit 1
}
