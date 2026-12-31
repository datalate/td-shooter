# Release CI

**Release CI** (`.github/workflows/{linux,macos,windows}-release.yml`, on a published Release or manual dispatch; actions pinned to commit SHAs, keep them pinned when bumping; all configure with `-DFETCHCONTENT_TRY_FIND_PACKAGE_MODE=NEVER`):
- Linux: Ubuntu 24.04, GCC 14 (the minimum, for `<print>`/`std::expected`). Tarball with stripped binaries, `libSDL3.so.0` (client rpath `$ORIGIN`), `assets/`, README.txt.
- macOS: `macos-15` arm64 AppleClang, deployment target 13.3 (needed for float `std::format`). `TD Shooter.app` (`libSDL3.0.dylib` in `Contents/Frameworks`, rpath `@executable_path/../Frameworks`; `assets/` in `Contents/Resources`, where `SDL_GetBasePath()` points inside a bundle) plus `td_server`/`td_bots` with their own `assets/`. Re-signed ad hoc after `strip`, the bundle last. Not notarized (README.txt says `xattr -dr com.apple.quarantine`).
- Windows: MSYS2 UCRT64 GCC, not MSVC (never compiled this code; it would choke on `#pragma GCC` under `/WX`). Zip with `SDL3.dll` plus MinGW runtime DLLs found with `ldd`.
