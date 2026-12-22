# Build the unified desktop app by default. -CliOnly preserves the standalone console builds.
#Requires -Version 5.1
[CmdletBinding()]
param([string]$Target, [switch]$CliOnly)

$ErrorActionPreference = 'Stop'
if (-not $Target) {
    $Target = (rustc -vV | Where-Object { $_ -like 'host: *' }) -replace '^host: ', ''
}
if ($Target -notmatch '^[a-z0-9_]+-pc-windows-(msvc|gnu|gnullvm)$') {
    throw 'Run on Windows or specify a Windows Rust target with -Target.'
}

$root = (Get-Item -LiteralPath $PSScriptRoot).Parent.Parent.FullName
$build = Join-Path $root 'artifacts/windows-build/rust'
if (-not $CliOnly) {
    $manifest = Join-Path $root 'tools/desktop/Cargo.toml'
    # Cargo discovers .cargo/config.toml from the caller's directory, even with --manifest-path.
    $config = Join-Path $root 'tools/desktop/.cargo/config.toml'
    $build = Join-Path $root 'artifacts/desktop-build/rust'
    $out = Join-Path $root 'artifacts/windows'
    & cargo build --locked --release --config $config --manifest-path $manifest --target-dir $build --target $Target
    if ($LASTEXITCODE -ne 0) { throw "Desktop build failed for $Target." }
    [void][System.IO.Directory]::CreateDirectory($out)
    $exe = Join-Path $out 'Z7IITools.exe'
    Copy-Item -LiteralPath (Join-Path $build "$Target/release/z7ii-tools.exe") -Destination $exe -Force
    Write-Output $exe
    return
}

$bin = Join-Path $root 'artifacts/windows/bin'
$tools = [ordered]@{
    'build-master'     = 'build-master'
    'cube-to-lut'      = 'cube_to_lut'
    'parsek-nefx'      = 'parsek_nefx'
    'ibis-nefx-repair' = 'ibis_nefx_repair'
    'zrv-cinemadng'    = 'zrv_cinemadng'
}

foreach ($tool in $tools.Keys) {
    # Run from the crate so Cargo reads its existing Windows configuration.
    Push-Location -LiteralPath (Join-Path $root "tools/$($tools[$tool])")
    try {
        $options = @('build', '--release', '--locked', '--target-dir', $build, '--target', $Target, '--bin', $tool)
        if ($tool -ne 'parsek-nefx') { $options += @('--features', 'cli') }
        & cargo @options
        if ($LASTEXITCODE -ne 0) { throw "Could not build $tool for $Target." }
    } finally {
        Pop-Location
    }
}

# Only publish after every build succeeds. Leave releases/ untouched.
[void][System.IO.Directory]::CreateDirectory($bin)
foreach ($tool in $tools.Keys) {
    Copy-Item -LiteralPath (Join-Path $build "$Target/release/$tool.exe") -Destination $bin -Force
}
Write-Output $bin
