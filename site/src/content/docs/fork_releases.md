---
title: "Fork release versioning"
description: "How Toolbox sets the launcher revision, checks the DLL and manifest, and publishes a hotfix."
section: features
---

## Prepare a release

Keep the upstream series in `GWTOOLBOXDLL_VERSION` in `CMakeLists.txt`. Increase `GWTOOLBOX_FORK_VERSION` in `cmake/fork_versions.cmake` for each release, including when the upstream series changes. For example, series `8.36` and revision `11` produce DLL version `8.36.11` and integer manifest version `11`. Leave `GWTOOLBOXDLL_VERSION_BETA` empty for a release.

Append a dated section to `GWToolboxdll/GWToolboxdll.patch.txt` with one bullet per change. Keep all earlier entries in chronological order.

```text
## v11 - 2027-01-01
- Fixed stuck hotkey selection in SST and Slowload.
```

DBBox and SCTracker features now ship inside Toolbox. The release workflow publishes one Toolbox DLL and manifest. GWRL is built in, and Toolbox manages the private GWCA compatibility DLL. None of these need a separate release revision. The plugin ABI and launcher communication protocol have their own versions.

## Check the build locally

Configure again after committing so that `GWTOOLBOX_FORK_BUILD_ID` reflects the commit being tested. In a Windows checkout with the vcpkg toolchain configured, run the following from the repository root.

```powershell
py -3 scripts/validate-fork-release.py
cmake --preset=vcpkg -DGWTOOLBOX_BUILD_EXAMPLE_PLUGIN=OFF -DGWTOOLBOXDLL_VERSION_BETA:STRING=
cmake --build build --config RelWithDebInfo
py -3 scripts/validate-fork-release.py --bin bin/RelWithDebInfo
```

CMake generates `GWToolboxdll.version.json` next to the DLL after linking. The manifest includes the name, integer revision, UTC build time, SHA-256 of the DLL, plugin ABI and build ID. Rebuild to regenerate the manifest whenever the DLL changes. Keep matching DLL and PDB files locally, indexed by DLL hash.

The local checker validates the patch notes and revision. With `--bin` it also checks the manifest, DLL hash and local symbols. Run regression tests separately. The CMake workflows exclude `tests/` from their path triggers and do not run the test suites.

## Publish from master

The fork's `.github/workflows/cmake.yml` publishes on eligible pushes to `master`. It checks that the last component of the DLL's FileVersion matches the integer manifest revision. A push to a hotfix branch alone does not publish a release.

- With the Google Cloud credentials and bucket configured, the workflow uploads the DLL, generated manifest and cumulative patch notes to `plugins/GWToolboxdll/` in that order. The launcher checks the hash because downloads can overlap these separate uploads.
- If the version tag is absent, the workflow creates a release such as `gwtoolbox-v8.36.11` with the launcher executable, Toolbox DLL, manifest and cumulative patch notes.
- The workflow excludes PDBs and compressed PDBs from uploaded artifacts and releases.
