# Installer: producing it and its invariants

Part of the `build-throne-win64` skill. Level: project.

## Installer

For a requested release, push the source to a `release/amnethron-*` branch.
`.github/workflows/amnethron.yml` builds the next patch version, runs the desktop and
import checks on an isolated Windows runner, packages with Inno Setup, then tests
both install scopes against 0.1.18 (NSIS) and 0.1.19 (Inno Setup). The test client stays outside the installer.
Wait for all jobs. Download the `installer` artifact from that exact run, verify
its ZIP digest, and compare the executable against the SHA-256 in the packaging log.
Place the verified EXE in `deployment/installer`. Only then update `VERSION.txt`
to the tested version and fast-forward `dev` after checking both remotes.

For a dedicated Windows test machine with Qt, OpenSSL, Python, the matching
staged core and Inno Setup 6, the local alternative is:

```powershell
& "D:\Projects\Git\AmneThron\.codex\skills\build-throne-win64\scripts\build-installer.ps1" -StopExisting
```

Useful options:

```powershell
# Clean the external CMake cache before compiling and packaging.
& "D:\Projects\Git\AmneThron\.codex\skills\build-throne-win64\scripts\build-installer.ps1" -Clean -StopExisting

# Bump a different version component.
& "D:\Projects\Git\AmneThron\.codex\skills\build-throne-win64\scripts\build-installer.ps1" -Increment Minor -StopExisting
```

The installer script:

- Computes the next three-part version from `VERSION.txt` without writing it and passes it to CMake and Inno Setup. Use `-IsccPath` for a custom compiler location and `-VsRoot` for Build Tools.
- Builds target `Throne` with VS 2022 x64/Ninja into `%LOCALAPPDATA%\CodexBuild\AmneThron-win64`.
- Downloads upstream `srslist.h` into the build directory before CMake, matching Throne CI.
- Packages only `deployment\windows-amd64` for Win10/Win11 x64.
- Includes `deployment\windows-amd64\rulesets\*.srs` in the installer as local fallback geoip/geosite assets for first launch or blocked update attempts.
- Uses `script/fetch_windows_rulesets.py` for offline rules and routing presets, then `script/package_windows.ps1` for `deployment\installer\ThroneSetup-<version>.exe`.
- Writes the next version to `VERSION.txt` only after verifying the file size, product name and version of the installer.

After a successful build, publish the installer and Russian release notes to `gravitolet/amnethron` GitHub Releases. Copy `ThroneSetup-<version>.exe` to the existing Yandex Disk folder `D:\Yandex.Disk\Install\Net\vpn\AmneThron` and verify the size and hash of the copy. The release description lives in GitHub only.

1. Verify the installer and staged runtime.
2. Commit `VERSION.txt` and all matching source/build-script changes, then push the commit to `origin` so the release tag points to the exact source used for the binary.
3. Write a non-empty UTF-8 Markdown release-notes file outside tracked source (for example under `deployment\installer`).
4. Publish with the bundled wrapper:

```powershell
& "D:\Projects\Git\AmneThron\.codex\skills\build-throne-win64\scripts\publish-github-release.ps1" `
  -ReleaseNotesPath 'D:\Projects\Git\AmneThron\deployment\installer\release-notes-<version>.md'
```

The publisher uses `GH_TOKEN`/`GITHUB_TOKEN` when present and otherwise uses the existing Git Credential Manager login. It refuses to publish from a dirty tracked worktree or from a commit that is not present on an `origin/*` branch. It creates or updates tag/release `v<version>`, puts the notes in the release body, appends the installer SHA-256, and uploads the versioned installer asset.

## Installer Invariants

Keep these constraints intact when editing installer/build code:

- The installer filename must include the version: `ThroneSetup-<version>.exe`.
- Treat the three-part SemVer value (`0.1.9`) as the release version. Windows PE fixed-version resources require a fourth numeric field and may expose `0.1.9.0`; that transport detail is not the release version and must never be reported in place of `0.1.9`.
- Never use a preliminary `build-win64.ps1` build of the old `VERSION.txt` value to validate or announce the upcoming release version. The installer build must compute the next value, rebuild `Throne.exe` with `NKR_VERSION` set to it, and package that same value.
- `VERSION.txt` must be changed only after `deployment\installer\ThroneSetup-<version>.exe` has been created successfully and verified non-empty. Failed installer builds must not consume a version.
- Publish every finished installer as `ThroneSetup-<version>.exe` in GitHub Release `v<version>` for `gravitolet/amnethron`.
- Put the concise Russian version description in the GitHub Release body and include the SHA-256. Do not maintain a local `versions.txt` as the release-description source.
- Tag only a pushed commit containing the matching `VERSION.txt` and source code.
- The installer is currently Win10/Win11 x64 only and packages `deployment\windows-amd64`. Do not restore `windowslegacy-*` or `windows-arm64` packaging unless those staging directories are rebuilt and verified.
- The installer must include local rule-set fallback files from `deployment\windows-amd64\rulesets\*.srs`. This is required because first launch may not be able to download geo assets through direct/chernetinternet routing.
- At minimum, verify these files are inside the installer archive: `rulesets\geoip-ru.srs`, `rulesets\geosite-ru.srs`, `rulesets\geosite-category-ru.srs`, and `rulesets\geosite-ru-available-only-inside.srs`.
- Keep the Inno Setup AppId stable. Use the legacy 0.1.x registration only in the selected installation scope. Leave original Throne installations alone.
- Never recursively remove the install directory. Inno Setup tracks packaged files. Removing user data is a separate explicit choice at uninstall.
