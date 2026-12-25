param(
    [Parameter(Mandatory)][ValidatePattern('^\d+\.\d+\.\d+$')][string]$Version,
    [string]$IsccPath = "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe"
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$stage = Join-Path $root 'deployment\windows-amd64'
foreach ($file in 'Throne.exe','ThroneCore.exe','libcronet.dll','rulesets\geoip-ru.srs','rulesets\geosite-ru.srs',
                    'rulesets\geosite-category-ru.srs','rulesets\geosite-ru-available-only-inside.srs','rule-sets\Bypass_Russia') {
    if ((Get-Item -LiteralPath (Join-Path $stage $file)).Length -eq 0) { throw "Empty runtime file: $file" }
}
$info = (Get-Item -LiteralPath "$stage\Throne.exe").VersionInfo
if ($info.ProductName -ne 'AmneThron' -or "$($info.FileMajorPart).$($info.FileMinorPart).$($info.FileBuildPart)" -ne $Version) {
    throw "Staging does not match AmneThron $Version"
}
$major, $minor, $patch = $Version.Split('.')
if (!$IsccPath) { $IsccPath = "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe" }
if (!(Test-Path -LiteralPath $IsccPath)) { $IsccPath = (Get-Command ISCC.exe).Source }
& $IsccPath '/Q' "/DAppVersion=$Version" "/DAppVersionMajor=$major" "/DAppVersionMinor=$minor" "/DAppVersionPatch=$patch" (Join-Path $root 'script\windows_installer.iss')
if ($LASTEXITCODE -ne 0) { throw "Inno Setup failed with exit code $LASTEXITCODE" }
$output = Get-Item -LiteralPath (Join-Path $root "deployment\installer\ThroneSetup-$Version.exe")
if ($output.Length -le 0) { throw 'Empty installer' }
Get-FileHash -LiteralPath $output.FullName -Algorithm SHA256 | Format-List
