---
name: regression
description: Pre-release regression test of the Branch Output plugin on Windows, on portable OBS Studio builds downloaded from the official releases (33.0 latest, 32.2 final, 31.1 final, 30.1.2), driving OBS through its GUI with Windows-MCP and verifying outputs with ffprobe and OBS logs. Use before a release or when the user asks for a regression or run-through test of Branch Output on Windows.
---

# Branch Output Regression Test

Run the cases in `.claude/skills/regression/cases.md` on each target OBS version and record the results in a report, confirming before a release that the main path of every feature and the listed failure-prone edge cases still work.

## Input

The user may specify the following; interpret `$ARGUMENTS` accordingly.

- A subset of the target versions (default all four).
- The plugin build under test: the package for each selected version, each a folder in install layout or a release zip. The package for OBS 33.0 and later holds `osi-branch-output/osi-branch-output.dll`, with its `.pdb` when the package has one, and `osi-branch-output/data/` (its zip name has no `-obs30-32`); the package for OBS 30.1–32.x holds `obs-plugins/64bit/osi-branch-output.dll`, with its `.pdb` when the package has one, and `data/obs-plugins/osi-branch-output/` (its zip name ends in `-windows-x64-obs30-32.zip`). When the user gives no build, build the current checkout with `build.ps1` and use `release/Package` and `release/Package-obs30-32` respectively. When the user gives a build that lacks the package a selected version needs, stop and ask the user for it.
- Case IDs to run (default all).
- An existing report to resume: reuse the work folder and the build recorded in the report, and run only the cells that have no result. When the work folder is gone, redo Step 1 at the recorded work folder path with the OBS releases recorded in the report, without creating a new report, and before a case that relies on an earlier case's setup (the cases of `cases.md`'s "Program Output" on the cleanup and relaunch its preamble does before the first of them, the cases of `cases.md`'s "Filters and Program Outputs" on the filter its preamble adds, R14 on R13's hotkey assignments, M09 on that filter's Replay Buffer that R13 leaves on, M15 on the state its "State at the start" lists, R19 on the `BORegression2` Interlock "Always OFF" that M15 sets, and the cases after M01 on M01's Program Output), redo that setup.

## Layout

`{YYYYMMDD-HHmmss}` is the local time at which the run starts; both folders below use the same value. `{version}` is the full release version (for example `32.2.2`).

- `<work>` = `.claude/tmp/regression-{YYYYMMDD-HHmmss}/`: the working folder of the run.
  - `<work>/obs-{version}/`: the extracted OBS of each version. `<root>` below is the folder in it that contains `bin/64bit/obs64.exe`.
  - `<work>/media/`: test media shared by all versions.
  - `<root>/work/`: recordings and receiver captures of that version.
  - `<plugin-data>`: the plugin's data folder in that version: `<root>/plugins/osi-branch-output/data/` on 33.0 and later, `<root>/data/obs-plugins/osi-branch-output/` on 30.1–32.x.
- `.claude/tmp/regression-report/{plugin-version}-{YYYYMMDD-HHmmss}/`: the report and its evidence. It stays when `<work>` is deleted.

## Ground rules

- Start every OBS process, including relaunches within a case, from a shell as `<root>/bin/64bit/obs64.exe --portable --disable-updater` with the working directory `<root>/bin/64bit` (add `--profile` / `--collection` to select the fixture), which `launch.ps1` does.
  - Never start OBS from the Start menu or a desktop or taskbar shortcut: they start the installed OBS.
  - Never omit `--portable`: without it, even the extracted OBS reads and rewrites the installed OBS's settings under `%APPDATA%\obs-studio`.
  - Never use Windows-MCP's `App` tool in its launch modes (`launch`, `launch_executable`) on any `obs64.exe`, including `<root>/bin/64bit/obs64.exe`: OBS starts only through `launch.ps1`, and `launch` goes through the Start menu and starts the installed OBS without `--portable`.
  - After each launch, confirm `Portable mode: true` in the new log under `<root>/config/obs-studio/logs/`. If it is missing, quit OBS at once, stop the run, and report to the user, offering to restore `%APPDATA%\obs-studio` from the Step 1 backup.
