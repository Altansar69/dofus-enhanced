# Dofus Enhanced maintenance

- The public repository is https://github.com/Altansar69/dofus-enhanced (renamed
  from dofus-miniatures on 2026-10-23; the old name redirects). Its owner's
  display name is Altansar; use the Altansar69 GitHub credential.
- The user requested automatic delivery: after an authorized mod update, increment
  the revision, build, test, package, commit/push the reviewed sources and publish
  a GitHub release. Do not leave a completed revision local-only.
- Never add Claude or Anthropic attribution (Co-Authored-By trailers, "Generated
  with" lines) to commits, release notes or documentation.

## Layout

- `src/<area>/`: the mod's sources, which include each other as `"<area>/<file>"`
  from `src/`. Areas: core, loader, ui, appearance, animations, glow, souls,
  metamob, maps, travel, treasure, notebook, jobs, social, stats.
- `tests/<area>/`: the offline tests, one program per feature, registered with
  `dofus_test()` in `CMakeLists.txt`. `tests/support/` holds the fake native
  runtime fixture and `tests/update/` the updater's PowerShell tests.
- `package/`: files shipped as they are in the release archive
  (`Update-GitHub.ps1`, and `LISEZ-MOI.txt` with the version history).
- `docs/`: the detailed guide and the resource data notes. `tools/`: packaging,
  publishing and data generation. `third_party/`: MinHook (submodule),
  nlohmann/json and the WebView2 SDK.
- The shipped names are part of the release format, and installed loaders and
  updaters depend on them: `DofusMiniatures.dll`, `ModuleLoader.exe`,
  `ModuleAutoLoader.exe`, `TreasureOverlay.exe`, the
  `DofusMiniatures-3.7.11.11-rN` folders and the shared
  `DofusMiniatures-3.7.11.11-settings.ini`. Never rename them.

## Build, test and release

- Use `build.ps1`, then `ctest --test-dir build --output-on-failure --output-junit test-results.xml`.
  Package with `python tools/package-release.py --output <absolute output directory>`.
  Commit/push before `python tools/publish-release.py --package <rN-package.json> --notes <notes.md>`.
  Keep revisions immutable. Do not overwrite a published asset or reuse a tag.
- Since 1.13.1 (r113), releases are tagged with the public version `vX.Y.Z`
  (`tools/publish-release.py`'s default). The archive, folder and `release.ini`
  keep the revision `rN`, which the updater checks. Updaters before 1.13.1 only
  read `rN` tags: 1.13.1 itself was published as `r113` (`--revision-tag`), then
  renamed `v1.13.1` on 2026-10-23 at the owner's request once the owner's game
  ran 1.14.0; installs still below 1.13.1 need a manual reinstall (README FAQ).
  Never use `--revision-tag` again. At the owner's request (2026-10-23), the
  older releases were renamed: r92–r112 to `v1.0.0`–`v1.13.0`, and r75–r91
  (before 1.0.0) to `v0.75.0`–`v0.91.0`. No release tag starts with `r` any more.
- Never publish game assemblies/metadata, installed game assets, user settings,
  logs, personal paths, credentials or analysis snapshots. The runtime archive
  has nine explicitly allowed entries. Keep all third-party licenses.
- Two ways of reading the game (rule rewritten on 2026-11-29 with the owner's
  explicit agreement; before, only the pinned client was ever loaded):
  - The pinned client (both hashes of `src/core/common.hpp`): every native
    method through its 16-byte guard in `src/core/signatures.hpp` and
    `FindVerified`, every native field through a checked offset. Never weaken
    these on the pinned client.
  - Any other client, from r133 (`LocalRelease::AdaptiveRevision`): the module
    reads it by declaration (`src/core/compat.cpp`, `managed::translation`).
    The pinned addresses and offsets of the sources stay the names; what a
    declaration resolves to, with the same signature, is their value. What is
    gone, changed, ambiguous or split has no address: the feature asking for
    it does not install. Never make that mode guess (no nearest match, no
    address arithmetic, no accepting another signature), never lower
    `compat::Build`'s nine-in-ten threshold or `compat::CheckHook`, and never
    let a release older than r133 be selected, installed or loaded for a
    client its manifest does not name (loader, watcher and
    `Update-GitHub.ps1` all enforce it; a release made for the exact client
    comes before one that adapts).
  - `adaptive.request` beside the module asks the pinned client to be read by
    declaration too: the way to exercise that path where its answers are known.
    `adaptive-start.state` counts the starts on another client the game did
    not survive a minute (`src/core/adaptive-guard.hpp`): three in a row and
    nothing installs there.
- From r139 the watcher loads the module 5 s after the game opens; the module
  then waits by itself (`src/core/early-start.hpp`) with its compositor hook
  alone, reading only, until the character stands on a loaded map or the game
  is 25 s old. An older release is never loaded before 25 s.
- A new game build still deserves a native port: the adaptive mode keeps what
  resolves working meanwhile, it validates nothing the declarations do not
  state (a method whose behaviour changed under the same signature, a method
  called by name alone). Validate method signatures, field layouts and
  interior callsites against the exact build before publishing a port.
- Code compared with a caller's address is named `CodeAt(0x...)` or
  `PinnedRva(caller)` (`src/core/runtime.hpp`), never `gameBase + 0x...`.
- A field read or written by offset names its declaration:
  `FieldAt("type", "field", 0xNN)` (`UnboxedFieldAt`, `GenericFieldAt`,
  `ArrayLengthAt`, `ArrayItemsAt`: `src/core/runtime.hpp`), never a bare number.
- `src/core/contracts.hpp` is generated: after adding, removing or moving a
  method address, an address inside a method or a named field offset, run
  `python tools/generate-contracts.py --contracts <contracts-new.json of the
  pinned client> --binary <its saved GameAssembly.dll>` (`--check` before a
  release). An address inside a method must be a direct call or jump, the only
  one of its method to the method it reaches: the generator refuses any other.
  An address without a declaration (or a generic body used by its address
  alone) must be the only callee its declared callers share. A source that
  reads a field by offset must be listed by a feature of `Worker`
  (`InstallFeature("name", {"area/file"}, ...)`). On the pinned client
  `src/core/compat.cpp` resolves these declarations as a shadow check
  (`COMPAT_SHADOW` in module.log: every count of differences must be 0); on
  another client they are what the module runs on (`COMPAT_ADAPTIVE`).
- Each feature installs alone: `Worker` (`src/core/module.cpp`) calls it through
  `InstallFeature("name", ...)`, which removes the hooks a failed installation
  prepared and logs `FEATURE_DISABLED name reason`. A feature therefore sets its
  own flag as the last statement of its installation and keeps every other way
  in (tick, restore, callback, public function) neutral while the flag is
  false; one that builds on another asks that one's `...Available()` and
  refuses to install without it.
- Do not click, type, focus, inject into, terminate or restart an already open
  game without a fresh explicit request. Offline tests and read-only file checks
  are the default. The watcher ignores every game open when it starts.
- Updater changes require regression checks for incompatible clients, corrupt
  assets, partial downloads, traversal, preference retention and offline fallback.
  Verify the published archive through the real unauthenticated updater in an
  isolated directory. No game injection is needed for this check.
- Clearly distinguish offline validation from live initialization/rendering.
