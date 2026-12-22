#Requires -Version 5.1
# Offline smoke test for the console builds. Never select a camera or a card.
param([string]$Bin)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
if (-not $Bin) {
    $Bin = Join-Path $PSScriptRoot 'bin'
    if (-not (Test-Path -LiteralPath $Bin -PathType Container)) {
        $Bin = Join-Path $PSScriptRoot '../../artifacts/windows/bin'
    }
}
foreach ($tool in 'build-master', 'cube-to-lut', 'parsek-nefx', 'ibis-nefx-repair', 'zrv-cinemadng') {
    $exe = Join-Path $Bin "$tool.exe"
    $usage = & $exe --help
    if ($LASTEXITCODE -ne 0 -or -not ($usage -match '^Usage:')) { throw "$tool --help failed" }
}

# Keep the script ASCII for Windows PowerShell 5.1, while testing Unicode paths.
$name = "Z7II $([char]0x6d4b)$([char]0x8bd5) $([Guid]::NewGuid())"
$folder = Join-Path ([IO.Path]::GetTempPath()) $name
[void][IO.Directory]::CreateDirectory($folder)
try {
    $source = Join-Path $folder 'Sample LUT.cube'
    $output = Join-Path $folder 'Sample LUT.LUT'
    $table = Join-Path $folder 'Sample LUT.Y3D'
    $exe = Join-Path $Bin 'cube-to-lut.exe'
    @('LUT_3D_SIZE 2', '0 0 0', '1 0 0', '0 1 0', '1 1 0',
      '0 0 1', '1 0 1', '0 1 1', '1 1 1') | Set-Content -LiteralPath $source -Encoding Ascii
    & $exe $source $output
    if ($LASTEXITCODE -ne 0) { throw 'LUT conversion failed' }
    foreach ($file in $output, $table) {
        if ((Get-Item -LiteralPath $file).Length -eq 0) { throw "Empty file $file" }
    }
    $lutHash = (Get-FileHash -LiteralPath $output).Hash
    $tableHash = (Get-FileHash -LiteralPath $table).Hash
    # Windows PowerShell can treat redirected native stderr as a script error.
    try {
        $ErrorActionPreference = 'Continue'
        & $exe $source $output 2>$null
        $duplicateExit = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = 'Stop'
    }
    if ($duplicateExit -ne 1 -or
        (Get-FileHash -LiteralPath $output).Hash -ne $lutHash -or
        (Get-FileHash -LiteralPath $table).Hash -ne $tableHash) {
        throw 'Expected the duplicate output to be rejected'
    }
} finally {
    Remove-Item -LiteralPath $folder -Recurse -Force
}
Write-Output 'All five commands responded. LUT conversion and duplicate protection passed.'
exit 0
