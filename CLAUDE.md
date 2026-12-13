# CLAUDE.md — Branch Output Plugin for OBS Studio

## Scope of This File

- This file holds the rules to follow when adding or changing a feature, the pitfalls they guard
  against, and the constraints the code cannot show: lock order, thread affinity, call order,
  ownership, and external constraints of OBS, Qt, and the toolchain.
- It does not describe behavior that the code shows, list files, functions, settings, or UI
  elements, or specify the installers. Read the code for those.
- Manual test items go to [TESTING.md](TESTING.md), not here.
- When a change adds or changes a feature, add a line here only for a rule that a later change
  could break without knowing it.

---

## Project Overview

**Branch Output** is an OBS Studio plugin (shared library / module) that adds an effect filter allowing
individual sources or scenes to stream and/or record independently from the main OBS output.
It also adds **Program Outputs**, which stream and/or record the OBS program (the main canvas)
with their own encoders and settings, in the same way as the filter.
It is developed and maintained by **OPENSPHERE Inc.** under the GPLv2+ license.

- Repository language: **C++ 17** with **Qt 6** for UI
- Build system: **CMake** (≥ 3.16)
- Based on the official [obs-plugintemplate](https://github.com/obsproject/obs-plugintemplate)
- Target OBS Studio version: **≥ 30.1.0** (Qt6, x64 / ARM64 / Apple Silicon)

Where the classes live, when the file name does not tell:

- `BranchOutput` (`branch-output.hpp`): `branch-output.cpp`, the per-output-type files
  (`plugin-streaming.cpp` / `plugin-stream-recording.cpp` / `plugin-replay-buffer.cpp`),
  `plugin-hotkey.cpp`, and `plugin-ui.cpp`.
- `BranchOutputFilter` (`plugin-main.hpp`): `plugin-main.cpp`, with its hotkey registration hooks in
  `plugin-hotkey.cpp` and its `getProperties()` in `plugin-ui.cpp`.
- `BranchOutputProgram`: `plugin-program.cpp`; `BranchOutputProgramManager`: `program-manager.cpp`;
  the proxy path of a Program Output: `video/main-texture-proxy.cpp`.

---

## Build Instructions

### Prerequisites

| Platform | Toolchain |
|----------|-----------|
| Windows  | Visual Studio 17 2022, CMake ≥ 3.16, Qt 6 |
| macOS    | Xcode ≤ 16.4.0 (macOS SDK ≤ 15.5), CMake ≥ 3.16, Qt 6 |
| Linux    | GCC / Clang, CMake ≥ 3.16, Qt 6 |

- macOS: Xcode 26 / macOS SDK 26 and later are unsupported because of OBS Studio's build
  dependencies.
- OBS Studio sources and pre-built dependencies are fetched through `buildspec.json`.
- CMake presets: `windows-x64` / `windows-ci-x64`, `macos` / `macos-ci`, `linux-x86_64` /
  `linux-ci-x86_64`.

### Formatters

- clang-format: CI enforces version **17.0.3** exactly (`build-aux/.run-format.zsh`); another
  version may format differently and fail the check.
  - Windows: `winget install -v 17.0.3 LLVM.LLVM`; macOS: `brew install llvm@17`; Linux:
    `clang-format-17` from the package manager.
- cmake-format: **0.6.13** or later (`pip install cmake-format>=0.6.13`), configured in
  `.cmake-format.json`.

```powershell
# PowerShell
Get-ChildItem -Recurse -Path src -Include *.cpp,*.hpp,*.h,*.c | ForEach-Object { clang-format -i -style=file -fallback-style=none $_.FullName }
Get-ChildItem -Recurse -Include CMakeLists.txt,*.cmake | Where-Object { $_.FullName -notmatch 'build_' } | ForEach-Object { cmake-format -i $_.FullName }
```

```bash
# Bash / Zsh
find src -type f \( -name '*.cpp' -o -name '*.hpp' -o -name '*.h' -o -name '*.c' \) -exec clang-format -i -style=file -fallback-style=none {} +
find . -type f \( -name 'CMakeLists.txt' -o -name '*.cmake' \) -not -path '*/build_*/*' -exec cmake-format -i {} +
```

### Windows

```powershell
# Configure + Build + Install both packages into release/Package and release/Package-obs30-32
.\build.ps1

# Also compile the two installers into release/
.\build.ps1 -installer
```

Or manually:

```powershell
cmake --fresh -S . -B build_x64 -G "Visual Studio 17 2022" -A x64
cmake --build build_x64 --config RelWithDebInfo
cmake --install build_x64 --component plugin --prefix release/Package --config RelWithDebInfo
cmake --install build_x64 --component plugin-legacy --prefix release/Package-obs30-32 --config RelWithDebInfo
```

- A Windows build gives two packages: `plugin` for OBS 33 or later (the plugin folder layout) and
  `plugin-legacy` for OBS 30.1–32.x (the `obs-plugins\64bit\` layout).
  - Every Windows `install()` in `cmake/windows/helpers.cmake` belongs to one of the two
    components, and a new install rule comes in a pair, one per component, with the destination
    of each layout.
  - Every `cmake --install` on Windows passes `--component`; without it, both layouts go into one
    folder.
  - Install into empty folders: `cmake --install` adds to what the folder already holds.
- Every package file name starts with `<name>-<ver>-windows-x64` (`name` / `version` of
  `buildspec.json`), which the upload glob of `build-project.yaml` and the release globs of
  `push.yaml` match.
- Both installers come from `cmake/windows/resources/installer-Windows.iss.in`; the ISCC define
  `/DLegacy` selects the package for OBS 30.1–32.x.
  - The template signs with `SignTool=default`, so `build.ps1 -installer` and
    `Package-Windows.ps1 -BuildInstaller` run the sign tool, which waits for its PIN.
  - To compile an installer only to check it, copy `build_x64/installer-Windows.generated.iss`,
    which `configure_file()` generates from the template, to another name in `build_x64/` (its
    `Source` paths are relative to that folder), remove that line from the copy, and pass the
    copy to `iscc` with the arguments `build.ps1` uses.
- CI builds the zips only; the release installers are built locally with `build.ps1 -installer`.

---

## Architecture

- `BranchOutput` (a `QObject` subclass) holds the logic shared by all outputs. The parts that
  depend on the input are pure virtual hooks implemented by two derived classes:
  - `BranchOutputFilter`: the input is the filter's parent source.
  - `BranchOutputProgram`: the input is the OBS program (a Program Output).
- `hasFilterPipeline()` is true for the filter only. Put filter-only options and behavior behind
  it: filter input, blanking and muting, filter audio, and suspending the recording while the
  source is collapsed.
- The constructor of each derived class calls `initializeSettings()`, which must call no virtual
  hook.
- `BranchOutputProgramManager` is the only owner of Program Outputs and runs on the UI thread only.
- `obs_module_load()` registers four source types, which must stay registered at module load:
  `osi_branch_output` (the filter), `osi_branch_output_proxy`, `osi_branch_output_program`, and
  `osi_branch_output_program_proxy`.
  - The last three are private and carry `OBS_SOURCE_CAP_DISABLED`, so that they never appear in
    OBS's add-source menu.

### Threading Model

- OBS callbacks (video render, audio filter, video tick, signals, hotkeys) may run on threads other
  than the UI thread.
- Recursive mutexes, all per `BranchOutput` (none at module scope): `outputMutex` (an
  `OutputMutex`), `audioMutex`, and `AppliedSettings::mutex`.
  - Lock order: `outputMutex` → `audioMutex` → `AppliedSettings::mutex` (leaf: nothing is acquired
    while it is held).
  - Take a lock with one RAII statement: `OutputLock` for `outputMutex` and `MutexLock` for
    another pthread mutex (`locking.hpp`), and `QMutexLocker` in `AudioCapture`. Do not call
    `pthread_mutex_lock()` / `pthread_mutex_unlock()` directly.
- Actions take `outputMutex` in exactly one section (one `OutputLock` statement), and their caller
  holds none of the plugin's mutexes.
  - They are the functions declared in the protected block of `branch-output.hpp` that starts with
    "Actions", the public actions (`getOutputControlState()` and those declared under "Actions" in
    the `public:` section), and the filename format override procs.
  - An action checks inside the section its preconditions on the state that `outputMutex` guards,
    and returns without a change when they no longer hold; its caller decides only whether to
    call it.
  - The `*Individual()` actions leave the user toggles (`isStreamingUserEnabled()` and the like) and
    OBS's output state (`obs_frontend_streaming_active()` and the like) to their caller,
    `onIntervalTimerTimeout()`, which checks them before the call; a toggle changed after that check
    may take effect only at a later tick.
    - For streaming, the caller checks only that the toggle of some slot is on
      (`isAnyStreamingUserEnabled()`), and `startStreamingIndividual()` skips inside its section
      the slots whose toggle is off.
  - Before the section, an action reads no field that `outputMutex` guards. After it, an action
    does only what must run without the lock, such as `unregisterReplayBufferOutputHotkey()`,
    `updateRecordingFormatAndSplit()`, and the release of the references taken in the section.
  - An action calls no other action.
  - Declare a new action that is not public in the protected block.
- Functions that run with `outputMutex` held never take it themselves, and start with
  `outputMutex.checkHeld(__func__)`.
  - They are the functions declared in the block of `branch-output.hpp` that starts with
    "Functions that run with outputMutex held", the overrides of the hooks in that block, and
    `BranchOutputFilter::setBlankingActive()`.
  - A function that also has a thread check (`checkUiThread()` / `checkUiOrDestroyThread()`) puts
    the hold check first and the thread check right after it.
  - A caller that does not hold `outputMutex` calls them through an action.
  - Declare a new function that needs `outputMutex` held in that block, with the same check.
- The interval timer tick (`onIntervalTimerTimeout()`), `restartOutput()`, the status dock, the
  hotkey callbacks, and `setSuspended()` / `beginRemoval()` / `onRemovalTick()` of
  `BranchOutputProgram` take none of the plugin's mutexes themselves, and their callers hold none.
  - The actions they call take `outputMutex`, and `appliedSettings.get()` takes
    `AppliedSettings::mutex`.
  - They read no field that `outputMutex` guards: they read the output state from
    `takeOutputSnapshot()`, `getOutputControlState()`, or atomics, and change it through actions.
    Do not add a read of a field that `outputMutex` guards outside a section.
  - The tick takes its snapshot once, and no check of the tick reads a snapshot field that an
    action earlier in the same tick may have changed. A new check in the tick keeps this order.
- Blanking is decided by `decideBlanking()`, which takes no plugin mutex and reads only the
  settings and the visibility of the input, and applied by `applyBlanking()`, which runs with
  `outputMutex` held.
  - `evaluateBlanking()` is the action that runs both; `ensureInfrastructure()` calls
    `applyBlanking(decideBlanking(settings))` instead.
- The libobs hotkey mutex is outside the lock order above, and both nestings occur:
  - libobs takes the hotkey mutex under `outputMutex` when the stop paths release the last
    reference of an output, encoder, or service (`obs_context_data_free()` →
    `obs_hotkeys_context_release()`), and, on OBS 30.1–32.x, when a `replay_buffer` output is
    created.
  - Hotkey callbacks run under the hotkey mutex, and those for pause / unpause / split / chapter /
    save take `outputMutex`.
  - The two nestings can deadlock when they run on different threads at once on the same instance,
    for example with a hotkey that obs-websocket's `TriggerHotkeyByName` triggers on its worker
    thread (#183).
- `outputListSnapshotMutex` (module scope, non-recursive, never destroyed) guards only the
  output-list snapshot swap and is never nested with the others.
- An element of `audios[]` is written with both `outputMutex` and `audioMutex` held, and read with
  either held: the output paths read it with `outputMutex`, and `audioFilterCallback()` and
  `setAudioCapturesActive()` with `audioMutex`.
  - Create the `AudioCapture` and the audio encoder, and get the `audio_t`, into locals first, and
    take `audioMutex` only to assign them to `audios[i]`.
  - `QMutex` protects the audio buffers in `AudioCapture`.
- A field that OBS signal callbacks or lock-free readers access without a lock is a `std::atomic`.
- UI updates from other threads go through `QMetaObject::invokeMethod` with
  `Qt::QueuedConnection`.
- UI thread only: `BranchOutputProgramManager`, `attach()` / `detach()` / `setSuspended()` /
  `beginRemoval()` / `openSettings()` of `BranchOutputProgram`,
  `BranchOutputFilter::syncIntervalTimer()`, and the status dock.
  - Program Output hotkey registration reads the profile config, so it runs on the UI thread only:
    `BranchOutputProgram::updateCallback()`, which runs on the graphics thread for a deferred
    update, queues `syncHotkeys()` to the UI thread.
- Creating, starting, stopping, and reconnecting outputs, and building and releasing the
  infrastructure, run on the UI thread only. The one exception is `stopOutput()`, which
  `destroyCallback()` runs on the libobs destroy thread.
  - No lock serializes these operations across instances: this rule, and the Qt event loop running
    one timer tick at a time, keep the operations of different instances from overlapping.
  - The exception can overlap a UI thread operation of another instance, so protect state shared
    across instances that a stop path touches without relying on this rule.
  - A new function that calls libobs for these operations starts with `checkUiThread(__func__)`
    (create, start, reconnect, build) or `checkUiOrDestroyThread(__func__)` (stop, release).
- The CMake option `ENABLE_LOCK_CHECKS` (default OFF) enables the checks of `locking.hpp`: the UI
  thread rule above and `OutputMutex::checkHeld()`. A violation logs a `LOG_ERROR` starting with
  `Lock check failed` and processing continues.
  - Check a change to locking or threading with a build that has it ON. `build.ps1` reconfigures
    with `--fresh` and cannot pass it: configure with `cmake` and `-DENABLE_LOCK_CHECKS=ON`.
- `runningOutputs` mirrors the running state of each output type for readers that take no lock
  (the dock rows, the hotkey sync pass, the all-slot streaming hotkey callbacks).
  - `updateRunningOutputs()` rewrites it with `outputMutex` held. It takes no lock and calls no
    hotkey API, so it may be called from any thread and with the plugin's mutexes held.
  - It queues `BranchOutput::onRunningOutputsChanged()` with a copy of the member `contextWeak`,
    never `this`.

---

## Code Style & Formatting

- C++: C++17, column limit 120, 4-space indent, next-line braces for functions and same-line
  braces for control statements (`.clang-format`).
- CMake: line width 120, tab size 2 (`.cmake-format.json`).
- CI checks both formats on PRs to `master`/`main`/`dev` and on pushes to `master`/`dev`.

---

## Coding Guidelines

### General Rules

1. **Follow OBS plugin conventions** — Use `obs_log()` for logging, `OBS_DECLARE_MODULE()` for entry, locale via `obs_module_text()`.
2. **RAII wrappers** — Always use `OBSSourceAutoRelease`, `OBSDataAutoRelease`, etc. instead of manual `obs_*_release()`.
3. **Thread safety** — Any data shared between OBS callbacks and UI must be guarded by mutex. Use `QMetaObject::invokeMethod` with `Qt::QueuedConnection` when calling UI methods from non-UI threads.
4. **Settings migration** — When changing settings schema, add backward-compatible migration code to
   `BranchOutput::initializeSettings()`, which the constructors of both derived classes call (see
   the `audio_source` migration example there).
5. **Qt MOC** — Classes using `Q_OBJECT` must be in headers. `AUTOMOC`, `AUTOUIC`, `AUTORCC` are enabled.
6. **Callback data** — Hand a `BranchOutput` instance to OBS callbacks only through
   `toCallbackData()`, and convert the data pointer back only through
   `BranchOutput::fromCallbackData()`.
   - In callbacks a derived class registered, use `BranchOutputFilter::fromFilterCallbackData()` /
     `BranchOutputProgram::fromProgramCallbackData()`.
   - Do not `static_cast` a `void *` that points to a `BranchOutput` instance.
   - This applies only to data that carries a `BranchOutput` instance: other data (temporary structs
     such as `SyncContext` in `plugin-hotkey.cpp`, the frontend event callbacks of the dock and the
     manager, `MainTextureProxyContext`) is cast with `static_cast`.

### Naming Conventions

- **Classes**: PascalCase (`BranchOutput`, `BranchOutputFilter`, `AudioCapture`)
- **Methods**: camelCase (`startOutput`, `stopRecordingOutput`, `onIntervalTimerTimeout`)
- **Constants/Macros**: UPPER_SNAKE_CASE (`MAX_SERVICES`, `FILTER_ID`, `OUTPUT_MAX_RETRIES`)
- **Member variables**: camelCase, no prefix (`contextSource`, `videoEncoder`, `recordingActive`)
- **Static callbacks**: camelCase with descriptive prefix (`onEnableFilterHotkeyPressed`, `audioFilterCallback`)

### Ternary Operators

- **Avoid multi-line ternary expressions** — clang-format cannot reliably format nested or multi-line ternary operators (`a ? b : c`) in a readable way. Use `if`/`else if`/`else` statements instead when the expression would span multiple lines.

### Error Handling

- Use `obs_log(LOG_ERROR, ...)` for errors, `LOG_WARNING` for warnings, `LOG_INFO` for lifecycle events, `LOG_DEBUG` for verbose tracing.
- Check return values from OBS API calls; handle gracefully (do not crash OBS).
- Never throw C++ exceptions across OBS API boundaries.

### Localization

- All user-facing strings must use `obs_module_text("Key")` or the `QTStr("Key")` helper.
- Add new keys to `data/locale/en-US.ini` (primary) and ideally to `ja-JP.ini`.
- Locale files use INI format: `Key="Value"`.

---

## Testing

- There are no automated tests. Verify a change by hand in OBS Studio with the items of
  [TESTING.md](TESTING.md) it can affect, on OBS 30.1.x and the latest stable release.
- When a change adds a feature or fixes a defect that a manual check can catch, add the check to
  TESTING.md.
- The regression skills (`.claude/skills/regression*`) run their own cases on each OS.

---

## CI / CD

- Release tags follow semver: `X.Y.Z` for stable, `X.Y.Z-beta` / `X.Y.Z-rc` for pre-releases.
- Pushes of tags and of `master`/`main`/`dev`/`release/**` run the format check, the build, and the
  release creation (`push.yaml`); PRs to `master`/`main`/`dev` run the format check and the build
  (`pr-pull.yaml`).

---

## Common Tasks for AI Agents

### Adding a New Setting / Feature

1. Add the setting key to `BranchOutput::getDefaults()` in `plugin-ui.cpp`.
   - A Program Output takes its defaults from `BranchOutputProgram::getProgramDefaults()`
     (`plugin-program.cpp`), which calls it and then changes the `resolution` default to `output`.
2. Add UI controls to the shared groups in `plugin-ui.cpp` (use OBS properties API:
   `obs_properties_add_*`), which appear in both properties dialogs.
   - Put filter-only settings inside a `hasFilterPipeline()` check.
3. Handle the setting in `ensureInfrastructure()` / `startOutput()` / `stopOutput()` and the
   per-output-type helpers as needed.
   - `updateCallback()` publishes the snapshot and does not restart outputs (see Applied settings
     snapshot under Important Warnings).
   - Add a key written outside the properties dialog (such as a flag written on save) to
     `nonPropertyKeys` in `plugin-program.cpp`; otherwise a Program Output takes that write for a
     settings change and restarts.
   - Add a key that decides which outputs run or where they stream to
     `BranchOutput::pinOutputLineup()` (Discard in the properties dialog restores only the keys that
     had a user value when it opened).
4. Add locale strings to **all** locale files under `data/locale/` (`en-US.ini`, `ja-JP.ini`, `zh-CN.ini`, `ko-KR.ini`, `de-DE.ini`, `fr-FR.ini`, `ca-ES.ini`, `ro-RO.ini`, `ru-RU.ini`, `uk-UA.ini`). `en-US.ini` is the primary (required); all others should also be updated.
5. Ensure backward compatibility — existing saved settings must still load correctly.
   - Put migration code in `BranchOutput::initializeSettings()`.

### Modifying Streaming

- Up to `MAX_SERVICES` (8) slots; build indexed property names with `getIndexedPropNameFormat()`.

### Modifying Audio Handling

- Filter audio exists on the filter only; a Program Output skips such a track with a warning.
- A master track uses `MasterAudioCapture` on a filter with both blanking and muting enabled, so
  that it can be muted; elsewhere it uses `obs_get_audio()` with the track's mix index.

### Modifying Stream Recording

- When adding a native muxer (hybrid) format, update `getNativeMuxerOutputId()`, `getFormatExt()`,
  and `formatAcceptsCodec()` together.
- With `suspend_recording_when_source_collapsed` on a filter, `recordingPending` holds a recording
  back while its source is collapsed, and a pending recording writes nothing.
  - A tick that handles a collapse pauses the recording (`pauseRecordingForCollapse()`) while no
    streaming or replay buffer is active and the video encoder has no frame rate divisor, suspends
    it otherwise (`stopRecordingOutput(true)`), and sets `recordingPending` either way: libobs
    pauses the encoders, which the other outputs share, and a CPU encoder with a frame rate divisor
    may miss the unpause, after which it drops all video and no stop of the recording completes.
    When the recording cannot be paused (its output is inactive or `obs_output_pause()` fails), it
    suspends the recording; it never leaves the recording unpaused and not pending to retry at a
    later tick.
  - While no streaming is active, a recording whose active output is paused by hand is left as it
    is and not made pending.
  - While a recording is pending, no path restarts its output, re-creates it, or unpauses it, until
    a tick sees the source back and calls `resumeCollapsedRecording()` or
    `recreateSuspendedRecording()`. A stop of the recording ends the pending state.
  - When the output of a pending recording has stopped, suspend the recording instead of resuming
    or restarting that output, as `maintainRecordingOutput()` and `resumeCollapsedRecording()` do:
    libobs keeps the paused flag of an output that stopped while paused.
  - These rules hold back a pending recording only, not every recording while the source is
    collapsed. A recording that is not pending may still run, or be restarted by
    `maintainRecordingOutput()`, on a tick that does not handle the collapse, such as one where
    the recording output has stopped and no other output is alive, one where blanking hides the
    source, or one that defers a restart.

### Modifying Replay Buffer

- In OBS 30.1–32.x, obs-ffmpeg registers a `ReplayBuffer.Save` hotkey on every `replay_buffer`
  output, and its assignments are never saved.
  - `createAndStartReplayBuffer()` hands the output it creates back to the caller as a weak
    reference; once every lock is released, the caller passes it to
    `unregisterReplayBufferOutputHotkey()`.
  - Any new path that creates a `replay_buffer` output must do the same.

### Modifying Video Cropping

- `BranchOutput::calculateCrop()` clips negative values to the intersection with the source, and
  its empty result (`std::nullopt`) is a collapsed source for `ensureInfrastructure()`.
- Do not round the input (`getSourceResolution()`) or the crop to even sizes; only
  `determineOutputResolution()` rounds the output resolution up to even, and libobs scales.
- The crop preview rectangle is transient: it is never saved to the settings.

### Modifying the Status Dock

- An output has rows for its listed output types (`listedOutputTypes()`): those enabled in the
  applied settings and those still running.
  - Both `addOutput()` and `syncOutputRows()` build the row list from `listRowKeys()`.
  - `BranchOutput::onRunningOutputsChanged()` calls `syncOutputRows()` as a queued call, not from
    the dock timer, so that rows follow a running state change also while the dock is hidden.
  - Every output has a row with `groupIndex` 0; with no listed output type, it is a "None" row.
- Callers use `queueAddOutput(contextSource)` from any thread.
  - A call queued to the dock or one of its cells that dereferences an output carries the weak
    reference of its context source, not a raw `BranchOutput *`.
  - `FilterCell` and `OutputCell` keep the context source as a weak reference and resolve it
    before use.
  - `removeOutput(BranchOutput *)` uses the pointer as a comparison key only.
- While a row is in the table, the table owns its items. `removeOutput()` calls `detachFromTable()`
  before `removeRow()`; from then on, queued calls can still reach a cell until its deferred
  delete.
- The row context menu and the dialogs it opens run nested event loops, during which the dock timer
  can delete the row: copy the weak reference and the name before opening the menu, and touch no
  row afterwards.
- The dock uses only the public interface of `BranchOutput`, which declares no friend.
  - A row reads the state of its output, the output's strong reference and the start counts
    included, only from one `getOutputControlState()` call per update or Reset, made while a
    strong reference to its context source is held.
- Any path that starts a recording or replay buffer output increments, in the same `outputMutex`
  critical section and right after a successful `obs_output_start()`, each start count
  (`recordingStartCount`, `recordingBytesStartCount`, `replayBufferStartCount`) whose counters that
  start restarts from 0; Reset baselines are cleared by them.
  - `mp4_output` / `mov_output` keep their byte count across a stop / start of the same object,
    so such a start does not increment `recordingBytesStartCount`.
- Sorting (`sort()` / `compareRows()`):
  - `compareRows()` reads only the cell items, `info`, `outputType`, and `streamingIndex` of the
    rows, never `row->branchOutput`, because `removeOutput()` calls `sort()` when the output may
    already be deleted.
  - The Drop Frames / Sent Size / Bit Rate cells always hold a `double` in `ValueRole`, rounded to
    the displayed precision, and -1.0 (`NO_STAT_VALUE`) without a value. Set them only through
    `LabelCell::setTextValue(text, sortValue)` or `OutputTableRow::clearStats()`; a `double`
    compared with a string makes the order intransitive.
  - A new column with a cell item also needs a case in `OutputTableRow::cellItem()` and a line in
    `OutputTableRow::setSortRank()`.
  - `sortItems()` is always called with the Filter column in ascending order (the rank is in
    `SortRankRole`), and the header's sort indicator is set back afterwards.
  - Keep the `OutputStatusTable::isSorted()` check before `sortItems()`: it is part of the
    workaround for #209, a crash on macOS during a sort while an accessibility client is attached.
- The output-list snapshot (`publishOutputListSnapshot()`) is built only from the rows' own copies
  (`BranchOutputInfo`), never from `row->branchOutput`, which may already be freed.
  - OBS 30.1 / 30.2 duplicate a scene collection by reassigning the UUIDs of the live sources, so
    `refreshOutputUuids()` re-reads them through each row's `contextWeak`.
- Rename of a Program Output rejects an empty name and a name another Program Output uses, both
  in the dock and in `BranchOutputProgramManager::renameProgram()`.
- Removal order of a Program Output (`removeProgram()` and `finishRemoval()`):
  1. Move the source from `programs` to `removingPrograms`, and connect `removalReady` first,
     because `beginRemoval()` emits it at once when no output is running.
  2. `beginRemoval()` sets `removing` (which stops output starts and row re-adds), removes the dock
     rows, and starts a graceful stop.
  3. `savePrograms()`.
  4. `obs_source_remove()`, last, because closing an open properties dialog can run a nested event
     loop (unsaved-changes prompt).
  5. When `removalReady` arrives, `finishRemoval()` calls `detach()` and drops the last strong
     reference.

### Modifying Program Outputs

- Only `BranchOutputProgramManager` creates and owns Program Output context sources
  (`obs_source_create_private()` / `obs_load_private_source()`).
- The context source's `video_render` serves only the properties dialog preview; the outputs never
  render this source.
- The direct path uses OBS's main video (`obs_get_video()`) as is; see Video output ownership under
  Important Warnings.
- The manager never writes a `branchOutputPrograms.json` it could not read or whose version
  differs.
- On `PROFILE_CHANGING` and `EXIT`, the manager saves and then stops the outputs synchronously
  (`detach()`), because OBS may reset the video right after.
- The constructor passes `inheritRecentCrop` false to `initializeSettings()`, because the crop in
  `recently.json` is in the coordinates of a filter's parent source.

### Modifying Hotkeys

- Hotkey registration and the binding cache are implemented in `src/plugin-hotkey.cpp`. The per-output-type hotkey callbacks live with their output type (`plugin-streaming.cpp` / `plugin-stream-recording.cpp` / `plugin-replay-buffer.cpp`).
- Add the new hotkey's base name and locale key as a `HotkeyText` constant at the top of
  `plugin-hotkey.cpp`, and its ID member to `BranchOutput` (`branch-output.hpp`), initialized to
  `OBS_INVALID_HOTKEY_ID` / `OBS_INVALID_HOTKEY_PAIR_ID` in the `BranchOutput` constructor.
- Wire it into the sync function of the group it belongs to (`syncFilterToggleHotkeys()` / `syncStreamingAllHotkeys()` / `syncStreamingSlotHotkeys()` / `syncRecordingHotkeys()` / `syncReplayBufferHotkeys()`), plus `captureRegisteredHotkeyBindings()` and `updateHotkeyDescriptions()`.
- A group is registered and unregistered as a unit, and its registration state is decided by one representative ID. Register the representative first and abort the group when it fails.
- When adding a new group, wire it into both `syncHotkeyGroups()` and `unregisterAllHotkeys()`.
- `syncHotkeyGroups()` registers a group while its output type is listed (`listedOutputTypes()`).
  - The sync pass reads the running state, and for `syncHotkeys(nullptr)` the applied snapshot
    (`appliedSettings.get()`), inside the `obs_hotkey_update_atomic()` callback, so that a later
    pass is never undone by older inputs.
  - It reads the running state from `runningOutputs` and does not take `outputMutex`: on OBS
    30.1–32.x, creating a `replay_buffer` output takes the hotkey mutex while `outputMutex` is
    held.
- Register through `registerHotkeyWithRestore()` / `registerHotkeyPairWithRestore()` and unregister
  through `unregisterHotkeyWithCapture()` / `unregisterHotkeyPairWithCapture()`.
  - Only the derived classes' hooks (`registerHotkey()` / `registerHotkeyPair()`) call the libobs
    registration functions.
- Build the hotkey names and the cache keys from `hotkeyCacheUuid`, not from the source each time.
  - `rekeyHotkeyBindingsCache()` first brings the recorded UUID in line with the source's UUID.
  - It re-keys only the entries that end with the recorded UUID; entries of another filter are left
    to `pruneHotkeyBindingsCache()`.
- A Program Output registers frontend hotkeys, for which libobs restores no assignments: right after
  registration it loads the profile's `[Hotkeys]` value for each name the cache does not restore.
- See also the hotkey items under Important Warnings.

### Modifying the Script API

- The global procs `osi_branch_output_get_filter_list` / `osi_branch_output_get_output_list` read,
  under `outputListSnapshotMutex`, only the output-list snapshot, and touch neither the dock nor any
  output.
  - libobs has no API to remove a global proc, so once `moduleUnloading` is set they return the
    JSON of an empty list.
- Do not change the names, signatures, or JSON keys of existing procs, because published scripts
  depend on them; when changing a proc, update `API.md` / `API_ja.md` as well.

---

## Important Warnings

- **Do NOT call `obs_filter_get_parent()` in the `BranchOutputFilter` constructor** — it returns `nullptr` at that point. Use `addCallback()` instead.
- **`BranchOutputFilter` thread affinity** — the object belongs to the UI thread, but libobs also
  calls the filter on other threads.
  - `info.create`, `filter_add`, and `filter_remove` run on the thread that creates, adds, or
    removes the filter, which can be any thread (for example an obs-websocket worker that processes
    no events), and `info.destroy` runs on the libobs destroy thread.
  - `info.update` (`updateCallback()`) runs on the graphics thread for a deferred update.
  - Every other libobs callback and signal handler can also run off the UI thread.
  - Do not remove the `moveToThread()` at the end of the constructor.
  - Do not create a QObject child of the filter, such as a `QTimer`, in code that can run off the
    UI thread. Qt rejects a parent that lives in another thread, so the child would stay on a
    thread that may process no events. Hand the work to the UI thread with
    `QMetaObject::invokeMethod(this, ...)`.
  - Only `syncIntervalTimer()` creates, starts, and stops the interval timer.
    `addCallback()` / `removeCallback()` write `intervalTimerWanted` and then call it through
    `QMetaObject::invokeMethod(this, ..., Qt::AutoConnection)`, not `Qt::QueuedConnection`, so
    that a removal on the UI thread stops the timer at once.
  - In `destroyCallback()`, read no member after `deleteLater()`, because the UI thread may delete
    the object at once.
- **Private sources** are intentionally excluded for filters: a filter whose parent is private
  starts no timer, is not listed in the status dock, and does not save `recently.json`
  (`addCallback()`, `validateInput()`, `updateCallback()`).
  - A Program Output is a private source by design; `BranchOutputProgramManager` connects it to the
    timer and the dock through `attach()`.
- **Applied settings snapshot**:
  - `updateCallback()` must not restart outputs: it publishes the snapshot
    (`appliedSettings.replace()`), and the interval timer performs the restart once no streaming
    slot is in its initial start (`someStreamingsStarting()`).
  - Any path that restarts running outputs must go through `restartOutput()` and must not call
    `startOutput()` / `stopOutput()` directly.
    - `restartOutput()` stops the outputs gracefully, and defers the restart while a reconnecting
      slot is within `RECONNECT_ATTEMPTING_TIMEOUT_NS` of its latest "reconnect" signal.
    - A tick that defers a settings change restart reads the copy of `activeSettings` in its
      output snapshot (the settings the running outputs were built from), not the applied
      snapshot, and skips the individual starts, the pause or suspension of the recording for a
      collapsed source, and the re-creation of a suspended recording; a new step in
      `onIntervalTimerTimeout()` decides the same for itself.
      - `resumeCollapsedRecording()` still runs on such a tick when the source comes back: it
        unpauses the recording, or suspends it when its output has stopped, and cuts no running
        recording.
    - While only a source resolution change waits, the tick reads the applied snapshot and the
      individual starts still run, because they come before the resolution check; the restart
      stops them.
    - A tick that defers a restart still runs the input availability check (`isInputAvailable()`)
      and `evaluateBlanking()`; do not return early before them while a restart waits (see #274).
  - Output start and the output / encoder / service settings built for it read
    `appliedSettings.get()`, because the live settings hold unapplied edits of the properties
    dialog.
  - `obs_source_get_settings()` is used only where the live object itself is required:
    `getProperties()`, the crop preview in `videoTickCallback()`, the settings handed to
    `syncHotkeys()` by `BranchOutputFilter::addCallback()` / `updateCallback()` and
    `BranchOutputProgram::attach()`, `BranchOutputProgram::openSettings()`, and
    `onPropertiesDestroyed()`.
  - A Program Output publishes only when the settings changed (`settingsEquivalent()`), so OK
    without changes does not restart it; the filter publishes on every call.
  - A Program Output reconciles on close (`onPropertiesDestroyed()`), because the properties
    dialog's Cancel restores the live settings without calling `update`.
  - The status dock reads `getAppliedSettings()` (the last applied settings), not
    `activeSettings`; the two differ while a restart is deferred.
- **Encoder compatibility** — The plugin maps "simple" encoder names to actual encoder IDs, with version-specific fallbacks (OBS 30 vs OBS 31). See `getSimpleVideoEncoder()` in `utils.hpp`.
- **Memory management** — Use OBS RAII wrappers. Raw `bfree()` / `obs_data_release()` calls are error-prone.
- **`.gitignore` uses allowlist pattern** — New top-level files/directories must be explicitly un-ignored with `!` prefix.
- **Video output ownership** — `infrastructureReady` is set when `ensureInfrastructure()` completes
  and cleared by `releaseInfrastructureIfIdle()` (guarded by `outputMutex`); test it, not `view`, to
  tell whether the infrastructure exists, because `view` stays null on the direct path.
  - `videoOutputOwned` is set only while the instance owns `view` and the `video_t` obtained from
    it.
    - Only an instance that has it set stops its `video_t` (`video_output_stop()`) and removes the
      view (`obs_view_remove()`).
    - Even an owner skips `video_output_stop()` while `isVideoInputOutdated()` is true, because
      `obs_reset_video()` has already freed that `video_t`.
  - The direct path of a Program Output uses OBS's main video (`obs_get_video()`, with
    `videoOutputOwned` false), which must be neither stopped nor removed.
- **Running state mirror** — any new path that changes the running state of an output type
  (`recordingActive || recordingPending`, `replayBufferActive`, `streamings[i].active`) calls
  `updateRunningOutputs()` after the write and before releasing `outputMutex`, the same way as the
  existing start and stop paths; otherwise the dock rows and the hotkey groups miss the change.
  - Stop paths also run in `info.destroy`, where libobs may already have freed the source's own
    weak reference: do not call `obs_source_get_weak_source(contextSource)` there, and use the
    member `contextWeak` that the `BranchOutput` constructor takes.
- **Hotkey name strings** (`EnableFilter.<uuid>` etc.) must not be changed. Existing user assignments are matched by name.
  - Program Outputs use the same names with the UUID of their private source, and the profile's
    `[Hotkeys]` values are matched by these names as well.
- **Never call a libobs hotkey API (including `obs_hotkey_update_atomic()`) while holding `outputMutex` / `audioMutex` / `AppliedSettings::mutex`.** libobs invokes hotkey callbacks while holding the hotkey mutex, and some of them take `outputMutex`. `AppliedSettings::replace()` / `get()` run under the hotkey mutex and under `outputMutex`, so they must not take any other mutex or call a libobs hotkey API.
- **Hotkey register/unregister/save/load/description updates, every access to
  `hotkeyBindingsCache` / `hotkeyCacheOwnedNames` / `hotkeyCacheUuid` other than the cache
  initialization in `BranchOutput::initializeSettings()`, and every call to `buildHotkeyName()` /
  `buildStreamingSlotHotkeyName()` must run inside an `obs_hotkey_update_atomic()` callback.**
  `obs_hotkey_set_description()` and `obs_hotkey_pair_set_descriptions()` take no lock of their
  own, and the name builders read `hotkeyCacheUuid`, which `rekeyHotkeyBindingsCache()` rewrites.
  - A new callback that builds hotkey names or touches `hotkeyBindingsCache` /
    `hotkeyCacheOwnedNames` calls `rekeyHotkeyBindingsCache()` first.
- **`syncHotkeys()` registers nothing while `canRegisterHotkeys()` is false** — do not remove that
  early return or the checks behind it.
  - `BranchOutputFilter::canRegisterHotkeys()` rejects a private parent, because
    `obs_hotkey_register_source()` rejects a private parent while
    `obs_hotkey_pair_register_source()` accepts one, which would break the representative-ID
    registration check.
    - `sourceIsPrivate()` enumerates sources, so the check runs outside the hotkey mutex (before
      `obs_hotkey_update_atomic()`).
  - `BranchOutputProgram` registers only while `attached && !removing`, checked again under the
    hotkey mutex (`beginHotkeyRegistration()`).
    - `detach()` clears `attached` before `unregisterAllHotkeys()`, so no registration outlives the
      unregistration (frontend hotkeys are not unregistered when a source is destroyed).
- **Recording format check comes first** — Every path that starts a recording calls `validateRecordingFormat()` before `ensureInfrastructure()` and before creating the recording output. It rejects a native muxer format whose output type this OBS does not register, and Hybrid MOV with a codec `mov_output` cannot write (it writes a broken file without an error). It reads the codecs from the `video_encoder` / `audio_encoder` IDs in the settings, so it assumes every encoder bound to the recording is created from those two settings.
- **Status table accessibility factory** — Call `OutputStatusTable::installAccessibilityFactory()` in `obs_module_post_load()` before the status dock is created, and `OutputStatusTable::removeAccessibilityFactory()` in `obs_module_unload()` after the dock is removed, so the status table never gets Qt's `QAccessibleTable` (QTBUG-149612 crash) and no plugin function stays registered in Qt after unload. Keep `Q_OBJECT` on `OutputStatusTable`: the factory matches its class name.

---

## Agent Teams

### Communication Language

- Agents must respond in the same language the user is using (e.g., reply in Japanese if the user writes in Japanese, in English if the user writes in English).

### Team Leader Policy

- The team leader must focus exclusively on orchestrating teammates.

### Team Creation Policy

- Team size should be 3–5 members, selected from the cast below based on the task.
- Each teammate must work on different files to avoid edit conflicts.
- Start with research and review, then launch the team for parallel execution.
- **Do not use subagents for tasks that can be handled by agent teams.**

  **Exception**: Use subagents for parallel reviews.

### Available Agents

Custom agents are defined under `.claude/agents/`. Available specialists: `cpp-sensei`, `obs-sensei`, `qt-sensei`, `network-sensei`, `translation-sensei`, `av-sensei`, `devops-sensei`, `python-sensei`, `lua-sensei`.

See each agent's file in `.claude/agents/` for its specific expertise and responsibilities.
