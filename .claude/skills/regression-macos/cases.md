# Regression cases (macOS)

Scope `all` runs on 33.0 and 30.1.2; scope `latest` runs on 33.0 only. An item marked scope `latest` in a case of scope `all` runs on 33.0 only. Issue numbers name the bug an item guards against. "Within 5 s" limits are pass criteria; a longer wait is a failure. The dock refreshes statuses every 2 s; judge a status after the next refresh.

## Fixture

Build it on each instance.

- Media in `<work>/media/`, generated with ffmpeg once for all versions:
  - `quad.png`: 1280x720, four solid-color quadrants in distinct colors. `quad-small.png`: the same at 640x360.
  - `quad-1k.mp4`: `quad.png` as 30 fps video with a 1 kHz sine tone, 10 s.
  - `tone440.wav`: 440 Hz sine, 10 s.
- Profiles `BORegression` and `BORegression2`: Simple output mode, x264, base and output resolution 1280x720 at 30 fps, recording path `<root>/work/obs-rec`, replay buffer enabled, streaming service Custom pointing at a local RTMP receiver.
- Scene collection `BORegression`:
  - Scene `Main`: media source `Media` (`quad-1k.mp4`, loop, filling the canvas), image source `Quad` (`quad.png`), media source `Tone440` (`tone440.wav`, loop), text source `Name` (`text_ft2_source_v2`).
  - Scene `Other`: one color source.
- Scene collection `BORegression2`: one scene with one source that has a Branch Output filter.

Defaults unless a case says otherwise: one Branch Output filter on `Media` with x264, Save Path `<root>/work/bo-rec`, dock Interlock "Always ON", every dock checkbox on, and `Main` in Program. Remove filters left by earlier cases when they would affect the result.

Press the properties' Apply once after adding a filter in the GUI in any case (for example the filter on the scene `Main` in R09): a newly added filter, and a filter loaded with every output type off, starts no output until then, even when obs-websocket sets its settings and enables it. Settings changed through obs-websocket after that take effect. A filter that obs-websocket `CreateSourceFilter` creates with an output type on in its `filterSettings` starts its outputs without Apply (R19).

The hardware encoder in R01 and R08 is Apple VT H264 Hardware Encoder.

On 30.1.2, never stop a recording that goes through ffmpeg-mux while another one that started later is still running, OBS's own recording included (every recording format of 30.1.2 uses ffmpeg-mux; a replay buffer spawns a muxer only for the duration of a save). 30.1.2 sets no `FD_CLOEXEC` on the muxer pipes, so each later `obs-ffmpeg-mux` process inherits the input pipes of the earlier ones, and stopping the earlier recording waits until the later muxers exit; the plugin's synchronous stop and its interlock turn that wait into a permanent deadlock.

- R11: turn the filter's recording off in the dock before stopping OBS's recording. SKIP the check that the filter's recording stops with OBS's recording, judge R11 on its remaining items, and list the skipped check in the Notes column and under "Not covered".
- Where filters and Program Outputs run together, run one of their recordings at a time. To switch, uncheck the running recording's row in the dock first, then check the other's. A row's check state is saved with the settings and kept across restarts, and an unchecked row's output type keeps its hotkeys registered.
- When a stop hangs anyway, `lsof -p` on the `obs-ffmpeg-mux` processes shows the inherited PIPE fds; killing the later-started muxers releases the hang.

Stopping a reconnecting RTMP slot while libobs is inside a connect attempt (between `Connecting to RTMP URL` and the attempt's result) freezes OBS on macOS (#238). When OBS stops responding right after such a stop (R02 Edge, R15's restart while reconnecting, M11's removal while reconnecting, M13's Edge), take a `sample` of the process, record FAIL with #238, kill OBS, and continue.

Outside those items, stop no slot while libobs reconnects it, that is, from the first `Reconnecting in` line of a slot that lost its receiver while "Live" until the slot is "Live" again. Keep a slot's receiver listening until the slot's row shows "Inactive" or leaves the dock, which must happen within 5 s of the operation that stops the slot: a receiver stopped first puts the slot into reconnection, and the stop that a settings change, a key, or a dock checkbox then requests is deferred onto a connect attempt. When the row does neither, the case fails: quit OBS with the receiver still listening, stop the receiver after OBS has exited, and launch OBS again to continue. A slot in its first connection, which the plugin restarts after each failure, also shows "Reconnecting" but logs no `Reconnecting in` line: this rule does not cover it, and R15's "Output type turned off while a slot connects" says how to end its attempt.

## R01 Startup and new filter — all

