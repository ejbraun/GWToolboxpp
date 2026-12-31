# In-process GWCA for Win32

New Win32 configurations default to `GWTOOLBOX_NATIVE_GWCA=ON`. GWCA runs inside `GWToolboxdll.dll`. Bundled plugins link to the same callbacks, contexts and hooks. Existing build directories retain their cached option. Set it to `OFF` to reproduce the old 4.8.5 DLL build. WebAssembly is unchanged.

Players update one host DLL. The build embeds a small, code-free export forwarder. On startup Toolbox writes or repairs `Documents\GWToolboxpp\<ComputerName>\compatibility\gwca.dll`, compares every byte with the embedded resource, then loads the verified file by absolute path before opening plugins. This path is independent of the active profile. Keep the host name `GWToolboxdll.dll` because the forwarder names it explicitly. If another GWCA is already loaded or the file cannot be verified, Toolbox logs the error and refuses external plugins. Close other clients using an outdated copy before retrying a replacement.

| Consumer | Interface |
| --- | --- |
| Official 8.36 plugins | `GWToolboxPlugin_GetApi` v1, SDK 4.13.5.0 with `GWCA_ValidateApi` and 554 C functions |
| Legacy plugins such as GWSCLog | `ToolboxPluginInstance` when the C entry point is absent, 790 named exports and the 4.8.10.0 version check |
| Fork plugins | Link to the host. The fork keeps its DBBox child interface, version metadata and update lifecycle. |

The host checks the C API version and required entries before initializing a plugin. A declared but invalid C interface fails validation. The legacy C++ path still depends on the plugin's compiler ABI and data layouts. A matching name list alone cannot verify that a plugin behaves correctly.

This is an adaptation of the MIT-licensed PPCA sources from GWRLauncher's PotatoBox dependency. The original behavior was reconstructed against GWCA 4.8.5.0. The current SDK snapshot is under `Dependencies/GWCA/sdk`. The Ghidra decompilation, PE exports and client code guided the changes. Compiler output cannot recover the original C++ source verbatim. See [LICENSE](LICENSE) for the source attribution.

## Building and testing Toolbox

Use the repository's normal vcpkg environment. From the repository root, these PowerShell commands keep the build and binaries separate from the default build.

```powershell
$out = "$PWD\build-native\bin"
cmake --preset vcpkg -B build-native -DGWTOOLBOX_NATIVE_GWCA=ON "-DCMAKE_RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO=$out"
cmake --build build-native --config RelWithDebInfo --target GWToolboxdll DBBox SCTracker ExamplePlugin
python Dependencies/GWCA/native/tests/verify_build.py "$out\GWToolboxdll.dll" "$out\DBBox.dll" "$out\SCTracker.dll" "$out\ExamplePlugin.dll" --forwarder "$PWD\build-native\GWToolboxdll\compatibility\gwca.dll"
```

Run the last command in a developer shell with `dumpbin.exe` available. It verifies both export sets, every forwarder target, the embedded copy, and the host imports of each bundled plugin. Omit ExamplePlugin if the example target is disabled. External plugins with direct `gwca.dll` imports use the compatibility module and are outside this bundled-plugin check.

## What changed

- The native build embeds only the export forwarder. The 4.8.5 DLL build retains the runtime resource, delay loader, binary patches and legacy detours.
- Manual and automatic target changes apply the standard target filter and clear stale IDs independently. Native Toolbox permits filtered NPCs only when both **Enable TAS functionality** and **Allow targeting of hidden NPCs** are on under **Settings → General → ToS**. Key events resolve the active input frame and queue key release for the next game tick.
- The game thread dispatches on `EventID::kRenderFinished` at altitude `-0x8000`. The first queued context capture reads the game's static TLS block. Friend notifications use the shared event dispatcher. Party requests select their row through the party window.
- `CharContext` is 0x450 bytes. District, language, current map, current map type, player flags, player number and email are at 0x22c, 0x230, 0x238, 0x240, 0x2ac, 0x2b0 and 0x3d0. The old progress-bar pointer could not be confirmed, so its region remains opaque.
- `ItemFormula` is 24 bytes. The implementation reads the count and address from the indexed client lookup. The tested client has 1,509 formulas, 3,499 skills and 898 map slots. The added map slots have no invented names.
- The native packet types and opcodes follow the SDK. The packet table has 488 slots. The new slot at 0x194 moves later 4.8.5.0 opcodes by one. `InstanceLoadInfo` is 0x19a and 32 bytes, including the final word at offset 0x1c. The native UI enum includes slots 0x10000113, 0x10000148 and 0x10000181. The native headers distinguish skill cancellations from interruptions. Inventory, controlled character and map props match the SDK sizes 0xac, 0x130 and 0x228.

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

