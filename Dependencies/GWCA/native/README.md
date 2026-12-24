# In-process GWCA for Win32

The `GWTOOLBOX_NATIVE_GWCA` CMake option compiles the C++ implementation into `GWToolboxdll.dll`. The host exports the GWCA API. Bundled plugins link to the host and share its callbacks, contexts and hooks. Leave the option off for the pinned DLL build. The option defaults to off during manual testing. WebAssembly is unchanged.

This is an adaptation of the MIT-licensed PPCA sources from GWRLauncher's PotatoBox dependency. The reference for the public API and the recovered behavior is GWCA 4.8.5.0. The Ghidra decompilation, PE exports and client code guided the changes. Compiler output cannot recover the original C++ source verbatim. See [LICENSE](LICENSE) for the source attribution.

## Building and testing Toolbox

Use the repository's normal vcpkg environment. From the repository root, these PowerShell commands keep the build and binaries separate from the default build.

```powershell
$out = "$PWD\build-native\bin"
cmake --preset vcpkg -B build-native -DGWTOOLBOX_NATIVE_GWCA=ON "-DCMAKE_RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO=$out"
cmake --build build-native --config RelWithDebInfo --target GWToolboxdll DBBox SCTracker ExamplePlugin
python Dependencies/GWCA/native/tests/verify_build.py "$out\GWToolboxdll.dll" "$out\DBBox.dll" "$out\SCTracker.dll" "$out\ExamplePlugin.dll"
```

Run the last command in a developer shell with `dumpbin.exe` available. The check compares named exports with the pinned DLL, checks ordinary and delay imports, and looks for a copy of the reference image. It also verifies that each supplied plugin's named host imports exist. Omit ExamplePlugin if the example target is disabled.

Use a fresh game process and the matching rebuilt plugins. A plugin linked to `gwca.dll` can still ask Windows to load it, creating independent GWCA state. The native build changes packet IDs, UI message IDs and some type layouts. Rebuild external plugins against the host import library and headers with `GWCA_NATIVE` enabled. Matching export names or the retained 4.8.5.0 version alone cannot establish binary compatibility.

## What changed

- The native host skips the DLL resource, extraction, delay loader, binary hot patches and GWCA compatibility detours. The DLL build retains them.
- Manual and automatic target changes accept existing agents and clear stale IDs independently. Key events resolve the active input frame and queue key release for the next game tick.
- The game thread dispatches on `EventID::kRenderFinished` at altitude `-0x8000`. The first queued context capture reads the game's static TLS block. Friend notifications use the shared event dispatcher. Party requests select their row through the party window.
- `CharContext` is 0x450 bytes. District, language, current map, current map type, player flags, player number and email are at 0x22c, 0x230, 0x238, 0x240, 0x2ac, 0x2b0 and 0x3d0. The old progress-bar pointer could not be confirmed, so its region remains opaque.
- `ItemFormula` is 24 bytes. The implementation reads the count and address from the indexed client lookup. The tested client has 1,509 formulas, 3,499 skills and 898 map slots. The added map slots have no invented names.
- The packet table has 488 slots. The new slot at 0x194 moves later 4.8.5.0 opcodes by one. `InstanceLoadInfo` is 0x19a and 32 bytes, including the final word at offset 0x1c. The native UI enum includes slots 0x10000113, 0x10000148 and 0x10000181. Existing comments in the shared headers use 4.8.5.0 numbering.

The native source lives outside the vendored `source` directory. The shared headers under `Dependencies/GWCA/include` also contain native layout branches. Reconcile those changes when using `tools/update_gwca.py`, which replaces the vendored headers.

## Offline verification

The standalone build uses the x86 MinHook CMake package. The example uses the package installed by an existing Toolbox vcpkg build. Set the two client paths to the local images under review.

```powershell
$latest = 'C:\Projects\GWRLauncher\dependencies\Gw_latest.exe'
$previous = 'C:\Projects\GWRLauncher\dependencies\Gw_previous.exe'
$check = "$PWD\build\gwca-check"
cmake -S Dependencies/GWCA/native -B $check -A Win32 "-DCMAKE_PREFIX_PATH=$PWD\build\vcpkg_installed\x86-windows-mixed" "-DGWCA_CLIENT_EXE=$latest"
cmake --build $check --config Release
ctest --test-dir $check -C Release --output-on-failure
python tools/gw-update/check_gwca.py $latest --previous $previous --check "$check\Release\gwca_client_check.exe" --handlers "$check\handlers.txt"
```