- On the first launch of an instance, decline the Auto-Configuration Wizard (its bandwidth test streams to external services).
- When Windows Defender Firewall asks about `obs64.exe` (it can on the first launch with the obs-websocket server enabled), answer Cancel: connections on 127.0.0.1 need no permission.
- Run one OBS instance at a time.
- Quit OBS from its GUI (File → Exit, or the main window's close button through `quit.ps1 -Root <root>`) so the shutdown log is written. When `quit.ps1` reports the process still running, take a screenshot: a dialog may be waiting for an answer. Kill the process only when it hangs, and record the hang as a failure. After an unclean exit, OBS offers Safe Mode at the next launch; launch normally unless the case calls for Safe Mode.
- Stream only to local receivers on 127.0.0.1. Never stream to an external service.
- Keep each recording or stream to about 10–20 s unless the case says otherwise.

## Tools

- GitHub releases: `gh` against `obsproject/obs-studio` (release list, asset names and digests, download).
- Helper scripts. Each documents its usage at the top of the file. Run the Python ones with `py -3`; `obsws.py` needs the `obsws-python` package. Do not edit them during a run: write any other helper under `<work>/scripts/`, and report a defect of a bundled script to the user.
  - `.claude/scripts/regression/`: `media.py` (test media), `fixture.py` (the `cases.md` fixture, written while OBS is closed), `obsws.py` (obs-websocket requests), `obs-config.py` (scripts and saved hotkey bindings in the scene collection of a closed instance), `probe.py` (recording checks).
  - `.claude/skills/regression/scripts/` (PowerShell, `pwsh -NoProfile -File`): `launch.ps1`, `window.ps1` (front, maximize, resize, list), `quit.ps1`, `receiver.ps1` (named ffmpeg receivers, with `<work>/rx/` as their state folder).
- GUI: Windows-MCP (server `windows-mcp`, tools `mcp__windows-mcp__*`).
  - Prerequisite: the server is registered with the environment variable `WINDOWS_MCP_SCREENSHOT_BACKEND=pillow`. Without it, a Screenshot with `region` or `display` fails with `No module named 'cv2'`.
    - Confirm that the tools exist before Step 1, and on a resume before its first cell. The run's first Screenshot with `region` (normally at the first launch in Step 1.4) checks the backend.
    - Stop and tell the user when the tools are missing, or when region capture does not work: the error names `cv2` (tell the user that the server registration needs `WINDOWS_MCP_SCREENSHOT_BACKEND=pillow`), or a correct region inside the virtual desktop still fails after two retakes (tell the user the error). Quit a running OBS first, as under Ground rules. An out-of-bounds or invalid region is a coordinate mistake, not a reason to stop: fix the region and retake.
  - Required for adding Branch Output filters, except in R19's `CreateSourceFilter` item (a filter that `CreateSourceFilter` creates with settings takes in neither the profile's settings nor `recently.json`, unlike a filter added in the GUI, and starts its outputs without Apply when an output type is on, so it bypasses the path the other cases check), the filter properties (including the filter's own Apply button), a Program Output's properties dialog where a case checks it, the "Branch Output Status" dock (including its "+" menu and its rows' context menus), Settings → Hotkeys, Tools → Scripts, hotkey presses, and Undo together with the deletion it reverts (Undo reverts only GUI operations).
  - Use only these tools and modes:
    - `Screenshot`, always with a `region` that stays within the windows the step operates on or judges and includes every part of them the step needs to see: an OBS window, dialog, or menu, or a window the step makes OBS open (the Explorer window of the folder cell in R12, the firewall prompt). A narrower region is the only way to zoom in. Do not use `display` or `use_annotation`. A wider capture shows the user's other windows.
    - `Click` with `loc`: left and right button, and `clicks` (for example a double-click).
    - `Move`: hover, and drag with `drag=true` and `from_loc` (for example to widen the dock's columns).
    - `Scroll`.
    - `Shortcut`: single keys (`esc`, Delete, Enter) and combinations (Ctrl+A, Ctrl+V, and hotkeys such as `ctrl+alt+shift+f5`, both when assigning them in Settings → Hotkeys and when pressing them while OBS's main window has focus).
    - `MultiSelect` for quick repeated clicks on one spot (the five quick eye-icon toggles of R19): repeat the same `loc` in `locs` and set `press_ctrl` to false, since its default true holds Ctrl down during the clicks.
    - `ControlStatus`, and `DisplayInventory` (display layout and scale).
    - `App` in `switch` mode, only as the fallback for bringing OBS to the front below.
  - Never use the calls that read the UI Automation tree: `Snapshot`, `WaitFor`, `Type`, and the `label` argument (a Snapshot element id). Even with `region`, Snapshot returns all text of other applications' windows hidden behind OBS, which can expose credentials, and UI Automation access turns on OBS's Qt accessibility for the rest of the process (OBS then logs `Selection index 0 out of range.`).
  - Do shell work, including `Set-Clipboard` for names, in Claude Code's own shell, not with the server's `PowerShell` or `Clipboard`.
  - Coordinates: `loc` and `region` are in physical virtual-desktop pixels. Each Screenshot response gives the scale and origin that convert its image pixels into them. `window.ps1` runs in a DPI-unaware pwsh, so its `-X/-Y/-W/-H` are logical pixels: on screen they are multiplied by the display's scale from `DisplayInventory`.
  - Control:
    - Before the run's first GUI operation, including on a resume, tell the user not to touch the mouse or keyboard until the run ends. Do not wait for a reply.
    - Input calls fail with `USER_CONTROL`, `TAKEOVER_PENDING`, or `PHYSICAL_INPUT_HELD` after physical input, until the user has been idle for the server's idle timeout (`ControlStatus` gives the timeout and the remaining wait): wait out the remaining wait and retry. When the call still fails after two such retries, stop and ask the user.
    - `Scroll` can return `CONTROL_PREEMPTED` after the scroll has taken effect, while `ControlStatus` shows ready. Take a screenshot: when it shows the scroll, continue; otherwise wait and retry as for `USER_CONTROL`.
    - On `CONTROL_UNAVAILABLE` (for example an emergency stop), do not retry: stop and ask the user.
    - Release control with `ControlStatus` and `release=true` at the end of the run and whenever the run stops for the user.
  - Bring OBS to the front with `window.ps1 front -Root <root>`. When it fails (Windows' foreground lock can refuse it right after user input), use `App` in `switch` mode with the instance's window title from `window.ps1 list`, but only while no other `obs64` process runs, since the title can match another OBS such as the user's. While another one runs, stop and ask the user.
  - Tooltips: hover with `Move`, wait about 1–2 s, then take the Screenshot.
  - Take a fresh screenshot before each click in the filter properties and in a Program Output's properties dialog, and again after any obs-websocket change while the filter properties are open: the dialog re-lays out when a setting changes (notably on 31.1), and an obs-websocket change also scrolls the filter properties back to the top, so earlier coordinates can hit another control.
  - Widen the dock's Status column (Split / Pause / Unpause / Add chapter / Save) and last column (Reset) before clicking a row's buttons: at the default widths clicks miss them.
  - Avoid typing: typed text passes through the IME and can be altered, and the file dialog's folder field rejects typing. Set names, numeric values, and filter settings that hold a path (such as the Save Path) through obs-websocket, and other paths in the config files under `<root>/config/obs-studio/` while OBS is closed. An obs-websocket change to a filter's settings applies at once, like Apply, together with any unapplied edit in its open properties: in a step that must stay unapplied until Apply (R15), change the value in the properties instead (for the resolution, pick a dropdown entry such as "Half of source (50%)") and send no obs-websocket settings change to that filter until the step's Apply. The exceptions are the dock's rename dialog for Program Outputs, where `cases.md` M11 and M12 paste the name from the clipboard, OBS's profile rename dialog, where M09 and M14 do the same, and the name dialog of Scene Collection → Duplicate, where M15 does the same.
- obs-websocket: allowed for any other change or observation it supports (for example main streaming / recording / replay buffer / virtual camera, scene switching, Studio Mode, source and filter settings, `GetSourceActive`, `GetHotkeyList`). `fixture.py` enables its server on the port given with `--ws-port`, with a password it generates on each run: use a port other than 4455, which the user's own OBS may hold. Pass `--config <root>/config/obs-studio` to every `obsws.py` call: it reads the port and the password from there.
  - In Studio Mode, set the Preview scene only after the transition to the Program scene has ended: the transition ends by swapping the old Program into the Preview. `obsws.py studio` does both in this order and waits for the transition.
  - On 30.1.2, `TriggerHotkeyByName` on one half of a hotkey pair (Enable / Disable, Pause / Unpause) desyncs the pair: press the key or use the dock instead.
  - The per-output enabled states (the dock checkboxes, also toggled by hotkeys) are runtime state: writing them into the filter settings through obs-websocket has no effect. Change them with the dock or hotkeys (key presses, or `TriggerHotkeyByName` within the 30.1.2 limit above).
- Local receivers: ffmpeg listening for RTMP (`-listen 1` accepts one connection and exits when it ends; restart it for each connection) and SRT, run with `receiver.ps1`. For a `tcp://` URL, `receiver.ps1` runs the stall listener of `cases.md` R15: it accepts one connection and never answers, so an RTMP slot pointed at its port waits in the handshake until the listener is stopped.
  - Stalled receiver (#205): a slot that should stream stays "Reconnecting" with a Bit Rate of 0 kb/s while its output keeps logging `Connection to … failed`, and the ffmpeg of the receiver that took its previous connection keeps running with its file no longer growing. An `obs-ffmpeg-mux` that OBS started during that connection (for a recording or a replay buffer save) inherits the RTMP connection and keeps it open after the slot stops, so the receiver neither exits nor accepts the next connection: this is OBS's behavior, not a plugin defect. A slot that shows "Live" at 0 kb/s is not a stall: judge it by the case.
  - On a stall, stop that receiver with `receiver.ps1 stop`, which kills ffmpeg, and start it again with a new `-Out` file. Do not fail the case for the stall: record it with the case ID under "Environment" in "Observations". The case fails when the slot is not "Live" with the new file growing within 20 s of the receiver's restart. After the recovery, judge the case's own items as usual. Where a case says when to start a receiver (M13's Edge, R15's restart while reconnecting), follow the case.
- Output checks: ffprobe / ffmpeg for resolution, frame rate, duration, streams, chapters, pixel colors of a frame, and audio level and frequency (`probe.py` covers these).
- Logs: the newest file in `<root>/config/obs-studio/logs/`. Plugin lines start with `[osi-branch-output]`; shutdown writes `Number of memory leaks: N`. Crash dumps go to `<root>/config/obs-studio/crashes/`.

## Step 1 — Prepare

1. Set `{YYYYMMDD-HHmmss}` and create `<work>`. When `%APPDATA%\obs-studio` exists, back it up to `<work>/appdata-obs-studio/`, leaving out the browser cache `plugin_config/obs-browser/`.
2. For each target version, pick the release (newest non-prerelease 33.0.x, newest non-prerelease 32.2.x, newest non-prerelease 31.1.x, 30.1.2) and download its Windows x64 zip into `<work>`, not the installer or the PDBs: `OBS-Studio-{version}-Windows-x64.zip`, or `OBS-Studio-{version}.zip` on 30.1.2. When the release lists a SHA-256 digest for the asset, verify the download against it. Extract it to `<work>/obs-{version}/`.
3. Obtain the build under test and deploy to each instance the package for its version, where that version loads it:
   - 33.0 and later: copy the package's `osi-branch-output/` folder to `<root>/plugins/osi-branch-output/`. Put nothing in the legacy plugin folders `<root>/obs-plugins/` and `<root>/data/obs-plugins/`, or in the bundled-module folder `<root>/core/`.
   - 30.1–32.x: put `osi-branch-output.dll`, and its `.pdb` when the package has one, in `<root>/obs-plugins/64bit/`, and the `data/obs-plugins/osi-branch-output/` folder in `<root>/data/obs-plugins/`. Put nothing in `<root>/plugins/`.
   - The deployed DLLs must be identical: record their SHA-256, and when they differ, stop and report to the user.
4. Launch each instance once. Read `{plugin-version}` from `[osi-branch-output] Plugin loaded successfully (version {plugin-version})`. If the plugin does not load, or the version is not that of the build under test, stop and report to the user.
5. Create the report at `.claude/tmp/regression-report/{plugin-version}-{YYYYMMDD-HHmmss}/report.md` from the template `.claude/skills/regression/templates/report.md` (read it to learn the report skeleton), filling in the work folder, the build, and the OBS downloads. Keep evidence files (ffprobe output, log excerpts) in the same folder. Write the report in the language the user converses in.
6. Build the fixture described in `cases.md` on each instance: generate the media once with `media.py <work>/media`, then, with the instance closed, run `fixture.py --config <root>/config/obs-studio --media <work>/media --rec <root>/work --obs-version {version} --ws-port <port>` (the obs-websocket port under Tools).

## Step 2 — Run the cases

- Run 33.0 first, then 32.2, then 31.1, then 30.1.2, each with the selected cases in its scope, in the order they appear in `cases.md`. On 31.1, run only the cases and items that `cases.md` marks for 31.1. Mark cells out of scope or not selected N/A.
- Write each result into the report as soon as its case finishes.
- Result values: PASS, FAIL, SKIP (a prerequisite is missing on this machine; give the reason), BLOCKED (an earlier failure prevents the case; name it), N/A.
- When a missing prerequisite rules out only some items of a case, judge the case on the remaining items, and list the skipped items in the Notes column and under "Not covered".
- A case passes only when every Pass and Edge item holds, no new `[osi-branch-output]` line reports an unexpected failure, and OBS did not crash or hang. Lines caused by a failure the case provokes on purpose (a stopped receiver, a missing source file, an SRT listener without a caller) are expected.
- On a failure:
  - Record the operation, the expected and actual results, and the evidence.
  - Retry the failing operation once and record whether it reproduced.
  - Search the GitHub issues (`gh issue list --state all --json number,title,state,stateReason,labels --search ...`) for a matching report and link it, or mark the failure as new. Judge an issue closed as `DUPLICATE` by the issue it duplicates. A FAIL that matches an open issue or a closed issue labeled `wontfix` is a known-issue FAIL; count it apart from new FAILs. A FAIL that matches only closed issues without that label is a regression of a fixed issue, whatever the close reason (`COMPLETED` or `NOT_PLANNED`): count it as new and write `new (regression of #N)` as its related issue.
  - Continue with the next case. After a crash, copy the crash dump to the report folder, relaunch OBS, and continue.
- Search the issues the same way for each plugin behavior noted under Observations. One that matches an open issue or a closed issue labeled `wontfix` goes under "Plugin, known issues" with the issue number; any other goes under "Plugin, no issue", with `regression of #N` when it matches a closed issue without that label.
- Stop and ask the user when the environment blocks most of the remaining cases (a download fails, OBS does not start, the receivers cannot run, the fixture cannot be built).

## Step 3 — Clean up

Skip this step when the run stopped before every selected case finished, so that it can be resumed.

1. Quit OBS and the receivers.
2. Copy each instance's `<root>/config/obs-studio/logs/` to the report folder.
3. Delete `<work>`.

## Step 4 — Report

Tell the user:

- The report path.
- The OBS versions tested.
- For each version, the counts of PASS / FAIL / SKIP / BLOCKED, with FAIL split into new and known-issue FAILs.
- Each failure in one line: case ID, version, whether it reproduced, and the related issue (`#N`, `new`, or `new (regression of #N)`).
- What this machine could not cover (skipped cases and the missing prerequisites).