The plugin test uses a scratch host built from the native objects, a direct-import legacy fixture and a C API fixture compiled with the 8.36 headers. It checks installation, file reuse, conflicting modules, stale-file repair, every forwarded address, callback delivery, removal and unload. It does not run the game or a user plugin. To test a locally built copy of the unmodified 8.36 ExamplePlugin, configure the standalone project with `-DGWCA_EXAMPLE_PLUGIN=<absolute path to ExamplePlugin.dll>`. This adds two load, initialize and unload cycles using the upstream plugin code.

The unit tests cover callback ordering, target validation, equipment dispatch, queue timing, event and packet handling, layout assertions, scanner boundaries and lifecycle cleanup. The client check maps the executable with imports unresolved, marks its code read-only and substitutes a recorder for MinHook. It runs context and manager resolution without calling the client, dispatching queued game work or enabling hooks.

For an independent check of function boundaries, run Ghidra's headless analyzer against a scratch project. The script uses the registered packet addresses to disassemble short functions that normal analysis skipped.

```powershell
$headless = 'C:\Projects\GWRLauncher\dependencies\support\analyzeHeadless.bat'
& $headless $check GwcaReview -import $latest -readOnly -scriptPath "$PWD\tools\gw-update\ghidra" -postScript ExportGwcaRanges.java "$check\handlers.txt" "$check\ranges.tsv"
python tools/gw-update/check_gwca.py $latest --previous $previous --ranges "$check\ranges.tsv" --check "$check\Release\gwca_client_check.exe"
```

An optional replay compares the historical scanner calls with the pinned 4.8.5 DLL. Supply `GWCA_SDK_DLL` to repeat that comparison against the 4.13.5 release verified by `sdk/gwca.json`. It requires the local `calls.inc` and `toolbox_calls.inc` research files. The reference DLL is copied into the standalone test output only when this option is enabled.

```powershell
cmake -S Dependencies/GWCA/native -B $check "-DGWCA_REPLAY_DIR=$PWD\research\client-update-2026-09-30\scan-replay" "-DGWCA_SDK_DLL=C:\Projects\GWRLauncher\dependencies\gwca_latest.dll"
cmake --build $check --config Release
ctest --test-dir $check -C Release --output-on-failure
python Dependencies/GWCA/native/tests/compare_scans.py "$check\Release\gwca_reference_scans.exe" "$check\Release\gwca_native_scans.exe" $previous $latest
```

## Historical 4.8.5 results for build 39167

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

At the time of that snapshot, the native and pinned DLL configurations both built with MSVC for x86, including DBBox, SCTracker and ExamplePlugin. The standalone tests also passed with clang-cl, which warns about `offsetof` on non-standard-layout game types. The layout checks depend on the Win32 ABI. Building DBBox with this MSVC version also required including the full `Hotkey` definition in `Condition.h`.

## Manual release checks

1. Confirm a clean startup, one Toolbox instance, a single `gwca.dll` from the computer's compatibility folder, and successful plugin load and unload. Repeat after a full Toolbox unload and reload.
2. Test character selection, login, map changes, observer mode and district changes. Verify the packet logger, instance flags, player identity and item material costs.
3. Exercise manual and automatic targeting, cleared targets, held keys and single presses across a UI rebuild. Verify party invitations, hard mode, friend updates, status selection, whispers and chat notifications.
4. Check frame creation, destruction and resizing. Verify rendering and device resets on each supported backend. Exercise shutdown while callbacks are active.
5. For rollback, use the previous host and its matching plugin binaries together in a fresh process. Leave the pinned GWCA assets available for that build.
