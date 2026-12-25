param(
    [string]$BuildDir = (Join-Path $env:LOCALAPPDATA 'CodexBuild\AmneThron-win64'),
    [string]$Configuration = 'RelWithDebInfo',
    [ValidateSet('Major', 'Minor', 'Patch')][string]$Increment = 'Patch',
    [string]$IsccPath = '',
    [string]$VsRoot = 'C:\Program Files\Microsoft Visual Studio\2022\Community',
    [switch]$Clean,
    [switch]$StopExisting
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$versionFile = Join-Path $root 'VERSION.txt'
$previous = (Get-Content -LiteralPath $versionFile -Raw).Trim()
$version = & "$PSScriptRoot\bump_version.ps1" -Part $Increment -NoWrite
$builder = Join-Path $root '.codex\skills\build-throne-win64\scripts\build-win64.ps1'
& $builder -RepoRoot $root -BuildDir $BuildDir -Configuration $Configuration -VsRoot $VsRoot -Version $version -Clean:$Clean -StopExisting:$StopExisting
& python -X utf8 "$PSScriptRoot\fetch_windows_rulesets.py" $BuildDir
if ($LASTEXITCODE) { throw 'Failed to prepare offline rule sets' }
& "$PSScriptRoot\package_windows.ps1" -Version $version -IsccPath $IsccPath

# Reserve the version only after the versioned installer and its PE metadata were verified.
if ((Get-Content -LiteralPath $versionFile -Raw).Trim() -ne $previous) { throw 'VERSION.txt changed during the build' }
[IO.File]::WriteAllText($versionFile, $version, [Text.Encoding]::ASCII)
Write-Output "Built AmneThron $version in deployment\installer\ThroneSetup-$version.exe"
