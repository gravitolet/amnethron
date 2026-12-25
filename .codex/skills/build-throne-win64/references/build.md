# Building the app

Part of the `build-throne-win64` skill. Level: project.

## Build

Use the bundled script:

```powershell
& "D:\Projects\Git\AmneThron\.codex\skills\build-throne-win64\scripts\build-win64.ps1"
```

The script configures CMake with VS 2022 x64, builds target `Throne`, and relies on the project `POST_BUILD` step to copy the fresh `Throne.exe` and `Throne.pdb` into `deployment\windows-amd64`.

Useful options:

```powershell
# Check VS/CMake/Qt/runtime paths without compiling.
& "D:\Projects\Git\AmneThron\.codex\skills\build-throne-win64\scripts\build-win64.ps1" -ValidateOnly

# Clean external build cache, rebuild, and update deployment/windows-amd64.
& "D:\Projects\Git\AmneThron\.codex\skills\build-throne-win64\scripts\build-win64.ps1" -Clean

# Build, launch the staged app, and verify ThroneCore starts.
& "D:\Projects\Git\AmneThron\.codex\skills\build-throne-win64\scripts\build-win64.ps1" -Run -StopExisting

# Build, launch, auto-start a profile, and test proxy mode through 127.0.0.1:2080.
& "D:\Projects\Git\AmneThron\.codex\skills\build-throne-win64\scripts\build-win64.ps1" -Run -StopExisting -StartProfileId 1 -ProxyTest
```

## ThroneCore from source

`core/` follows the imported Throne revision. Verify it with
`git diff <upstream-commit> -- core/`. Merge the upstream history and keep the
matching `core/gen/libcore.proto` for both languages. The Windows workflow
builds the Go core with `script/build_go.sh` and generates C++ with spb.
Check the Go version in `.github/workflows/amnethron.yml`, module replacements in
`core/go.mod` and Windows tags and linker flags in `script/build_go.sh`.

```powershell
# Builds into %LOCALAPPDATA%\CodexBuild\ThroneCore-win64 with .tools\go, protoc and gobin.
& "D:\Projects\Git\AmneThron\.codex\skills\build-throne-win64\scripts\build-core-win64.ps1"
```

The script copies `libcronet.dll` from the `cronet-go/lib/windows_amd64` module
next to the exe (`with_purego` loads it at runtime). It never touches
`deployment\windows-amd64`; replacing the staged `ThroneCore.exe` is a separate
step that needs the owner's go-ahead and a smoke test. Upstream releases are
built with the Go version in `.github/workflows/build.yml`; an older local Go
that satisfies `core/go.mod` gives the same modules and tags, only `go version
-m` differs.