Do: delete `recently.json` from `<config>/plugin_config/osi-branch-output/` if it exists, set the profile's streaming encoder to the hardware encoder, add a Branch Output filter to `Media`, turn Stream Recording on, and Apply. Afterwards set the profile encoder back to x264, switch the filter to x264 in its properties, and Apply (a new filter copies the last applied filter's settings from `recently.json`). Then record Matroska with it (Hybrid MP4 bypasses ffmpeg-mux, where #208 failed).

Pass:

- The Docks menu has "Branch Output Status", and it lists the new filter's rows.
- The new filter's Video Encoder is the profile's hardware encoder, and the recording it writes plays. With no hardware encoder on the machine, use x264, leave out the switch to x264 with its pass item, and note both.
- After the switch to x264 (#208): the properties show the x264 preset `veryfast`, the log has the x264 encoder's `preset: veryfast` and no `Invalid preset` line, and the Matroska recording plays.

## R02 Streaming — all

Do: turn Streaming on with Stream Count 2, each slot pointing at its own local RTMP receiver, and Apply.

Pass:

- Both receivers get video and the 1 kHz tone; the dock shows both slots "Live" with growing Sent Size and Bitrate.
- Unchecking slot 2 in the dock stops only slot 2; checking it again resumes it.
- Stopping receiver 1 turns slot 1 to "Reconnecting"; restarting the receiver brings it back to "Live" with data arriving.

Edge:

- Disabling the filter (eye icon) while slot 1 is "Reconnecting": OBS stays responsive, slot 2 stops at once, and slot 1's `(0): Stopping streaming output succeeded` line comes within 4 s of the later of slot 2's `(1): Stopping streaming output succeeded` line and slot 1's last `Reconnecting in` line before its stop. The plugin's first tick after the disable stops slot 2 and only marks slot 1 for stopping, and a later tick (one per second) stops slot 1 once 2 s have passed since libobs' last reconnect signal, which comes with the `Reconnecting in` line (#214). Every row is "Inactive" at the next dock refresh after that.
- Slot 1 set to an SRT listener URL (`srt://127.0.0.1:{port}?mode=listener`) with no caller: enabling and then disabling the filter turns the rows "Inactive" within 5 s, and OBS does not freeze. Enabling it again and connecting an ffmpeg SRT caller delivers data without a crash.

## R03 Recording — all

Do: Streaming off, Stream Recording on, a file name format containing `%1` and `%2`. Record Matroska, then Hybrid MP4 (not on 30.1.2), then Hybrid MOV (32.2 and later). Then turn "Use profile's recording path" on and record once more.

Pass:

- Each file's name expands `%1` to the source name and `%2` to the filter name.
- ffprobe: 1280x720 video, one audio stream carrying the 1 kHz tone, duration within 1.5 s of the time between the recording's start and stop log lines. Note the shortfall in the Notes column: Branch Output drops the frames the encoder still holds at the stop (#232), about 1.0–1.3 s with x264 at 30 fps.
- Hybrid MOV: the file ends in `.mov`, and ffprobe shows the major brand `qt  `.
- With "Use profile's recording path", the file is written to the profile's recording path instead of the Save Path.

Edge:

- 30.1.2: the properties list Hybrid MOV and Hybrid MP4 grayed out and unselectable. Set `rec_format` to `hybrid_mov` through obs-websocket: no recording starts, the log has `Recording format 'hybrid_mov' requires output type 'mov_output', which this OBS does not provide` (repeated each second while the setting stays), and opening and closing the properties leaves `rec_format` at `hybrid_mov`. Do the same with `hybrid_mp4` (`mp4_output`).
- 32.2 and later, Hybrid MOV with the filter's `audio_encoder` set to `ffmpeg_opus`: no recording starts, and the log has `Recording format 'hybrid_mov' does not support codec 'opus'`. With `ffmpeg_pcm_s16le` it records, and the file's audio carries the 1 kHz tone. Hybrid MP4 with `ffmpeg_opus` still records. Restore the AAC encoder afterwards.

## R04 Recording control — all

Do: record Matroska with "Generate File Name without Space" on and a file name format containing spaces. First use "Split by Size" with a small size (for example 2 MB). Then use "Only split manually" and operate the dock: the row's Split / Pause / Unpause buttons and the Split All / Pause All / Unpause All buttons. On Hybrid MP4 (not 30.1.2) and Hybrid MOV (32.2 and later), also split once and add a chapter from the dock.

Pass:

- Split by size produces several consecutive playable files, and no file name contains a space.
- Each manual split starts a new file.
- Pause shows "Paused" and Unpause returns to "Recording"; the file's duration excludes the paused time.
- Hybrid MP4 and Hybrid MOV: the file after the split keeps the format's extension (`.mp4` / `.mov`), and the chapter appears in `ffprobe -show_chapters`.

Edge: split within the first second after the recording starts. No empty file results, and the first file's audio decodes (#191).

## R05 Replay buffer — all

Do: on two filters, turn Replay Buffer on with Maximum Replay Time 10 s and "Show estimated memory usage" on, and set the video encoder's keyframe interval to 1 s. Wait more than 10 s, save with one row's Save button, then with "Save All Replay Buffers".

Pass:

- The dock shows "Buffering", and the properties show an estimated memory usage in MB.
- Each save writes one file per saved filter, about 10 s long and at most 11 s (a save keeps whole keyframe intervals, so it can exceed the maximum by one interval), with video and audio, and logs `Replay buffer saved`.
- The saved file names expand `%1` and `%2` as in R03.

Edge, scope `latest`: with OBS closed, set `RecFormat2=hybrid_mov` under `[SimpleOutput]` in the profile's `basic.ini`, and delete `recently.json` (R01). Add a new filter, turn Replay Buffer on, and Apply: the properties show Hybrid MOV as the recording format and MOV as the replay buffer format, and a save writes a `.mov` file with video and audio. Restore `RecFormat2` the same way afterwards.

## R06 Audio sources — latest

Do: record about 10 s with each audio setting: Custom Audio Source off (filter audio); custom source `Tone440`; Master Audio track 1; No Audio; Multitrack Audio with track 1 = `Tone440`, track 2 = filter audio, and one track Disabled.

Pass (check the audio stream count and each stream's dominant frequency):

- Filter audio: 1 kHz only. `Tone440`: 440 Hz only. Master Audio: both tones. No Audio: one silent audio stream.
- Multitrack: one audio stream per enabled track with the expected tone; the disabled track has no stream.

## R07 Video output — all

Do: record about 5 s with each setting: Resolution "Half of source (50%)"; Custom 640x360 with Frame Rate Divider 1/2; Relative crop keeping only the top-left quadrant; Absolute crop selecting the bottom-right quadrant. With the properties open, turn "Preview Cropping Rect" on, then close the properties.

Pass:

- Output sizes: 640x360 each. The divider case runs at half the canvas frame rate (15 fps).
- Each crop output is filled with the color of the selected quadrant.
- The crop rectangle is drawn over the source while the preview option is on and the properties are open, and disappears when they close.

## R08 Filter input mode — all

Do: set Video Source to "Filter Input (Experimental)" on the filter on `Media`. Add a Color Correction filter that visibly changes the colors, first above Branch Output, then below it, and record each order with x264. Then move it above Branch Output again and record once with the hardware encoder. Then add a Branch Output filter in Filter Input mode directly to `Quad` with no other filter on it, and record.

Pass:

- The x264 recordings show the effect when the Color Correction filter is above Branch Output, and not when it is below.
- Every recording has correct 1280x720 content, and the hardware encoder's recording also shows the effect. With no hardware encoder on the machine, note it.
- `Quad`: the output shows the image, not black, and the OBS preview still shows `Quad` (#170).
- No "Branch Output Proxy" source appears in the Sources list or in any source picker.

## R09 Blanking and mute — all

Do: turn on "Blank output when source is not in Program" and "Mute audio while blanked", with Multitrack Audio track 1 = Master Audio and track 2 = filter audio. Record while switching Program from `Main` to `Other` and back. Then, with `Other` in Program, disable and re-enable the filter.

Pass:

- While `Other` is in Program: frames are black, every audio track is silent, and the dock status ends with "(Blank+Mute)". Back on `Main`: the picture and the tones return.
- Enabling the filter while `Other` is in Program blanks from the first frame.
- Studio Mode, with `Main` only in Preview and `Other` in Program: the output is blanked. Transitioning `Main` to Program ends the blanking.
- Studio Mode, with a blanking Branch Output filter on the scene `Main` itself: not blanked while `Main` is in Program, blanked while `Main` is only in Preview. Judge this filter by video: its filter audio is always silent, because a scene passes no audio filter.

The `BranchOutputFilter destroyed` line each Studio Mode transition logs (the filter on Studio Mode's discarded scene copy) is not a failure.

## R10 Interlock modes — latest

Do: with the filter's streaming slot pointing at a local RTMP receiver (an SRT listener adds up to 5 s to each stop) and recording on, set each dock Interlock value in turn (Always ON, Streaming, Recording, Streaming or Recording, Replay Buffer, Virtual Cam as described below, Always OFF), and start and stop the matching OBS outputs.

Pass:

- The filter's outputs run exactly while the interlock condition holds (Always ON: always; Always OFF: never), starting and stopping within 5 s.
- An unchecked dock checkbox keeps its output off even while the condition holds.

Virtual Cam: the virtual camera is a system extension that runs only from `/Applications/OBS.app`. Test the Virtual Cam value on 33.0 when both conditions below hold; otherwise SKIP it, give the unmet condition as the reason, and do not start the virtual camera.

- `/Applications/OBS.app` is the same release as the 33.0 under test.
- `systemextensionsctl list` shows `com.obsproject.obs-studio.mac-camera-extension` of that release as `[activated enabled]`.

For this value only, launch `CFFIXED_USER_HOME=<root>/home /Applications/OBS.app/Contents/MacOS/OBS --disable-updater` with the 33.0 instance's `<root>`, run the launch checks of the ground rules, and confirm with `lsof` that `osi-branch-output` loads from `<config>/plugins/`. Never change files inside `/Applications/OBS.app`.

When the virtual camera still fails to start, SKIP the value with the failure as the reason: an extension whose version just changed works only after the machine reboots.

## R11 Individual interlock — all

Do: set Interlock to "Individual", with streaming, recording, and replay buffer on in the filter. Start and stop OBS streaming, recording, and replay buffer one at a time.

Pass:

- Each Branch Output type runs exactly while its OBS counterpart runs (streaming, recording, replay buffer), independently of the others.
- The dock checkboxes turn single outputs off and back on while their counterpart runs.

Edge: with only OBS recording running, change a filter setting and Apply. Only the recording restarts: no Branch Output stream goes live, no extra recording file of about 1 s appears, and no replay buffer starts (#189).

## R15 Apply semantics — all

Do and Pass:

- Change the resolution in the properties without pressing Apply: the running outputs continue and the dock does not change. Press Apply: the outputs restart once with the new resolution (a single `Settings change detected, Attempting restart` line).
- While streaming runs, turn the Replay Buffer group on without Apply: no replay buffer starts. Apply: the outputs restart once, the replay buffer shows "Buffering" afterwards, and OBS stays responsive (#184).

Edge. These items check no unapplied state: apply each change with Apply or through obs-websocket.

- Restart while reconnecting (#201): run Streaming with Stream Count 2 as in R02, and Stream Recording. From one command, stop receiver 1 and then change the resolution through obs-websocket within 2 s of a `Reconnecting in` line whose wait is 5 s or longer, reacting only to log lines written after the command started (for example a helper under `<work>/scripts/` that notes the log size, stops receiver 1, follows the new lines, and then runs `obsws.py filter-set`): a restart tick that overlaps libobs' connect attempt can freeze OBS for good (#238, handled as the #238 paragraph above says). Such lines appear only late in an episode; when `Attempting reactivate the streaming output` appears before one, let the command end without sending, restart receiver 1, wait for slot 1 to go "Live", and redo the step. Then restart receiver 1. The output restart also ends slot 2's connection, which ends receiver 2's ffmpeg: once it has exited after the `Settings change detected` line, start it again with a new output file, and wait for slot 2 to go "Live" again (connection attempts refused before then are expected).
  - OBS stays responsive, and slot 2 and the recording keep running until the restart: the log shows neither stop before the `Settings change detected` line, and the recording file from before the restart plays to its end.
  - The change logs a single `Settings change detected, Attempting restart` line. The restart stops and starts every output at once, and the recording and slot 2's connection after it (the new file of receiver 2) have the new resolution.
  - Restarting receiver 1 brings slot 1 back to "Live".
  - Do not judge by how long the restart waits: it depends on how fast a connection to the closed port fails.
- Output type turned on while the filter is disabled (#181): turn Replay Buffer off and apply. Disable the filter with the eye icon, turn Replay Buffer on, and apply: the Replay Buffer row appears within 5 s, showing "Inactive". Enable the filter afterwards.
- Output type turned off while a slot connects (#181), scope `latest`: with the recording running, point slot 1 at the stall listener (SKILL.md's "Local receivers") with the server `rtmp://127.0.0.1:{port}/live`, where {port} is the listener's port, not with its `tcp://` URL. Slot 1 enters its initial connection, which libobs gives up after about 30 s. While slot 1 connects and the recording runs, turn Stream Recording off and apply it. After the checks, stop the stall listener.
  - Until the recording stops, the Recording row stays in the dock, and the recording's 6 hotkeys (R14's recording group, named `SplitRecordingFile.{uuid}` and so on) stay in `GetHotkeyList`.
  - Within 5 s of stopping the stall listener, the recording stops, and both its row and its hotkeys go.
  - End the connection attempt only by stopping the stall listener: any operation that stops a connecting slot (disabling the filter, quitting OBS, switching scene collections) freezes OBS for good (#238).
  - Check the row and the hotkeys before the deferred restart's `Settings change detected` line. When libobs gives up first and that restart stops the recording, redo the item instead of failing it.
  - Afterwards point slot 1 back at receiver 1 and turn Stream Recording on.

## R16 Source availability — latest

Do and Pass, with a filter on `Quad` and recording on:

- Point `Quad` at `quad-small.png`: the output restarts at 640x360. With "Don't reset output when source resolution changes" on, it does not restart.
- With "Suspend recording when source is not available" on and recording only: renaming `quad.png` away shows "Paused"; restoring it returns to "Recording". With streaming also on: renaming away shows "Pending" for the recording, and restoring it restarts the recording.
- While the recording is "Pending", turn off every output type and Apply: the rows become "Inactive", and `Settings change detected` does not repeat every second (#194).
- Delete `Quad` from the scene: its outputs stop. Undo: the source returns and its outputs run again.

## Program Output

A Program Output is a Branch Output whose input is OBS's program output instead of a source. It belongs to a profile and is saved in `branchOutputPrograms.json` in the profile's folder, `<config>/basic/profiles/{profile}/`.

- Add one with the "+" button at the left end of the dock's bottom button row, choosing "Program" in its menu. It creates `Program {N}`, with the smallest number that no Program Output of the profile uses, and opens its properties in OBS's standard properties dialog. Its dock rows show the name in the Filter column and `Program` in the Source column; clicking the Source cell opens the dialog.
- Change its settings through obs-websocket `SetInputSettings` with `inputUuid` set to its `uuid` in `outputs` of `branchOutputPrograms.json`, read from the file each time. The change applies at once, like the dialog's OK, with no Apply. A Program Output is a private source: obs-websocket finds it by UUID, not by name. Type no text or numbers into the dialog, for the reason in SKILL.md's "Avoid typing".
- Use the dialog only in the steps a case marks "in the dialog", where the case checks the dialog itself. There too, operate only lists, checkboxes, and buttons.
- Change no setting through obs-websocket while a Program Output's dialog is open: the dialog's Cancel restores and reapplies the settings it opened with.
- Keep the default name, except for the renames in M11 and M12.
- Close with Cancel a dialog opened only to look.
- Before the first case of this section in the run (normally M01), reduce the program picture to the four quadrants of `quad.png`, because state left by earlier cases skews the color checks:
  - Delete every filter the earlier cases left on the sources and scenes of `BORegression`, of any kind (Branch Output, Color Correction, and so on).
  - Point `Quad` back at `quad.png`.
  - Hide `Name` (obs-websocket `SetSceneItemEnabled`).
  - Quit OBS and launch it again, without judging the shutdown log: M11's quit judges the leaks of this section's session only.
- Defaults for the cases of this section, unless a case says otherwise: no filter in `BORegression` other than those the case adds; one Program Output, `Program 1` from M01, with x264, Stream Recording on, and Resolution at its default "Output (Stretch to fit)"; dock Interlock "Always ON", every dock checkbox on, `Main` in Program, and Studio Mode off.
- Keep a Program Output's recordings and replay buffer saves in its default folder, the profile's recording path, where OBS's own recordings also go, and tell the files apart by name. The default file name format is `%1 %2 {the profile's format}`, where `%1` expands to `Program` and `%2` to the Program Output's name.
- The cases after M01 use M01's Program Output. When it is missing (for example on a resume in a rebuilt work folder), first create it as M01's Do does up to turning Stream Recording on, with x264.
- To remove a Program Output (to redo a case, or to resume cases before M01 on the same version), choose "Remove" in the menu that right-clicking one of its dock rows opens (with the full-screen tools, as in M11), and answer Yes. Its rows leave the dock at once, and `Removed Program Output '{name}'` is logged once its outputs have stopped. While OBS is closed, delete its element from `outputs` in `branchOutputPrograms.json` instead. To delete the whole file, also delete `branchOutputPrograms.json.bak` and any `branchOutputPrograms.json.tmp`: the plugin loads the `.bak` when it cannot read the file. The cases before M01 assume that the profile has no Program Output.

The 30.1.2 ffmpeg-mux rule above applies to Program Output recordings too. In this section's cases, keep the Program Output's recording the only one running, except for OBS's recording in M13, run in the order M13 gives.

### M01 Add and configure — all

Do: delete `recently.json` as in R01, and set the profile's streaming encoder to the hardware encoder of R01. Choose "+" → "Program" in the dock, check the items of the dialog it opens (turn Custom Audio Source on to see the audio source list, and off again), turn Stream Recording on in the dialog, and close it with OK without pressing the dialog's Apply. Record about 10 s. Then set the profile encoder back to x264, set the Program Output's `video_encoder` to x264, and record again. While it records, turn Streaming on with Stream Count 1, its slot pointing at a local RTMP receiver, and Replay Buffer on; wait for "Live" and "Buffering", and after about 10 s save once with the replay buffer row's Save button.

Pass:

- The dock lists `Program 1`'s rows, with `Program 1` in the Filter column and `Program` in the Source column.
- The recording starts within 5 s of the OK, and the dock's recording row shows "Recording" (unlike a filter, without the dialog's Apply).
- The dialog has no "Video Source" list, no "Blank output when source is not in Program" or "Mute audio while blanked", no "Suspend recording when source is not available" in Stream Recording, and no "Filter Audio" among the audio sources. Resolution defaults to "Output (Stretch to fit)".
- The new Program Output's Video Encoder is the profile's hardware encoder. Without a hardware encoder, use x264 and note it, as in R01.
- The recording files play, are 1280x720, and show the four quadrants of `quad.png` in the program's layout. Each has one audio stream carrying both the 1 kHz and the 440 Hz tone (the default audio is master track 1).
- The receiver's stream and the saved replay buffer file are 1280x720, show the four quadrants of `quad.png`, and carry both the 1 kHz and the 440 Hz tone.
- The file names expand `%1` to `Program` and `%2` to `Program 1`.
- `branchOutputPrograms.json` in the profile's folder lists `Program 1`.
- OBS's source add menu (the "+" below the Sources list) has no "Branch Output Program" or "Branch Output Program Proxy", and no source derived from the Program Output appears in the Sources list or in any source picker (as R08 checks for "Branch Output Proxy").

Afterwards turn Streaming and Replay Buffer off in one `SetInputSettings` request, keeping Stream Recording on, and stop the receiver once the restart this causes has removed the Streaming row from the dock.

### M02 Apply semantics — all

Do and Pass, with `Program 1` recording, every step in the dialog except the values an item sets through obs-websocket. Count restarts by the `Settings change detected, Attempting restart` lines.

- Open the dialog and press Cancel without a change: it closes without OBS's unsaved-changes prompt ("There are unsaved changes. Do you want to keep them?"), and no restart.
- Set Resolution to "Half of canvas (50%)" and press Cancel: no restart, and on reopening Resolution is "Output (Stretch to fit)".
- Set Resolution to "Half of canvas (50%)" and press the dialog's Apply: one restart with the dialog still open, and the recording is 640x360. Then press OK: no restart.
- Open the dialog and press OK without a change: no restart (unlike a filter's Apply without a change, #178).
- Open the dialog, set Resolution back to "Output (Stretch to fit)", press the dialog's Apply (one restart), and then Cancel: one more restart, back to 640x360, the settings the dialog opened with. On reopening Resolution is "Half of canvas (50%)". Finally set "Output (Stretch to fit)" and press OK: one restart, back to 1280x720.
- Turn Replay Buffer on without applying: no replay buffer starts. Press OK: one restart, then "Buffering". Afterwards turn Replay Buffer off through obs-websocket.
- Crop preview: with the dialog closed, set through obs-websocket a Relative crop keeping only the top-left quadrant (the values in M13's crop list), and also the Absolute crop values selecting the bottom-right quadrant, keeping `crop_type` Relative: the output is 1280x720 (OBS's output resolution, the cropped quadrant stretched to fit) and filled with the top-left quadrant's color. With the recording running, open the dialog from the Source cell, turn "Preview Cropping Rect" on, and check the preview. Switch Cropping to "Absolute (Region)", check the preview, wait about 5 s, and close the dialog with OK.
  - Until the OK, the output stays on the top-left quadrant and does not restart. The dialog's preview shows the whole uncropped program with a rectangle drawn over it, around the top-left quadrant once "Preview Cropping Rect" is on and around the bottom-right quadrant once "Absolute (Region)" is selected. OBS's main preview shows no rectangle.
  - The OK causes one restart, and the output is then filled with the bottom-right quadrant's color.
  - Reopen the dialog, turn only "Preview Cropping Rect" on, and close it with OK: on reopening, "Preview Cropping Rect" is off and the preview shows no rectangle, and this OK causes no restart.
  - Afterwards set `crop_type` back to no crop through obs-websocket.

### M04 Program output, transitions, and Studio Mode — all

Do: `Program 1` records only. Through obs-websocket, set the transition to Fade with a duration of 2000 ms. While recording, switch Program from `Main` to `Other` and back to `Main`. Then turn Studio Mode on with `Main` in Program and `Other` in Preview, wait 3 s, open the dialog from the Source cell, check its preview, close it with Cancel, and transition `Other` to Program. Finally turn Studio Mode off, set the transition duration back to 300 ms, and put `Main` back in Program.

Pass:

- While `Main` is in Program the output shows the four quadrants, and while `Other` is in Program the solid color of `Other`. Frames during each 2 s fade blend the two (neither pure color).
- Studio Mode: while `Other` is only in Preview the output shows `Main`; after the transition it shows `Other`.
- The dialog's preview opened in Studio Mode shows the Program (`Main`).
- No dock status ends with "(Blank)" or "(Blank+Mute)".

### M11 Context menu, rename, and removal — all

Do and Pass, with `Program 1` recording. Rename and remove Program Outputs only through the dock's menus: obs-websocket `SetInputName` and `RemoveInput` bypass the code under test. Hover over, click, and right-click the dock rows with the full-screen tools, with OBS frontmost: a hover needs the real pointer, and the background `app_*` tools cannot open context menus. To enter an existing Program Output's name in the rename dialog, copy it from that Program Output's own rename dialog (Command+A, Command+C, then Cancel), select the field's text with Command+A, and paste with Command+V: `pbcopy` from the shell does not reach OBS's clipboard. Type `Renamed Output` directly, and check that the field shows exactly that text before Return. Clear the field with Command+A and Delete. Select a dock row by left-clicking its Filter name, and judge a selection with the pointer off the dock's table: under the pointer, a row shows a hover color that can match the selection color.

- The "+" button shows a plus icon, or the text "+" where the theme has none; note which. Its tooltip is "Add Branch Output", and its menu has "Program", "Sources", and "Scenes". "Sources" lists the sources placed in `Main` and `Other` (`Media`, `Name`, `Quad`, `Tone440`, and the color source of `Other`) in name order, ignoring case, and no Program Output; "Scenes" lists `Main` and `Other`.
- "+" → "Sources" → `Media` adds a filter `Branch Output` to `Media`, logs `Added Branch Output filter 'Branch Output' to 'Media'`, opens `Media`'s filters dialog with the filter in it, and adds dock rows with `Branch Output` in the Filter column and `Media` in the Source column. Choosing `Media` again adds `Branch Output 2`. "+" → "Scenes" → `Other` adds a filter whose rows show `Other` in the Source column. Close each filters dialog. The new filters' rows stay "Inactive" (no Apply yet).
- Right-clicking a filter's row opens a menu with only "Open Settings", which opens that source's filters dialog. Close it, then delete the three filters.
- Row hover and selection: turn Replay Buffer on through obs-websocket and wait for "Buffering"; `Program 1` now has a recording row and a replay buffer row. Hover by moving the pointer without clicking, and judge it on a screenshot taken with the pointer there. Take the reference colors from OBS's Sources list (an item under the pointer, and a selected item with the pointer elsewhere) and compare only the fill colors: the list can add a focus border that the band lacks. Judge the colors loosely, since screenshots of different windows can differ slightly: a band passes when it stands out from the plain row background and has the reference's hue (grey for a grey reference, blue for a blue one), whatever its brightness or saturation. Fail a color only on a gross difference: no band, a band no different from the plain row background, or another hue (for example red or green where the reference is blue). Controls with their own look (the checkboxes, the Status cell's buttons, and the Reset button, a reset icon centered in the last column) stay drawn over the band.
  - Hover over the recording row's Filter name, its Status cell, and its Reset button in turn: each time, that row shows one band in the hover color across every column from Filter to Reset, with no gap, border, or rounded corner at their boundaries, and the replay buffer row shows none. On the Reset button, keep the pointer still until its tooltip shows (about 1 s) and judge again: the band stays. With the pointer below the last row, no row shows a band.
  - Select the recording row: only that row shows a band, in the selection color, and the replay buffer row is not selected. It stays selected after about 5 s (after the dock's refresh).
  - Press the Output column header, then press it again to reverse the order: the two rows swap places, and the selection follows the recording row. Press the Filter column header to return to the default order.
  - Select the replay buffer row: the selection moves to it. Left-click the empty area below the last row: no row is selected.
  - Left-clicking a row's own controls leaves the selection unchanged. Select the replay buffer row, then left-click the recording row's Reset button and its Source link (the dialog opens; close it with Cancel). Select the recording row, then turn the replay buffer row's checkbox off and on again: only the replay buffer stops and resumes. Do not left-click the eye icon here: it stops all of `Program 1`'s outputs.
- Right-clicking `Program 1`'s rows opens a menu with "Open Settings", "Rename", and "Remove", on every column of the recording row: the eye icon, the Source link, the Output link, the Status cell, and the Reset button. For each column, select the replay buffer row, right-click, check the menu, close it by clicking the dock's title bar (Escape from computer use does not close it), and check that the selection has moved to the recording row alone. The right-click has no other effect (the eye icon keeps its state, and no Finder window opens). "Open Settings" opens its properties dialog; close it with Cancel. Afterwards turn Replay Buffer off through obs-websocket.
- Rename: add a Program Output with "+" → "Program" and close its dialog with Cancel; it is `Program 2`. Choose "Rename" on its row: the dialog's field holds `Program 2`.
  - Enter `Program 1` and press OK: a warning says that another Program Output uses the name, the rename dialog reopens, and Cancel there leaves the name unchanged.
  - Clear the field and press OK: a warning asks for a name.
  - Enter `Renamed Output`, move the pointer off the dock without a click (for example onto OBS's preview), and press Return instead of clicking OK, both with the full-screen tools: its Filter cells show `Renamed Output`, its element in `branchOutputPrograms.json` has the name `Renamed Output`, and the log has `Renamed Program Output 'Program 2' to 'Renamed Output'`. Press the Filter column header to reverse the order, and move the pointer off the dock again: the two rows swap places, only `Renamed Output`'s row shows a band, in the selection color, and `Program 1`'s row shows none. A hover band that the dialog left behind would move with the reversal onto `Program 1`'s row, apart from the selection. Press the Filter column header again to return to the default order.
- Removal: turn Stream Recording on in `Renamed Output`, and wait for "Recording". Its recording starts after `Program 1`'s, so stopping it first keeps the 30.1.2 ffmpeg-mux rule. Choose "Remove" on its row: the confirmation names `Renamed Output`, and No changes nothing. Choose "Remove" again and answer Yes: its rows leave the dock at once; within 5 s its recording stops and `Removed Program Output 'Renamed Output'` is logged; its file plays; `branchOutputPrograms.json` no longer lists it; and `Program 1` keeps recording to the same file.
- Removal while reconnecting: add a Program Output (`Program 2`), closing its dialog with Cancel, turn its Streaming on with one slot pointing at a local RTMP receiver, and wait for "Live". Stop the receiver, and once the row shows "Reconnecting", remove the Program Output with Yes: OBS stays responsive and does not crash, its rows leave the dock at once, and `Removed Program Output 'Program 2'` is logged within 30 s (the stop waits until 2 s after the last reconnect attempt, #214).
- Removal with the dialog open, in the dialog: add a Program Output (`Program 2`) and close its dialog with Cancel. Open the dialog again from its Source cell, set Resolution to "Half of canvas (50%)" without OK, and remove the Program Output from the dock with Yes: OBS's unsaved-changes prompt appears. Choose "Discard": the dialog closes, and `Removed Program Output 'Program 2'` is logged. On 30.1.2 the prompt comes back once after "Discard" (an OBS 30.1.2 bug, fixed in 30.2); choose "Discard" again.
- Undo, in the dialog: add a Program Output (`Program 2`), set Resolution to "Half of canvas (50%)" in its dialog, and press OK. Set Program to `Other` through obs-websocket, remove the Program Output with Yes, and choose Edit → Undo: Program returns to `Main`, OBS does not crash, and the Program Output returns neither to the dock nor to `branchOutputPrograms.json`. Between the OK and the Undo, do no other GUI operation that OBS can undo (for example adding or deleting a filter). Do not judge by `Null 'source' parameter`: libobs logs it only with `--verbose`.
- Quit OBS: the log ends with `Number of memory leaks: 0` (allowed leaks as in R19). Launch it again: the dock and `branchOutputPrograms.json` have only `Program 1`.

Afterwards make sure that `Main` is in Program and that `Program 1` is the only Program Output, removing any other that a failed step left.

### M13 Direct video path — all

A Program Output encodes OBS's own video as is (the direct path) when that yields the same frames as its own view: no crop, its output resolution equal to OBS's, and, when OBS scales (its output resolution differs from its base resolution), `downscale_filter` empty or equal to OBS's Downscale Filter. Otherwise it renders the program through its own view (the proxy path).

- Each build of `Program 1`'s video input (a start from standby, a restart for a setting change, a restart for a change of OBS's video settings) logs `[osi-branch-output] Program 1: Video path: direct ({width}x{height})` or `... Video path: proxy ({width}x{height})`. Judge the path by the newest such line after each operation.
- A setting change logs one `Settings change detected, Attempting restart` line and one new `Video path` line, and starts a new recording file. Between those two lines, libobs logs `NV12 texture support` or `P010 texture support` for the view before a proxy line, and neither before a direct line.
- Change the settings through obs-websocket `SetInputSettings`:
  - Crop: `crop_type` `relative` with `crop_rel_right` 640, `crop_rel_bottom` 360, and `crop_rel_top` and `crop_rel_left` 0 (the top-left quadrant); `crop_type` `none` to remove it.
  - Resolution: `resolution` `half`, `canvas`, `output`, or `custom` with `custom_width` 1280 and `custom_height` 720 in the same request.
  - Downscale filter: `downscale_filter` `lanczos`, or `bilinear` when OBS's Downscale Filter is Lanczos; an empty string to restore.
  - Frame rate divider: `fps_divider` 2; 1 to restore.
- Change OBS's video settings only in Settings → Video: obs-websocket `SetVideoSettings` resets the video from another thread, which is left to #216.

Do and Pass, starting with `Program 1` recording at its defaults (x264, Stream Recording only, Resolution "Output (Stretch to fit)", no crop) and every OBS output stopped. In steps 1–5, keep each setting about 5 s before the next change.

1. The newest `Video path` line is `direct (1280x720)`. The recording is 1280x720 and shows the four quadrants of `quad.png`.
2. Set the top-left crop: `proxy (1280x720)`, and the output is filled with the top-left quadrant's color. Remove the crop: `direct (1280x720)`.
3. Set Resolution `half`: `proxy (640x360)`, and the recording is 640x360. Then Custom 1280x720: `direct (1280x720)`. Then `output`: `direct (1280x720)`.
4. Set `fps_divider` 2: `direct (1280x720)`, and the recording runs at 15 fps. Set it back to 1.
5. Set `video_encoder` to R01's hardware encoder: `direct (1280x720)`, and the recording plays and shows the four quadrants. Set it back to x264. Without a hardware encoder on the machine, SKIP this step and note it.
6. Disable `Program 1` with the eye icon in its Filter cell. Once its rows are "Inactive", start OBS's streaming (to the profile's local RTMP receiver, writing to a file) and its recording back to back through obs-websocket, and wait 5 s: a recording started even a fraction of a second later waits for the next keyframe of the encoder it shares with the stream and falls short of frames. Enable and disable `Program 1` with its eye icon three times, about 5 s each, ending disabled with every row "Inactive". After 5 s more, stop OBS's recording and streaming. On 30.1.2, keep this order for the ffmpeg-mux rule: OBS's recording starts first and stops after every `Program 1` recording.
   - Each enable logs `direct (1280x720)`, and each of `Program 1`'s recordings plays.
   - OBS's recording plays from start to stop without a break: ffprobe counts at least 99% of (its duration × 30) video frames, no two consecutive frames before its last frame are more than 0.1 s apart, and its audio carries both the 1 kHz and the 440 Hz tone. The receiver's file meets the same criteria. A larger gap before a file's last frame falls at the stop of OBS's outputs, away from the eye icon operations: record it in "Observations" instead of failing the case.
   - The log has no `Output 'simple_stream': Number of dropped frames due to insufficient bandwidth/connection stalls` line.
7. Enable `Program 1` again. While it records, start OBS's recording, and stop it after 10 s. On 30.1.2, keep this order for the ffmpeg-mux rule: OBS's recording, started later, stops first.
   - OBS's recording meets step 6's criteria.
   - `Program 1` does not restart (no new `Video path` or `Settings change detected` line), and its recording continues in the same file.

From the start of OBS's outputs in step 6 until every row is "Inactive" in step 8, the log has no libobs line `Video stopped, number of skipped frames due to encoding lag`. libobs logs it, after skipped frames only, when the last encoder leaves OBS's video: at the end of step 6 and in step 8. When it appears, repeat step 6 with `Program 1` kept disabled throughout. If it appears there too, record it under "OBS" in "Observations" instead of failing the case; otherwise the case fails.

8. Set the dock Interlock to "Always OFF". Once every row is "Inactive", set Settings → Video → Output (Scaled) Resolution to 640x360, note the Downscale Filter, and press OK. Set Interlock back to "Always ON": `direct (640x360)`, and the recording is 640x360.
9. Set `downscale_filter` as listed above: `proxy (640x360)`. Set it back to empty: `direct (640x360)`.
10. Set Resolution `canvas`: `proxy (1280x720)`. Set it back to `output`: `direct (640x360)`.
11. Restore 1280x720 as step 8 does: `direct (1280x720)`.

Edge: OBS's video settings changed while a stream reconnects. Start the receiver again only after the new `Video path` line: until the stop completes, the slot keeps reconnecting even after `OBS video settings changed, Attempting restart`, and a reconnect then would start the encoder on the freed video (#216).

12. Direct path: turn `Program 1`'s Stream Recording off and its Streaming on with one slot pointing at a local RTMP receiver. Keep OBS's outputs and every other Branch Output stopped: OBS refuses a video reset while any encoder runs. Once the slot is "Live" with `direct (1280x720)`, stop the receiver. Once the row shows "Reconnecting", set Settings → Video → Output (Scaled) Resolution to 640x360 and press OK.
    - The video settings can be edited, and OK accepts the change.
    - Within 30 s, `OBS video settings changed, Attempting restart` and then `Video path: direct (640x360)` are logged. OBS stays responsive and does not crash.
    - Started after that line, the receiver gets 640x360 video, and the slot goes "Live".
13. Proxy path: in that state (OBS's output resolution 640x360, the slot "Live"), set the top-left crop: `proxy (640x360)`. Restart the receiver for the new connection. Once the slot is "Live", stop the receiver. Once the row shows "Reconnecting", set Output (Scaled) Resolution back to 1280x720 and press OK.
    - Within 30 s, `OBS video settings changed, Attempting restart` and then `Video path: proxy (1280x720)` are logged. OBS stays responsive and does not crash.
    - Started after that line, the receiver gets 1280x720 video filled with the top-left quadrant's color, and the slot goes "Live".

Afterwards remove the crop, turn `Program 1`'s Streaming off, and turn its Stream Recording on, all in one `SetInputSettings` request, and stop the receiver once the Streaming row has left the dock (the receiver may already have exited). Separate requests would let the crop removal's restart end the connection and with it the `-listen 1` receiver, so that the Streaming change would stop a slot in its first connection. Make sure that OBS's output resolution is 1280x720 and that `Program 1` has its defaults (no crop, `output`, empty `downscale_filter`, divider 1, x264).

Under "Not covered", list: whether a hardware encoder took the GPU texture path (the plugin cannot tell); a video reset during a stream's first connection, a reconnect that succeeds between a reset and the plugin's next check (1 s), and a reset that keeps the video settings (#216).

## Filters and Program Outputs

The cases of this section run filters and Program Outputs together. The rules of the section "Program Output" on handling Program Outputs apply here (changing their settings, the dialog, removal); the defaults below replace its Defaults.

- Before the first case of this section in the run (normally R12), add a Branch Output filter to `Media` in the GUI as the Defaults at the top of this file give, turn Stream Recording on, and Apply.
- Defaults unless a case says otherwise: that filter; M01's `Program 1` with x264, Stream Recording on, and Resolution "Output (Stretch to fit)", recording; dock Interlock "Always ON"; every dock checkbox on; and `Main` in Program.
- The dock's "all" operations and hotkeys (Deactivate All, Activate All, Split All, Save All Replay Buffers, Reset All, and the "all" hotkeys) act on filters and Program Outputs alike.
- Each case leaves the state that the next case uses: clean up only as a case's Afterwards says. R14 relies on R13's assignments, and M15 lists the state it starts from.

On 30.1.2, uncheck the recording row of the filter on `Media` right after it is added and applied, so that only `Program 1` records. In R13 and R14, uncheck `Program 1`'s recording row, then check the filter's; in M12, uncheck the filter's recording row, then check `Program 1`'s. R12, M09, M15, M14, and R19 say which recording runs in their own text.

### R12 Status dock — all

Do: run outputs on three filters (the filter on `Media`, and filters added to `Quad` and to the scene `Main`) and on `Program 1`. Among the filters, at least one records with Automatic File Splitting "Only split manually", and one runs a replay buffer. Through obs-websocket, set `Program 1`'s Automatic File Splitting to "Only split manually" (without a split setting, Split All does nothing) and turn its Replay Buffer on; leave its Streaming off. On 30.1.2, record on `Program 1` only: the filters run streaming and replay buffers only (turn Stream Recording off in each added filter's properties before its Apply), and Split All is judged on `Program 1`.

Pass:

- "Deactivate All" and "Activate All" disable and enable every filter and `Program 1`, and their eye icons follow.
- Disabling `Program 1` with the eye icon in its Filter cell turns its rows "Inactive" within 5 s while the filters keep running. Enabling it resumes its outputs.
- "Split All" splits each recording that has a split setting to a new file, `Program 1`'s included, and "Save All Replay Buffers" saves each running replay buffer, `Program 1`'s included.
- A row's Reset sets only that row's dropped frames back to 0, on a filter's row and on a `Program 1` row, also after one filter that this case added is deleted and another added (keep the filter on `Media`). "Reset All" does so on every row (#182). Both also set Sent Size back to 0, and later refreshes count it up from there (#188); replay buffer rows leave it empty.
- Clicking a recording or replay buffer row's folder cell opens its save folder in Finder, both on a filter's row and on a `Program 1` row.
- Clicking a filter row's Source cell opens that source's filters dialog, and a `Program 1` row's opens its properties dialog, OBS's standard properties dialog. Close both, the properties dialog with Cancel.

Edge, scope `latest`: sorting. Set the filter on `Media` to Streaming with Stream Count 2 (each slot pointing at its own local RTMP receiver), Stream Recording, and Replay Buffer, with a video bitrate (`bitrate`) of 800 kbps, and run Stream Recording on the filter on `Quad` with x264 at 12000 kbps (when it has another Video Encoder, switch it to x264 in its properties; leave `rate_control` at its default, CBR). Sort by pressing the column headers. Afterwards sort by the Filter column in ascending order again and restore both bitrates. `Program 1`'s rows follow the same criteria.

- Filter column, ascending: `Media`'s rows read Streaming 1, Streaming 2, Recording, Replay Buffer (#226). Descending: only the order of the filters reverses, and each filter's rows keep that order.
- Press the Output column header, press it again to reverse the order, then press the Filter column header: `Media`'s rows read Streaming 1, Streaming 2, Recording, Replay Buffer again.
- Sent Size, ascending: the rows without a value, the Replay Buffer rows included, come first, and the rows with a value follow in increasing order of size; descending, the rows with a value come first in decreasing order of size, and the rows without a value last (#269). Judge each order only on a screenshot that shows two sizes that would swap in text order, such as 9.6 MiB and 10.2 MiB, or 12.0 MiB and 100.0 MiB; when it shows none, take another later without pressing the header again (the dock re-sorts the rows on each refresh). At 12000 kbps, `Quad`'s Recording row reaches 100 MiB in about 70 s.
- Bit Rate, ascending: the kb/s rows come above the Mb/s rows, and the `Quad` filter's Recording row is a Mb/s row: x264's CBR pads even a still picture up to the set bitrate. Before judging, check that the log has, after the latest change of the `Quad` filter's settings (by Apply or through obs-websocket, whichever came last), an x264 `settings:` block with `rate_control: CBR` and a `bitrate:` of 12000. Ignore the name in the block's `[x264 encoder: '...']` prefix: the encoder takes the filter's name, and the three filters share the default name `Branch Output`. When there is no such block, compare the `Quad` filter's properties with x264, CBR, and 12000: when they differ, correct them, Apply, and look for such a block after that Apply; when they match, this item fails.

Afterwards delete the filters that this case added, keeping the filter on `Media`, and turn `Program 1`'s Replay Buffer off through obs-websocket, keeping "Only split manually": R13's "all" split key then also splits `Program 1`'s recording where it records.

### R13 Hotkey actions — all

Do: set the filter on `Media` to Streaming with Stream Count 1, its slot pointing at a local RTMP receiver, Stream Recording with Automatic File Splitting "Only split manually", and Replay Buffer, and Apply. In Settings → Hotkeys, assign unused combinations (for example Control+Option+Shift+{key}) to one hotkey of each kind: the filter's Enable / Disable, Enable / Disable All Branch Outputs, the filter's all-streaming and slot-1 Enable / Disable, recording Enable / Disable, replay buffer Enable / Disable, Split, Pause, Unpause, Add chapter, Save replay buffer, and the "all" variants of split, pause, unpause, chapter, and save. Press each with OBS frontmost and its main window focused, with the filter's streaming off while testing Pause and Unpause (pausing is refused while the filter streams). After a Split key, wait for the new file before pressing a Pause key: a split still pending at Pause waits until after Unpause. Keep the assignments for R14 and M15.

Pass:

- Each key acts on its target only, and the dock checkboxes update immediately.
- The "all" hotkeys also work with the dock closed. Close and reopen the dock with "Branch Output Status" in the Docks menu: the dock's own close button makes OBS open its "Closing Dockable Window" message box, which takes the focus from the main window.
- While the replay buffer runs, including after its Enable key restarts it, Settings → Hotkeys has no heading with the filter's name holding a "Save Replay" entry (#218). OBS's own "Save Replay" for the profile's replay buffer is a different entry.
- Add chapter acts only on Hybrid MP4 and Hybrid MOV recordings (on 32.2 and later, press it on one recording of each); on 30.1.2 it is expected to do nothing.

### R14 Hotkey persistence — all

Do and Pass, on R13's assignments: after each operation below, Settings → Hotkeys shows the R13 assignments and no filter-name heading with a "Save Replay" entry (R13).

- Turn Stream Recording off, Apply, turn it on, Apply: the recording group has all 6 items (Split, Pause, Unpause, Add chapter, Enable, Disable) with their keys. Do the same for Replay Buffer: 3 items (Save, Enable, Disable).
- Rename the filter, and rename its parent source `Media` through obs-websocket `SetInputName`: keys kept, the descriptions show the new filter name, and the dock's Filter and Source columns show the new names (#180). Rename both back afterwards.
- Delete the filter, then Undo: keys restored, and the outputs run again.

Afterwards keep the filter's Streaming, Stream Recording, and Replay Buffer on in its settings, with R13's assignments. Stop its streaming with its Disable All Streaming key, which unchecks its streaming rows and keeps their hotkey group registered, and once its streaming row shows "Inactive", stop the receiver. Leave the filter's streaming stopped through M15.

### M12 Hotkeys — all

A Program Output's hotkeys are OBS frontend hotkeys: Settings → Hotkeys lists them at the top among OBS's own hotkeys, under no source or scene, and each description names the Program Output (for example `Enable 'Program 1'`, `Split 'Program 1' Recording File`). OBS saves an assignment made there in `[Hotkeys]` of the profile's `basic.ini`, and the plugin keeps a copy in `hotkey_bindings` of the Program Output's `settings` in `branchOutputPrograms.json`. obs-websocket `GetHotkeyList` lists their names, which end in `.{uuid}` with the Program Output's `uuid`. Judge a hotkey list in Settings → Hotkeys opened after the operation.

Do: with `Program 1` recording, set its Automatic File Splitting to "Only split manually". Add `Program 2` with "+" → "Program", closing its dialog with Cancel, and through obs-websocket turn its Replay Buffer on and its Streaming and Stream Recording off.

Do and Pass:

- Registration by output type: Settings → Hotkeys lists, for `Program 1`, the Enable / Disable pair and the 6 recording items (Split, Pause, Unpause, Add chapter, Enable, Disable), and none for streaming or the replay buffer; for `Program 2`, the Enable / Disable pair and the 3 replay buffer items (Save, Enable, Disable). Then turn `Program 1`'s Streaming on with Stream Count 1, its slot pointing at a local RTMP receiver, and its Replay Buffer on, and wait for "Live" and "Buffering": `Program 1` now has 15 items, adding the all-streaming pair, the `Streaming 1` pair (no `Streaming 2`), and the 3 replay buffer items.
- Key actions: assign unused combinations, none of them R13's, to the 15 items of `Program 1` and to `Save 'Program 2' Replay Buffer`. Press only these keys, as R13 does, in this order: `Program 1`'s Disable, its Enable (then restart the receiver for the new connection and wait for "Live"), `Split 'Program 1' Recording File`, `Program 1`'s Disable All Streaming, and `Save 'Program 2' Replay Buffer`. Then, once `Program 1`'s streaming row shows "Inactive", stop the receiver.
  - Each key acts on its target only, and the dock checkboxes update immediately. While `Program 1`'s keys act, `Program 2` stays enabled and "Buffering", and saves no replay buffer file.
  - The Split key starts a new file of `Program 1`'s recording, and the Disable All Streaming key stops `Program 1`'s streaming.
  - `Program 2`'s Save key saves only its own replay buffer.
- Persistence: after each operation below, Settings → Hotkeys shows the 16 assignments.
  - Turn `Program 1`'s Stream Recording off through obs-websocket: its 6 recording items leave the list. Turn it on again. Do the same with Replay Buffer (3 items) and Streaming (the all-streaming and `Streaming 1` pairs; its streaming stays off from the key).
  - Rename `Program 2` to `Hotkey Output` with "Rename" in its row's menu, entering the name as M11 does: its 5 items name `Hotkey Output` (for example `Save 'Hotkey Output' Replay Buffer`).
- Removal, in the dialog: add a Program Output with "+" → "Program", closing its dialog with Cancel; it is `Program 2` again, the name that the rename freed. Through obs-websocket, turn its Replay Buffer on and its Streaming and Stream Recording off. Note its `uuid` in `branchOutputPrograms.json`. Open its dialog from its Source cell, set Resolution to "Half of canvas (50%)" without OK, and remove it from the dock with Yes as M11 does: OBS's unsaved-changes prompt appears. Keep it open until `Removed Program Output 'Program 2'` is logged; `GetHotkeyList` then lists no name ending in its `uuid`. Choose "Save": `GetHotkeyList` still lists none of its names, and Settings → Hotkeys has none of its items, while `Program 1`'s 15 and `Hotkey Output`'s Save keep their keys. Do not judge by `Program 2: Program Output updated`: whether Save logs it depends on the OBS version and timing.

Afterwards leave `Program 1`'s streaming stopped by its key, with its Streaming, Replay Buffer, and "Only split manually" kept in its settings, and make sure that `Program 1` and `Hotkey Output` are the only Program Outputs.

### M09 File name override scripts, Lua — all

The bundled scripts list filters and Program Outputs in their "Branch Output" list, labeled `{source name} / {filter name}` and `[Program] {Program Output name}`. A script prepends its text source's text to its base format, so an overridden file name starts with the text, and logs `Recording filename format updated: {format}` (the replay buffer script: `Replay buffer filename format updated: {format}`) for each override it sends. An override belongs to the Program Output's instance: a profile switch replaces the instance and the scripts send the override again, while a profile rename keeps it.

Load a script with OBS closed: append `{"path": "{absolute path}", "settings": {}}` for it to `modules.scripts-tool` in `<config>/basic/scenes/BORegression.json`. The bundled scripts are in `<config>/plugins/osi-branch-output.plugin/Contents/Resources/scripts/`. A file "starting with `M09`" below includes the texts with a suffix (`M09A`, `M09P`, `M09B`).

Do: set `Name`'s `text` to `M09` through obs-websocket `SetInputSettings`. Uncheck `Program 1`'s recording row in the dock, then check the filter's: under the 30.1.2 ffmpeg-mux rule above, the filter's recording and `Program 1`'s never run at the same time in this case. Through obs-websocket, set Automatic File Splitting to "Only split manually" on the filter, and make sure that `Program 1` has it and its Replay Buffer on.

Do and Pass:

1. Script of the previous release: write `recording-filename-from-text.lua` of the release 1.0.13, the last whose scripts know only `get_filter_list`, to `<work>/scripts-1.0.13/` with `git show 1.0.13:data/scripts/recording-filename-from-text.lua` (`git fetch --tags` first when the tag is missing), and load it. In Tools → Scripts, set its text source to `Name` and its filter to the one on `Media`.
   - Its filter list has the filter on `Media` and no Program Output.
   - The filter's recording splits to a file whose name starts with `M09`.
2. Update: quit OBS. In `BORegression.json`, point that script's `path` at the bundled `recording-filename-from-text.lua`, keeping its `settings`, and also load the bundled `replay-buffer-filename-from-text.lua`. Launch OBS, and in Tools → Scripts set the replay buffer script's text source to `Name` and its filter to the one on `Media`.
   - The recording script shows `Name` and `Media / Branch Output`, the filter chosen in step 1. Its Branch Output list has `Media / Branch Output` and a `[Program] {name}` entry for each Program Output of the profile (`Program 1` and `Hotkey Output` after M12), and nothing else besides "(Select a Branch Output)".
   - The filter's newest recording file starts with `M09`.
   - `Program 1`'s recording row stays unchecked after the launch, and it records nothing.
   - Set `Name`'s `text` to `M09A` while the filter records: the recording splits to a new file starting with `M09A` (the script applies one change per 30 s per distinct text).
   - Pause the filter's recording with its row's Pause button, set the text to `M09P`, and Unpause after about 5 s: the change takes effect only after the Unpause, splitting the recording to a file starting with `M09P`.
3. Program Output: in Tools → Scripts, choose `[Program] Program 1` in the recording script. Once the filter's recording has split to a file in its own format (on 30.1.2 the split waits for the next keyframe, several seconds), uncheck the filter's recording row, check `Program 1`'s recording row, and once it shows "Recording", set `Name`'s `text` to `M09B`. Then choose `[Program] Program 1` and `Name` in the replay buffer script, and after "Buffering" for 5 s, save `Program 1`'s replay buffer with its row's Save button. Finally choose `Media / Branch Output` in the replay buffer script again, and after the filter's replay buffer row shows "Buffering" for 5 s, save it with its row's Save button.
   - The choice in the recording script splits the filter's recording to a file in its own format: a script clears the override on the target it leaves.
   - `Program 1`'s recording starts with a file starting with `M09`, and the text change splits it to a file starting with `M09B`. The saved replay buffer file of `Program 1` starts with `M09B`.
   - The filter's saved replay buffer file starts with `M09B`.
4. Profile rename: with `Program 1` recording to a file starting with `M09`, rename the profile to `BORegressionRenamed` with Profile → Rename, wait 5 s, and rename it back to `BORegression`. Type each name directly, as M11 types `Renamed Output`, and check that the field shows exactly that text before Return.
   - `Program 1` keeps recording to the same file: no new file, and no `Recording filename format updated` or `Settings change detected` line after the renames.
   - On 31.1 and later, the log has `Keep {n} Program Output(s) across the profile change` after each rename, where {n} is the number of the profile's Program Outputs (2 after M12: `Program 1` and `Hotkey Output`). 30.1.2 renames a profile without a profile change event and logs none.

Afterwards keep both scripts loaded and `Program 1` recording, with the filter's recording row unchecked, for M15.

### M15 Persistence — all

"The hotkey check" means: Settings → Hotkeys shows R13's assignments, the "all" hotkeys included, and no filter-name heading with a "Save Replay" entry (R13), and the 16 assignments of M12 on the Program Outputs.

State at the start, as R14, M12, and M09 leave it (rebuild it on a resume):

- The filter on `Media`: R13's assignments; Streaming (slot 1), Stream Recording with "Only split manually", and Replay Buffer on in its settings. Its streaming is stopped by its Disable All Streaming key, and its recording row is unchecked.
- `Program 1`: M12's 15 assignments; Streaming, Stream Recording with "Only split manually", and Replay Buffer on in its settings. Its streaming is stopped by its Disable All Streaming key, and it records.
- The unchecked rows keep their hotkey groups registered, and their check states are saved with the settings: a launch needs no receiver.
- `Hotkey Output` (`Program 2` renamed in M12): Replay Buffer on, with M12's assignment on its Save.
- M09's scripts: the recording script targets `[Program] Program 1` and the replay buffer script `Media / Branch Output`, both with the text source `Name`, whose text starts with `M09`. "Starting with `M09`" below includes the suffixed texts, as in M09.

Do: uncheck `Program 1`'s replay buffer row, and disable `Hotkey Output` with the eye icon in its Filter cell.

Do and Pass:

1. Restart: note the names that `GetHotkeyList` lists for `Program 1`, and quit OBS. While OBS is closed, read `[Hotkeys]` in `BORegression`'s `basic.ini`, and delete `hotkey_bindings` from `Program 1`'s `settings` in `BORegression`'s `branchOutputPrograms.json`. Launch OBS.
   - The shutdown log ends with `Number of memory leaks: 0` (allowed leaks as in R19).
   - `[Hotkeys]` has an entry with a non-empty `bindings` for each noted name, and after the launch the assignments come back from it. Start the receiver of `Program 1`'s slot and press `Program 1`'s Enable All Streaming key: its slot goes "Live". Then press its Disable All Streaming key, and once its streaming row shows "Inactive", stop the receiver.
   - The hotkey check.
   - `Program 1` is listed with its settings kept (Stream Recording and Replay Buffer on, x264), and its recording runs again. Its replay buffer row stays unchecked, without "Buffering". Check it again.
   - `Hotkey Output` is listed disabled and runs nothing. Enabling it starts its replay buffer.
   - The dock's Filter cells and `branchOutputPrograms.json` keep the name `Hotkey Output`, and list no Program Output other than `Program 1` and `Hotkey Output`.
   - Scripts: no "Script Log" window opens. The recording script logs `Program Output (uuid: {uuid}) not found; waiting for it to load` at most once and logs `Recording filename format updated`, and from then on `Program 1` records to a file starting with `M09`. A file in the default format that ends at that line is allowed: the Program Output can start recording before the script finds it. The replay buffer script logs `Replay buffer filename format updated`.
   - `Program 1`'s first recording file after the launch (the default-format file above, when there is one) is not empty, and its audio decodes (#191).
2. Safe Mode: launch with `--safe-mode`, quit, and launch normally.
   - The hotkey check.
   - OBS before 33.0 runs scripts in Safe Mode, where the plugin is not loaded: do not judge script warnings or a "Script Log" window in the Safe Mode session.
3. Profile switch: while `Program 1` records, switch the profile to `BORegression2`.
   - `Program 1`'s and `Hotkey Output`'s rows leave the dock, `Program 1`'s recording stops, and the file plays.
   - In `BORegression2`, set the dock Interlock to "Always OFF", and choose "+" → "Program" twice, closing each dialog with Cancel without a change: each closes without OBS's unsaved-changes prompt (M02), and `Program 1` and `Program 2` appear. In Settings → Hotkeys, no item naming a Program Output has a key.
   - Switch back to `BORegression`: the dock Interlock shows "Always ON". Only `BORegression`'s `Program 1` and `Hotkey Output` are listed, with their settings kept, and `Program 1`'s recording runs again. Each profile's `branchOutputPrograms.json` lists only that profile's Program Outputs (two in `BORegression2`). The hotkey check.
   - Scripts: no "Script Log" window opens. Back in `BORegression`, `Recording filename format updated` is logged again, and `Program 1` records to a file starting with `M09` (a default-format file before it, as in step 1). `Replay buffer filename format updated` is not logged again: the override of a script that targets a filter outlives a profile switch. After the filter's replay buffer row shows "Buffering" for 5 s, a save with its row's Save button starts with `M09`.
4. Script removal: remove both scripts in Tools → Scripts.
   - `Program 1`'s recording splits to a file in its own format, and `Recording filename format override cleared` is logged.
   - The next save of the filter's replay buffer uses the filter's own format.
5. Scene collection duplication (#228, #233): turn the filter's Replay Buffer off and Apply, and turn `Program 1`'s off through obs-websocket. Duplicate the scene collection with Scene Collection → Duplicate under a name no collection uses (for example `BORegressionM15`): type the name directly, and check that the field shows exactly that text before Return. In the duplicate, turn both Replay Buffers on the same ways. Finally switch back to `BORegression`, and turn the filter's Replay Buffer on and Apply. A Program Output belongs to the profile, so both collections have the same `Program 1`.
   - In the duplicate, the filter's 3 replay buffer items (Save, Enable, Disable) keep their R13 keys, and `Program 1`'s 3 keep their M12 keys.
   - 30.1.2: the log has the filter's `Hotkey bindings re-keyed from source UUID`, the same line for `Program 1`, and `Refreshed UUIDs of {n} dock rows after scene collection change`. The keys also survive an OBS restart that stays in the duplicate (not launched with `--collection BORegression`).
   - 31.1 and later: in the duplicate, the keys remain, and none of these lines is logged.
   - Restart only on 30.1.2.
6. Quit OBS: the log ends with `Number of memory leaks: 0` (allowed leaks as in R19). Launch it again.

Afterwards remove `Hotkey Output` with "Remove" in its row's menu, as M11 does, and turn `Program 1`'s Replay Buffer and Automatic File Splitting off through obs-websocket. Keep the filter on `Media`, and make sure that `Program 1` is the only Program Output.

### M14 File name override scripts, Python — latest

Python: use a framework build of Python 3.6–3.12 whose architectures include the machine's (the python.org installer's universal2 build qualifies): OBS loads `{path}/Python.framework/Versions/3.X/lib/libpython3.X.dylib`, trying 3.12 down to 3.6, and logs `Could not load library` when none exists. With OBS closed, set `Path64bit` under `[Python]` in `<config>/user.ini` to the folder that contains `Python.framework` (for example `/Library/Frameworks`), not the version folder. After launch, confirm the loaded version in Tools → Scripts → Python Settings. SKIP the case when no such Python is installed.

Do: set `Name`'s `text` to `M14`. Through obs-websocket, set `Program 1`'s Automatic File Splitting to "Only split manually" and turn its Replay Buffer on. With OBS closed, load `recording-filename-from-text.py` and `replay-buffer-filename-from-text.py` as M09 says, launch OBS, and in Tools → Scripts set each script's text source to `Name`. `Program 1` records throughout.

Do and Pass:

1. Each script's Branch Output list has `Media / Branch Output` and `[Program] Program 1`, and nothing else besides "(Select a Branch Output)".
2. Program Output: choose `[Program] Program 1` in both scripts, and after "Buffering" for 5 s, save `Program 1`'s replay buffer with its row's Save button.
   - `Program 1`'s recording splits to a file starting with `M14`, and the saved replay buffer file starts with `M14`.
3. Startup: quit OBS and launch it again.
   - The shutdown log ends with `Number of memory leaks: 0` (allowed leaks as in R19).
   - After the launch, `Recording filename format updated` is logged, and from then on `Program 1` records to a file starting with `M14` (a default-format file that ends at that line is allowed, as in M15's step 1).
   - No "Script Log" window opens. Each script logs `Program Output (uuid: {uuid}) not found; waiting for it to load` at most once.
4. Scene collection switch: switch the scene collection to `BORegression2` and back.
   - While in `BORegression2`, `Program 1` records to a file in its own format: the scripts unload with their collection and clear the override.
   - Back in `BORegression`, `Program 1` records to a file starting with `M14` (a default-format file before it, as in step 3).
5. Profile switch: switch the profile to `BORegression2`, wait 5 s, and switch back.
   - No "Script Log" window opens.
   - Back in `BORegression`, `Recording filename format updated` and `Replay buffer filename format updated` are logged again, and `Program 1` records to a file starting with `M14` (a default-format file before it, as in step 3). After "Buffering" for 5 s, a save of its replay buffer starts with `M14`.
   - This holds after step 4 too: OBS reuses the loaded Python module when it loads the scripts again, keeping the state of their previous unload.
6. Profile rename: as M09's step 4, with `M14` for `M09` and {n} 1 (`Program 1` only).
7. Removal: remove both scripts in Tools → Scripts.
   - `Program 1`'s recording splits to a file in its own format, and `Recording filename format override cleared` is logged.
   - Quit OBS: the log ends with `Number of memory leaks: 0` (allowed leaks as in R19).

Afterwards launch OBS, and turn `Program 1`'s Replay Buffer and Automatic File Splitting off through obs-websocket.

### R19 Lifecycle and shutdown — all

"Outputs running" means that the filter on `Media` and `Program 1` each run Streaming (to its own local RTMP receiver), Stream Recording, and Replay Buffer. On 30.1.2, leave the filter's recording row unchecked for the ffmpeg-mux rule: there the filter runs Streaming and Replay Buffer only.

Do: turn off the recording of the filter in the scene collection `BORegression2` if it is on. Make sure that the filter and `Program 1` have Streaming, with each slot pointing at its own local RTMP receiver, Stream Recording, and Replay Buffer on in their settings (the filter with Apply, `Program 1` through obs-websocket). Start the receivers, and check again the streaming rows of the filter and of `Program 1`, which their Disable All Streaming keys leave unchecked, and the filter's recording row (not on 30.1.2).

Do and Pass:

- Toggle the filter's eye icon and the eye icon in `Program 1`'s Filter cell five times quickly each while the outputs run: each ends in its last state, and no failure line is logged.
- Switch to the scene collection `BORegression2` and back, once with outputs running and once with the filter and `Program 1` disabled by their eye icons: no crash, and after each switch the dock lists only the current collection's filters and each of `Program 1`'s rows once (they may disappear during the switch). With outputs running, `Program 1`'s outputs stop during the switch and run again after it: each switch starts a new recording file, and its receiver gets data again.
  - Scope `latest`: before the switch with outputs running, turn `Program 1`'s Custom Audio Source on with Multitrack Audio, track 1 = Master Audio track 1 and track 2 = `Tone440`, and wait about 10 s in `BORegression2`. The recording file of `Program 1` started while `BORegression2` is loaded has one audio stream (Master Audio), and the log shows `Ignore audio source for track 2`. The file started after returning to `BORegression` has two streams again, the second at 440 Hz. Afterwards turn Custom Audio Source off.
- Quit OBS from three sessions, each launched for this item: one with outputs running, one with them stopped, and one with outputs running after switching the profile to `BORegression2` and back and then the scene collection to `BORegression2` and back. Each shutdown completes, no new `OBS*.ips` appears in `~/Library/Logs/DiagnosticReports/`, and the log ends with `Number of memory leaks: 0`. In any session, OBS itself leaks one per `RTMP_ReadPacket error` line in the log: it does not free a packet when it detects an RTMP disconnect while reading, as after a case stops a receiver. It also leaks one per RTMP disconnect before the stream has sent its headers, which logs a `WriteN, RTMP send error` line followed by `Total frames output: 1` for that streaming output: it does not free the packet it took for the first send. Other sessions can also end with leaks of OBS itself (the first session of an instance; on 30.1.2, one per SRT `Failed to open the url`).
  - In the session with the switches, the dock's Interlock shows "Always OFF" while in the profile `BORegression2`, the value M15 set there. When M15 has not run in this work folder, set it in `BORegression2` in an earlier session.
  - Filters created through obs-websocket: in the session that quits with outputs running, before the quit, create a Branch Output filter on `Quad` with obs-websocket `CreateSourceFilter` (`filterKind` `osi_branch_output`, and `filterSettings` with `stream_recording` true and `path` the Defaults' Save Path), pressing no Apply in the GUI (#173). Once it records, change one of its settings through obs-websocket and remove it right away with `RemoveSourceFilter` (#180). Then create and remove such a filter 5 more times, about 1 s apart or less. Each of these recordings starts after the other running recordings (`Program 1`'s, and the filter on `Media`'s where it records) and stops before them, which keeps the 30.1.2 ffmpeg-mux rule. When OBS crashes during these steps, judge the quit with outputs running in another session launched for it, in which these steps are not run.
    - Within 5 s of the first creation, its recording starts without Apply, and the dock lists its row.
    - The removal right after the settings change does not crash OBS, and the row leaves the dock within 5 s.
    - After the 5 quick repetitions, OBS has not crashed and no row of these filters remains in the dock. A crash right after a removal matches #265, and a row left behind #263.
  - When only the session with the switches ends with leaks, repeat it with no Branch Output running: delete the filter on `Media` in a session before it, and while OBS is closed move `branchOutputPrograms.json` and its `.bak` of both `BORegression` and `BORegression2` aside. If that session also leaks, record it under "OBS" in "Observations" and do not fail the item; otherwise fail the item. Finally move the files back; the filter on `Media` need not return, as R19 is the last case.
