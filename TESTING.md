# Manual Testing

The repository has no automated tests. Check a change by hand in OBS Studio with the items below
that it can affect.

## Items

- Load the plugin in OBS Studio, add the "Branch Output" filter and a Program Output (status dock
  "+" → Program), and verify streaming/recording behavior.
- Test on all supported platforms when possible (Windows x64, macOS, Linux), on OBS 30.1.x and on
  the latest stable release.
- Verify Studio Mode compatibility: Branch Output filters ignore studio mode's program and output
  from preview, while a Program Output outputs the Program side, not the Preview.
- Verify that enabling and then disabling the Branch Output filter does not cause a crash.
- Verify that shutting down OBS does not crash when the Branch Output filter is inactive or active,
  respectively.
- Verify that switching scene collections does not crash when the Branch Output filter is inactive
  or active, respectively.
- Verify that a filter created with obs-websocket's `CreateSourceFilter` starts its outputs, and
  that removing it with `RemoveSourceFilter` does not crash and removes its status dock rows.
- Verify that no memory leaks are logged on OBS shutdown.
- Verify that mutex does not cause deadlocks.
- Verify that blanking mode does not leak video or audio unintentionally.
  - When the source is not visible in the main output (Program) and blanking is enabled, the
    Branch Output must emit a black frame (no source imagery).
  - If audio muting is also enabled, all audio tracks (including master track) must be silenced.
- Verify that Individual interlock mode correctly starts/stops each output type independently
  following its OBS counterpart.
- Verify that per-output checkboxes in the Status Dock correctly enable/disable individual outputs
  in all interlock modes.
- Verify that per-output hotkeys toggle the correct output and that the Status Dock checkboxes
  sync immediately.
- Verify that sorting the Status Dock by the Filter or Source column, in either order, lists the
  rows of one filter or Program Output as Streaming 1 … Streaming 8, Recording, and Replay Buffer.
  - The order holds whatever column was sorted before, including the Output column in ascending
    and then descending order.
- Verify that sorting the Status Dock by the Drop Frames, Sent Size, or Bit Rate column, in either
  order, orders the rows by value across units.
  - In ascending order, 9.0 MiB comes before 10.0 MiB, and 950 kb/s before 12 Mb/s.
  - Rows without a value come first in ascending order and last in descending order.
  - Rows that show the same value, such as two streaming slots of one filter at the same Mb/s,
    keep their order from one update to the next.
