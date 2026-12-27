param(
    [Parameter(Mandatory)][ValidateSet('Stage', 'CurrentUser', 'AllUsers')][string]$Phase,
    [ValidateSet('0.1.18','0.1.19')][string]$Previous = '0.1.19',
    [Parameter(Mandatory)][ValidatePattern('^\d+\.\d+\.\d+$')][string]$Version
)
$ErrorActionPreference = 'Stop'
if ($env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or $env:RUNNER_OS -ne 'Windows') {
    throw 'Installer and runtime tests require a disposable hosted Windows runner.'
}
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$stage = Join-Path $root 'deployment\windows-amd64'

function Test-ProfileDatabase([string]$AppDir, [string]$DataDir, [string]$Mode) {
    & python -X utf8 "$PSScriptRoot\test_windows_profiles.py" "$AppDir\Throne.exe" $DataDir --mode $Mode
    if ($LASTEXITCODE) { throw "Profile test failed ($Mode)" }
}

function Test-AmneThronGui([string]$AppDir, [string]$DataDir, [string]$ExpectedTitle, [switch]$UseStaging) {
    $core = Join-Path $AppDir 'ThroneCore.exe'
    if (!(Test-Path -LiteralPath $core -PathType Leaf)) { throw "Missing $core" }
    $start = @{ FilePath = "$AppDir\Throne.exe"; WorkingDirectory = $AppDir; PassThru = $true }
    # An installed copy must find the old data by itself, including when running as administrator.
    if ($UseStaging) { $start.ArgumentList = @('-appdata', ('"' + $DataDir + '"')) }
    # Only the GUI on the disposable desktop needs a visible window for CloseMainWindow.
    $gui = Start-Process @start
    try {
        $deadline = [DateTime]::UtcNow.AddSeconds(50)
        do {
            Start-Sleep -Milliseconds 500
            $gui.Refresh()
            if ($gui.HasExited) { throw "GUI exited during startup ($($gui.ExitCode))" }
            $child = Get-Process ThroneCore -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $core }
            if ($child -and $gui.MainWindowTitle.Contains($ExpectedTitle) -and $gui.Responding) { break }
        } while ([DateTime]::UtcNow -lt $deadline)
        if (!$child -or !$gui.MainWindowTitle.Contains($ExpectedTitle) -or !$gui.Responding) {
            throw "GUI/core failed, title '$($gui.MainWindowTitle)', core '$($child.Path)'"
        }
        Write-Host "Running '$($gui.MainWindowTitle)' with $($child.Path)"
        if ($UseStaging) { Test-ProfileDatabase $AppDir $DataDir import }
        if (!$gui.CloseMainWindow() -or !$gui.WaitForExit(30000)) { throw 'GUI did not shut down cleanly' }
        if ($gui.ExitCode -ne 0) { throw "GUI failed on exit ($($gui.ExitCode))" }
        $child.Refresh()
        if (!$child.HasExited -and !$child.WaitForExit(10000)) { throw 'ThroneCore did not stop with the GUI' }
    } finally {
        if (!$gui.HasExited) { $gui.Kill($true) }
    }
}

function Invoke-TestInstaller([string]$Path, [string[]]$Options) {
    $process = Start-Process -FilePath $Path -ArgumentList $Options -WindowStyle Hidden -PassThru
    if (!$process.WaitForExit(180000)) {
        $process.Kill($true)
        throw "Installer timed out: $Path"
    }
    if ($process.ExitCode) { throw "Installer failed ($($process.ExitCode)): $Path" }
}

if ($Phase -eq 'Stage') {
    $data = Join-Path $env:RUNNER_TEMP 'synthetic 0.1.18'
    Test-ProfileDatabase $stage $data stage
    Test-AmneThronGui $stage $data "AmneThron $Version" -UseStaging
    Test-ProfileDatabase $stage $data reopen
    return
}