The unit tests cover callback ordering, target validation, equipment dispatch, queue timing, event and packet handling, layout assertions, scanner boundaries and lifecycle cleanup. The client check maps the executable with imports unresolved, marks its code read-only and substitutes a recorder for MinHook. It runs context and manager resolution without calling the client, dispatching queued game work or enabling hooks.

For an independent check of function boundaries, run Ghidra's headless analyzer against a scratch project. The script uses the registered packet addresses to disassemble short functions that normal analysis skipped.

```powershell
$headless = 'C:\Projects\GWRLauncher\dependencies\support\analyzeHeadless.bat'
& $headless $check GwcaReview -import $latest -readOnly -scriptPath "$PWD\tools\gw-update\ghidra" -postScript ExportGwcaRanges.java "$check\handlers.txt" "$check\ranges.tsv"
python tools/gw-update/check_gwca.py $latest --previous $previous --ranges "$check\ranges.tsv" --check "$check\Release\gwca_client_check.exe"
```

An optional replay compares the historical scanner calls with the actual DLL. It requires the local `calls.inc` and `toolbox_calls.inc` research files. The reference DLL is copied into the standalone test output only when this option is enabled.

```powershell
cmake -S Dependencies/GWCA/native -B $check "-DGWCA_REPLAY_DIR=$PWD\research\client-update-2026-09-30\scan-replay"
cmake --build $check --config Release
python Dependencies/GWCA/native/tests/compare_scans.py "$check\Release\gwca_reference_scans.exe" "$check\Release\gwca_native_scans.exe" $previous $latest
```

## Results for build 39167

| Input | SHA-256 |
| --- | --- |
| Installed and vendored GWCA 4.8.5.0 | `b33375229bcb06e415b71246ba317966c0ec6c76f71f284bc49f1783685e1975` |
| Gw_latest.exe | `3aa5dcde58da08230c7fbff03320086cfd422c63a025822020aea3ecd1d511c4` |
| Gw_previous.exe | `7363584ba5159366fee7f5eb68053c53e155da373b300cd8c6af49429647979c` |

| Check | Observed result |
| --- | --- |
| Host exports | All 790 reference names. The standalone implementation also exports the header-declared `GW::GetTradeContext`. |
| Plugin imports | DBBox imports 115 GWCA names from Toolbox, SCTracker 18 and ExamplePlugin 4. Neither the host nor those plugins imports or embeds the pinned image. |
| Initializers | All 18 active managers pass on both images. Guild and Trade have no initializer. All 40 client hook destinations are Ghidra function entries with matching normalized instructions across the two images. |
| Recorded scans | On each image 315 results match the DLL. The remaining two operations form one lookup. Comparing image-relative operands in the same mapping recovers the second frame assertion and the destroy routine at 0x62f310 on the latest client. |
| StoC | 483 registered handlers across 12 groups. Slots 0x4f, 0x55, 0x7f, 0x14a and 0x1db have no registration. All 217 named opcodes have handlers. The 478 stored schemas and five additional header IDs match the preceding client. Ghidra initially identified 448 handler entries and disassembled 35 more from the registration tables. |
| UI and constants | The comparison found no value changes among 457 distinct UI-range immediates in matched functions. Of 6,937 distinct general immediate values, 29 appeared in changed instructions, including the client build number and assertion lines. These counts do not establish the meaning of every field or constant. |

The snapshot compares two specific executables. Five packet entries (0x0a through 0x0e) have zero static field counts. Their runtime lengths, all live object layouts, every individual callback signature and all 790 functions' behavior still need runtime or independent validation. The native receive-whisper path retains the PPCA target for Toolbox chat and notification callbacks. Test that path explicitly. The optional replay corpus contains historical calls and does not cover every current Toolbox call site.

Both the native and default Toolbox configurations built with MSVC for x86, including DBBox, SCTracker and ExamplePlugin. The standalone tests also passed with clang-cl, which warns about `offsetof` on non-standard-layout game types. The layout checks depend on the Win32 ABI. Building DBBox with this MSVC version also required including the full `Hotkey` definition in `Condition.h`.

## Manual release checks

1. Confirm a clean startup, one Toolbox instance, no loaded `gwca.dll`, and successful plugin load and unload. Repeat after a full Toolbox unload and reload.
2. Test character selection, login, map changes, observer mode and district changes. Verify the packet logger, instance flags, player identity and item material costs.
3. Exercise manual and automatic targeting, cleared targets, held keys and single presses across a UI rebuild. Verify party invitations, hard mode, friend updates, status selection, whispers and chat notifications.
4. Check frame creation, destruction and resizing. Verify rendering and device resets on each supported backend. Exercise shutdown while callbacks are active.
5. For rollback, use the default host and its matching plugin binaries together in a fresh process. Leave the pinned GWCA assets available for that build.