- Verify that applying a settings change while a streaming slot is reconnecting does not crash or
  freeze OBS, and that the other outputs keep running until the slot can be stopped, after which all
  the outputs restart at once, for both a filter and a Program Output.
  - Make the slot reconnect by stopping the streaming server, so that each connection attempt is
    refused at once.
    - With a server that drops packets instead, OBS stops responding until the connection attempt
      times out, because the stop waits for it.
    - This is a known limitation, not a failure of this check (see the FIXME in `restartOutput()`).
  - Check it also for a change of the filter's parent source resolution with "Don't reset output
    when source resolution changes" off.
  - While the restart waits, check also the blanking of the filter.
    - Before stopping the streaming server, enable blanking and audio muting, apply them, and
      wait until the outputs have restarted; make the settings change under test with another
      setting.
    - Taking the parent source out of Program blanks the video and mutes the audio of the
      outputs that keep running, and putting it back in Program restores them.
    - The restart waits only a few seconds after the server stops, so apply the change right
      after stopping the server and switch scenes at once with the Cut transition, for example
      with a scene switching hotkey.
      - In Studio Mode, a scene switching hotkey changes only the preview, so put the target scene
        in the preview beforehand and switch with the "Quick Transition: Cut" hotkey.
    - In the log, a scene switch took place while the restart waited when its line ("User
      switched to scene '...'" or "Switched to scene '...'"; in Studio Mode, "User switched
      Program to scene '...'") appears after the filter's "Filter updated" for the change under
      test and at least two seconds before the next "Settings change detected, Attempting
      restart".
      - When no such switch appears, the switch missed the wait, so try again.
      - For such a switch out of Program, the filter's "Output blanked because source is not
        visible" appears before that "Settings change detected, Attempting restart", and for such
        a switch back, "Output resumed because source became visible" does.
      - For such a switch, a missing line or a visual check above that does not hold is a
        failure, not a reason to try again.
  - While the restart waits, check also the recording of the filter with "Suspend recording when
    source is not available" (`suspend_recording_when_source_collapsed`) on.
    - Use a media source with "Loop" on as the parent source, and collapse it with its Stop hotkey
      and bring it back with its Restart hotkey.
      - Without "Loop", the source also collapses when the clip ends.
      - Its Play hotkey does not play a stopped media source again.
    - Before stopping the streaming server, turn on that option and "Don't reset output when
      source resolution changes", apply them, and wait until the outputs have restarted; make
      the settings change under test with another setting, such as the recording path.
    - In the log, the wait runs from the filter's "Filter updated" for the change under test to
      the next "Settings change detected, Attempting restart".
      - Collapse or bring back the source at once after applying the change; when that restart
        comes less than two seconds after the "Filter updated", the wait may have passed without
        a tick seeing the operation, so try again.
    - Collapse during the wait: with the streaming and the recording running, collapse the source
      right after applying the change, and bring it back after the restart.
      - The collapse fell within the wait when no "Attempting suspend the recording output"
        appears between the preceding restart and the "Filter updated", and "The recording
        output pending until source is uncollapsed" follows the restart; otherwise try again.
      - For such a collapse, no "Attempting suspend the recording output" appears within the
        wait, bringing the source back logs "Attempting resume the recording output", and that
        recording goes to the new path.
      - The file from before the restart plays to its end, and no file in the old path is newer
        than that file.
    - Suspension before the wait: with the streaming and the recording running, collapse the
      source before stopping the server, and bring it back right after applying the change.
      - "Attempting suspend the recording output" appears before the "Filter updated".
      - The source came back within the wait when neither "Attempting resume the recording
        output" appears before the "Filter updated" nor "The recording output pending until
        source is uncollapsed" follows the restart; otherwise try again.
      - For such a return, no "Attempting resume the recording output" appears within the wait,
        and the recording that starts at the restart goes to the new path.
    - For a collapse or a return within the wait, a missing line or a check above that does not
      hold is a failure, not a reason to try again.
- Verify that video cropping (both relative and absolute modes) produces the correct output
  resolution and content.
- Verify that the crop preview rectangle displays correctly and is hidden when the properties
  dialog closes.
- Verify that turning an output type off, applying, and turning it back on keeps its hotkey
  assignments, and that they survive an OBS restart.
- Verify that renaming the filter keeps its hotkey assignments and renders the new name in the
  hotkey descriptions.
- Verify that deleting the filter and undoing the deletion restores its hotkey assignments.
- Verify that hotkey assignments are restored in normal mode after OBS has been started and shut
  down in safe mode.
- Verify on OBS 30.1 / 30.2, for both a filter and a Program Output, that an assignment of an output
  type that is turned off survives a scene collection duplication: after turning that output type on
  in the duplicate, the assignment is still there, and it survives an OBS restart.
  - The original scene collection keeps its assignments.
  - A filter made by copying and pasting filters does not inherit the original filter's
    assignments.
- Verify on OBS 30.1–32.x that, while the replay buffer is running, Settings → Hotkeys shows no
  "Save Replay" entry under the filter or Program Output name, and that the output's own
  `Save '<name>' Replay Buffer` hotkey saves a replay.
- Verify that adding a Program Output ("+" → Program), configuring it, renaming and removing it
  from the row menu, and toggling its enable checkbox do not crash, and that Program Outputs are
  restored after an OBS restart and after switching profiles away and back.
- Verify that switching scene collections or profiles, or shutting down OBS, while a Program Output
  is streaming, recording, or running the replay buffer does not crash and logs no leaks.
- Verify that a Program Output outputs the Program side in Studio Mode, and that transitions appear
  in its output.
- Verify that a Program Output's cropping and resolution settings give the expected output, and that
  the properties dialog preview matches it.
- Verify that a Program Output chooses the direct path and the proxy path as expected
  (`Video path: direct` / `Video path: proxy` in the log), and that OBS's own streaming and
  recording are unaffected.
  - `Video path: direct`: no crop, an output resolution equal to OBS's output resolution, and,
    when OBS scales its output, the same downscale filter.
  - `Video path: proxy`: a crop that leaves out part of the canvas, another output resolution, or
    another downscale filter while OBS scales its output.
- Verify that a Program Output's custom audio sources and multitrack audio work, including when a
  custom audio source disappears after a scene collection switch.
- Verify that Program Output hotkeys can be assigned, survive an OBS restart and a profile round
  trip, show the new name after a rename, and are no longer registered after the Program Output is
  removed.
- Verify that `osi_branch_output_get_filter_list` lists no Program Output, that
  `osi_branch_output_get_output_list` lists filters and Program Outputs, and that the bundled
  scripts work with both.
- Verify on OBS 30.1 / 30.2 that, right after a scene collection duplication and without Apply or
  a restart, every `source_uuid` / `filter_uuid` / `output_uuid` that the two list procs return
  resolves with `obs_get_source_by_uuid()`.
  - Check it also when a script (Tools → Scripts) calls the procs from its
    `OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED` handler, which OBS calls before the dock's.
- Verify, for both a filter and a Program Output, that turning the recording off and applying
  while a streaming slot is in its initial connection keeps the recording row in the status dock
  and the recording hotkeys in Settings → Hotkeys until the recording stops, and removes both when
  it stops.
  - Reproduce the initial connection with a streaming destination that accepts the TCP connection
    but never answers the RTMP handshake.
  - Check the same for turning the replay buffer off, and for lowering `service_count` below a
    running streaming slot.
  - Check that doing the same while the status dock is hidden leaves no row of the stopped output
    when the dock is shown again.
- Verify that turning an output type on and applying while the filter is disabled shows its row in
  the status dock at once.
- Verify the two Windows packages and their installers.
  - Build the install trees with `build.ps1`, and compile the two installers unsigned as the
    installer note in the Windows section of `CLAUDE.md` describes; `build.ps1 -installer` and
    `Package-Windows.ps1 -BuildInstaller` run the sign tool, which waits for its PIN.
  - Take the two zips from the CI build artifacts of the commit under test, or make them with
    `.github/scripts/Build-Windows.ps1` followed by `.github/scripts/Package-Windows.ps1`;
    `build.ps1` makes no zip.
  - In these items, the OBS folder is the folder that `HKLM32\SOFTWARE\OBS Studio` gives
    (`TryGetObsDir()` in `cmake/windows/resources/installer-Windows.iss.in`), and the previous
    installation is the folder in `Inno Setup: App Path` of the `<AppId>_is1` uninstall key under
    `HKLM32` (`TryGetPreviousAppDir()`).
  - The Remaining Files page appears after the installation only when files of the other package
    or of the previous installation remain (`ShowRemainingFiles()`).
  - The installer of the package for OBS 33 or later puts the plugin in
    `C:\ProgramData\obs-studio\plugins\osi-branch-output\`, and OBS 33 or later loads it without
    the Legacy label in Tools → Plugin Manager.
  - The installer of the package for OBS 30.1–32.x (`-obs30-32`) puts the plugin in the OBS
    folder, and OBS 30.1–32.x loads it.
  - Switching between the packages with the installers, in both directions, shows the message box
    on the previous installation in another folder: the installer of the package for OBS 33 or
    later at start, and the installer of the package for OBS 30.1–32.x after the folder page.
    - Yes opens Installed apps in Windows Settings and exits Setup without the exit confirmation.
      - Uninstalling the previous installation there and then running Setup again shows no
        message box, leaves none of the previous files, shows no Remaining Files page, and
        Installed apps lists one entry.
    - No lets the installation go on and finish, and Installed apps lists one entry.
      - From the package for OBS 33 or later, nothing of it remains, and no Remaining Files page
        appears.
      - To the package for OBS 33 or later, the earlier plugin files go from the OBS folder, and
        the Remaining Files page lists the uninstaller files of the previous installation, such
        as `unins000.exe`, `unins000.dat`, and `unins000.msg`.
    - No UAC prompt of the previous installation's uninstaller appears during the installation.
    - While OBS runs with the other package's DLL loaded, the installer asks to close OBS, and
      when it is told to close OBS automatically, none of the other package's files remain.
  - With an uninstall entry whose uninstaller is missing, such as after deleting the previous
    installation's folder, neither the message box nor the previous installation on the Ready
    page appears, and the installation finishes with one entry in Installed apps.
  - Installing the package for OBS 33 or later over an installation of an earlier version, which
    installed into the OBS folder, behaves as the switch to the package for OBS 33 or later above.
  - Updating an installation of an earlier version in portable OBS with the installer of the
    package for OBS 33 or later shows the note on portable OBS in the message box and on the Ready
    page.
    - The installer takes the previous installation for portable OBS when its folder differs
      from the OBS folder, the OBS folder is unknown, or the folder holds `portable_mode`,
      `obs_portable_mode`, `portable_mode.txt`, or `obs_portable_mode.txt`
      (`MayBePortableObsDir()`).
    - Cancel in that message box exits Setup without opening Installed apps.
    - After answering No and installing, the files in that folder remain, and the Remaining Files
      page lists them with the note to keep them while that portable OBS uses the plugin.
  - Updating an installation in another folder than the OBS folder, such as portable OBS, with the
    installer of the package for OBS 30.1–32.x shows that folder by default on the folder page.
  - The installers remove the known files of the other package that its zip left.
    - The installer of the package for OBS 33 or later removes
      `obs-plugins\64bit\osi-branch-output.*` and `data\obs-plugins\osi-branch-output\` in the OBS
      folder, and removes nothing when `HKLM32\SOFTWARE\OBS Studio` has no value; such files in
      another folder, such as portable OBS, stay.
    - The installer of the package for OBS 30.1–32.x removes
      `C:\ProgramData\obs-studio\plugins\osi-branch-output\`.
  - Installing the package for OBS 33 or later on OBS 32.x or earlier, or the package for OBS
    30.1–32.x on OBS 33 or later, shows a warning on the Ready page that names the detected
    version and the other package, and the installation can go on.
    - In a silent installation (`/VERYSILENT /LOG`), the warning appears in the log only.
    - When `obs64.exe` cannot be read, no warning appears.
  - Extracting the zip of the package for OBS 33 or later into `C:\ProgramData\obs-studio\plugins\`
    or into `<OBS>\plugins\` of portable OBS 33 or later, and the zip of the package for OBS
    30.1–32.x into the OBS folder, makes OBS load the plugin.