$digests = @{
    '0.1.18' = '041c4d95a205d7c101474eb7920b0d595eb242ffa475f97508684d32caa89cf2'
    '0.1.19' = 'a828d2f59efe7c781a3f227e3d3820ade038cb17ff6e863d1a4f428c8e2d42a0'
}
$legacy = Join-Path $env:RUNNER_TEMP "ThroneSetup-$Previous.exe"
curl.exe -fsSL --retry 3 --max-time 120 -o $legacy "https://github.com/gravitolet/amnethron/releases/download/v$Previous/ThroneSetup-$Previous.exe"
if ($LASTEXITCODE -or (Get-FileHash -LiteralPath $legacy).Hash -ne $digests[$Previous]) {
    throw "Unexpected $Previous installer"
}
$nsis = $Previous -eq '0.1.18'
$name = if ($nsis) { 'Throne' } else { 'AmneThron' }
$data = Join-Path $env:LOCALAPPDATA $name
$app = $data
$registry = 'HKCU:\Software'
$oldRegistry = $registry
$oldOptions = @('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART',"/$Phase")
if ($nsis) { $oldOptions = @('/S') }
if ($Phase -eq 'AllUsers') {
    $app = Join-Path $env:ProgramFiles $name
    $data = Join-Path $env:LOCALAPPDATA 'Throne'
    $registry = 'HKLM:\Software'
    if ($nsis) {
        $oldRegistry = "$registry\WOW6432Node"
        # Reproduce the handoff between the two halves of the old NSIS wizard.
        New-Item -Path 'HKCU:\Software\Throne' -Force | Out-Null
        Set-ItemProperty -LiteralPath 'HKCU:\Software\Throne' -Name TempSetupPath -Value $app
        $oldOptions += '/ELEVATED'
    }
}
if ((Test-Path -LiteralPath "$app\Throne.exe") -or (Test-Path -LiteralPath "$data\config\throne.db")) {
    throw 'Unexpected existing installation or data'
}
Invoke-TestInstaller $legacy $oldOptions
$uninstall = "$oldRegistry\Microsoft\Windows\CurrentVersion\Uninstall\Throne"
if ($nsis -and (Get-ItemProperty -LiteralPath $uninstall).DisplayVersion -ne $Previous) { throw 'Legacy registration missing' }
Test-ProfileDatabase $app $data seed
Test-AmneThronGui $app $data "$name $Previous"
if ($nsis) { Test-ProfileDatabase $app $data legacy }
else { Test-ProfileDatabase $app $data verify }
$db = Join-Path $data 'config\throne.db'
$before = (Get-FileHash -LiteralPath $db).Hash
$installer = Join-Path $root "deployment\installer\ThroneSetup-$Version.exe"
$setupLog = Join-Path $env:RUNNER_TEMP 'upgrade.log'
try {
    Invoke-TestInstaller $installer @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/$Phase", ('/LOG="' + $setupLog + '"'))
} catch {
    if (Test-Path -LiteralPath $setupLog) { Get-Content -LiteralPath $setupLog -Tail 18 }
    throw
}
if ((Get-FileHash -LiteralPath $db).Hash -ne $before) { throw 'Installer changed the profile database' }
if ((Get-ItemProperty -LiteralPath "$registry\AmneThron").InstallPath -ne $app) { throw 'Wrong installation directory' }
if ((Test-Path -LiteralPath $uninstall) -or (Test-Path -LiteralPath "$app\uninstall.exe") -or (Test-Path -LiteralPath "$app\updater.exe")) {
    throw 'Legacy uninstaller or updater still present'
}
foreach ($file in 'Throne.exe','ThroneCore.exe','libcronet.dll','rulesets\geoip-ru.srs','rulesets\geosite-ru.srs',
                  'rulesets\geosite-category-ru.srs','rulesets\geosite-ru-available-only-inside.srs','rule-sets\Bypass_Russia') {
    if ((Get-FileHash -LiteralPath "$app\$file").Hash -ne (Get-FileHash -LiteralPath "$stage\$file").Hash) {
        throw "Installed file mismatch: $file"
    }
}
foreach ($dir in 'rulesets', 'rule-sets') {
    $expected = @(Get-ChildItem -LiteralPath "$stage\$dir" -File)
    $missing = @($expected | Where-Object { !(Test-Path -LiteralPath "$app\$dir\$($_.Name)" -PathType Leaf) })
    if ($missing.Count) { throw "$($missing.Count) missing files from $dir" }
    Write-Host "Installed $($expected.Count) files from $dir"
}
Test-AmneThronGui $app $data "AmneThron $Version"
Test-ProfileDatabase $app $data verify
Write-Host "Verified $Phase update from $Previous to $Version"
