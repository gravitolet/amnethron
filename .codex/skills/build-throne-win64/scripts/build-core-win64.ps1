param(
    [string]$RepoRoot = 'D:\Projects\Git\AmneThron',
    # Tools (.tools\go, protoc, gobin, module/build caches) live in the main checkout, not in worktrees.
    [string]$ToolsRoot = 'D:\Projects\Git\AmneThron\.tools',
    [string]$OutDir = (Join-Path $env:LOCALAPPDATA 'CodexBuild\ThroneCore-win64')
)

# Builds ThroneCore.exe from <RepoRoot>\core the way upstream script/build_go.sh does for
# windows/amd64, but with the local toolchain. Never writes into deployment\windows-amd64:
# replacing the staged core is a separate, explicit step.

$ErrorActionPreference = 'Stop'

$CoreDir = Join-Path $RepoRoot 'core'
$GenDir = Join-Path $CoreDir 'gen'
$GoRoot = Join-Path $ToolsRoot 'go'
$GoExe = Join-Path $GoRoot 'bin\go.exe'
$Protoc = Join-Path $ToolsRoot 'protoc\bin\protoc.exe'
$GoBin = Join-Path $ToolsRoot 'gobin'

foreach ($path in $GoExe, $Protoc, (Join-Path $GoBin 'protoc-gen-go.exe'), (Join-Path $GoBin 'protoc-gen-go-grpc.exe'), (Join-Path $GenDir 'libcore.proto')) {
    if (-not (Test-Path -LiteralPath $path)) { throw "Missing: $path" }
}

$env:GOROOT = $GoRoot
$env:PATH = "$GoRoot\bin;$GoBin;$env:PATH"
$env:GOMODCACHE = Join-Path $ToolsRoot 'gomodcache'
$env:GOCACHE = Join-Path $ToolsRoot 'gocache'
$env:GOTOOLCHAIN = 'local'
$env:CGO_ENABLED = '0'
$env:GOOS = 'windows'
$env:GOARCH = 'amd64'

$Tags = 'with_clash_api,with_quic,with_wireguard,with_utls,with_dhcp,with_tailscale,with_openvpn,with_openconnect,with_ikev2,with_sstp,badlinkname,tfogo_checklinkname0,with_purego,with_naive_outbound'
$CronetLib = 'github.com/sagernet/cronet-go/lib/windows_amd64'

New-Item -ItemType Directory -Path $OutDir -Force | Out-Null

function Invoke-Native {
    param([string]$Exe, [string[]]$Arguments)
    # Go prints progress ("go: downloading ...") to stderr. When the caller redirects
    # this script's streams (*>&1), Windows PowerShell 5.1 turns those lines into
    # error records and 'Stop' aborts the build, so judge by the exit code only.
    $ErrorActionPreference = 'Continue'
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Exe $($Arguments -join ' ') failed with exit code $LASTEXITCODE" }
}

Push-Location $GenDir
try {
    Invoke-Native $Protoc @('-I', '.', '--go_out=.', '--go-grpc_out=.', 'libcore.proto')
} finally {
    Pop-Location
}

Push-Location $CoreDir
try {
    Invoke-Native $GoExe @('mod', 'download', $CronetLib)
    $cronetDir = (Invoke-Native $GoExe @('list', '-m', '-f', '{{.Dir}}', $CronetLib)).Trim()
    $singBoxVersion = (Invoke-Native $GoExe @('list', '-m', '-f', '{{.Version}}', 'github.com/sagernet/sing-box')).Trim()
    $ldflags = "-w -s -X 'github.com/sagernet/sing-box/constant.Version=$singBoxVersion' -X 'runtime.godebugDefault=multipathtcp=0,tlsdemote256ecc=0' -checklinkname=0"
    $exe = Join-Path $OutDir 'ThroneCore.exe'
    Invoke-Native $GoExe @('build', '-o', $exe, '-trimpath', '-ldflags', $ldflags, '-tags', $Tags)
} finally {
    Pop-Location
}

# with_purego loads libcronet.dll at runtime, so it has to sit next to ThroneCore.exe.
Copy-Item -LiteralPath (Join-Path $cronetDir 'libcronet.dll') -Destination $OutDir -Force

Write-Output "Core: $exe"
Write-Output "SingBox: $singBoxVersion"
& $GoExe version -m $exe | Select-String -Pattern '^\S+: go|sing-box|wireguard-go|xray-core|-tags='
