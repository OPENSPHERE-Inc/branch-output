/*
Branch Output Plugin
Copyright (C) 2024 OPENSPHERE Inc. info@opensphere.co.jp

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/config-file.h>
#include <util/threading.h>
#include <util/platform.h>
#include <obs.hpp>

#include <QDateTime>

#include "plugin-support.h"
#include "branch-output.hpp"
#include "locking.hpp"
#include "utils.hpp"

static bool recordingFormatAcceptsEncoder(const QString &name, const char *recFormat, const char *encoderId)
{
    auto codec = obs_get_encoder_codec(encoderId);
    if (formatAcceptsCodec(recFormat, codec)) {
        return true;
    }

    obs_log(
        LOG_ERROR, "%s: Recording format '%s' does not support codec '%s' (encoder '%s')", qUtf8Printable(name),
        recFormat, codec ? codec : "", encoderId
    );
    return false;
}

obs_data_t *BranchOutput::createRecordingSettings(obs_data_t *settings, bool createFolder)
{
    outputMutex.checkHeld(__func__);

    auto recordingSettings = obs_data_create();
    auto config = obs_frontend_get_profile_config();

    auto useProfileRecordingPath = obs_data_get_bool(settings, "use_profile_recording_path");
    auto path = useProfileRecordingPath ? getProfileRecordingPath(config) : obs_data_get_string(settings, "path");
    auto recFormat = obs_data_get_string(settings, "rec_format");

    // Validate recording path
    if (!path || !path[0]) {
        obs_log(LOG_ERROR, "%s: Recording path is not set", qUtf8Printable(name));
        obs_data_release(recordingSettings);
        return nullptr;
    }

    if (createFolder) {
        if (!ensureOutputDirectory(path)) {
            obs_log(LOG_ERROR, "%s: Failed to create recording directory: %s", qUtf8Printable(name), path);
            obs_data_release(recordingSettings);
            return nullptr;
        }
    }

    bool noSpace = obs_data_get_bool(settings, "no_space_filename");
    QString filenameFormat =
        resolveFilenameFormat(recordingFilenameFormatOverride, settings, "filename_formatting", noSpace);
    auto compositePath = getOutputFilename(path, recFormat, noSpace, false, qUtf8Printable(filenameFormat));

    if (compositePath.isEmpty()) {
        obs_log(LOG_ERROR, "%s: Recording path is not accessible: %s", qUtf8Printable(name), path);
        obs_data_release(recordingSettings);
        return nullptr;
    }

    obs_data_set_string(recordingSettings, "path", qUtf8Printable(compositePath));

    auto splitFile = obs_data_get_string(settings, "split_file");
    splitRecordingEnabled = strlen(splitFile) > 0;
    if (splitRecordingEnabled) {
        obs_data_set_string(recordingSettings, "directory", path);
        obs_data_set_string(recordingSettings, "format", qUtf8Printable(filenameFormat));
        obs_data_set_string(recordingSettings, "extension", qUtf8Printable(getFormatExt(recFormat)));
        obs_data_set_bool(recordingSettings, "allow_spaces", !noSpace);
        obs_data_set_bool(recordingSettings, "allow_overwrite", false);
        obs_data_set_bool(recordingSettings, "split_file", true);

        auto maxTimeSec = !strcmp(splitFile, "by_time") ? obs_data_get_int(settings, "split_file_time_mins") * 60 : 0;
        obs_data_set_int(recordingSettings, "max_time_sec", maxTimeSec);

        auto maxSizeMb = !strcmp(splitFile, "by_size") ? obs_data_get_int(settings, "split_file_size_mb") : 0;
        obs_data_set_int(recordingSettings, "max_size_mb", maxSizeMb);
    }

    // Apply fragmented MP4/MOV settings
    // Immitate https://github.com/obsproject/obs-studio/blob/d3c5d2ce0b15bac7a502f5aef4b3b5ec72ee8e09/frontend/utility/SimpleOutput.cpp#L820
    QString mux = obs_data_get_string(settings, "rec_muxer_custom");
    bool isFragmented = strncmp(recFormat, "fragmented", 10) == 0;

    if (isFragmented && (mux.isEmpty() || mux.indexOf("movflags") == -1)) {
        QString muxFrag = "movflags=frag_keyframe+empty_moov+delay_moov";
        if (!mux.isEmpty()) {
            muxFrag += " " + mux;
        }
        obs_data_set_string(recordingSettings, "muxer_settings", qUtf8Printable(muxFrag));
    } else {
        if (isFragmented) {
            obs_log(LOG_WARNING, "User enabled fragmented recording, but custom muxer settings contained movflags.");
        } else {
            obs_data_set_string(recordingSettings, "muxer_settings", qUtf8Printable(mux));
        }
    }

    return recordingSettings;
}

bool BranchOutput::validateRecordingFormat(obs_data_t *settings)
{
    auto recFormat = obs_data_get_string(settings, "rec_format");
    auto nativeMuxerOutputId = getNativeMuxerOutputId(recFormat);
    if (nativeMuxerOutputId && !isOutputTypeRegistered(nativeMuxerOutputId)) {
        obs_log(
            LOG_ERROR, "%s: Recording format '%s' requires output type '%s', which this OBS does not provide",
            qUtf8Printable(name), recFormat, nativeMuxerOutputId
        );
        return false;
    }

    // Every audio track's encoder is created from the single audio_encoder setting
    auto videoEncoderId = obs_data_get_string(settings, "video_encoder");
    auto audioEncoderId = obs_data_get_string(settings, "audio_encoder");
    return recordingFormatAcceptsEncoder(name, recFormat, videoEncoderId) &&
           recordingFormatAcceptsEncoder(name, recFormat, audioEncoderId);
}

void BranchOutput::createAndStartRecordingOutput(obs_data_t *settings)
{
    outputMutex.checkHeld(__func__);
    checkUiThread(__func__);

    if (!videoEncoder) {
        return;
    }

    if (!validateRecordingFormat(settings)) {
        return;
    }

    auto recFormat = obs_data_get_string(settings, "rec_format");
    auto nativeMuxerOutputId = getNativeMuxerOutputId(recFormat);
    const char *outputId = nativeMuxerOutputId ? nativeMuxerOutputId : "ffmpeg_muxer";

    // Chapter markers are only available on native muxer outputs (mp4_output / mov_output)
    addChapterToRecordingEnabled = !!nativeMuxerOutputId;

    // Ensure base path exists
    OBSDataAutoRelease recordingSettings = createRecordingSettings(settings, true);
    if (!recordingSettings) {
        obs_log(LOG_ERROR, "%s: Recording settings creation failed (path unavailable?)", qUtf8Printable(name));
        return;
    }
    recordingOutput = obs_output_create(outputId, qUtf8Printable(name), recordingSettings, nullptr);
    if (!recordingOutput) {
        obs_log(LOG_ERROR, "%s: Recording output creation failed", qUtf8Printable(name));
        return;
    }

    size_t encIndex = 0;
    for (size_t i = 0; i < MAX_AUDIO_MIXES; i++) {
        auto audioContext = &audios[i];
        if (!audioContext->encoder || !audioContext->recording) {
            continue;
        }

        obs_output_set_audio_encoder(recordingOutput, audioContext->encoder, encIndex++);
    }

    if (!encIndex) {
        // No audio encoder -> fallback first available encoder
        for (size_t i = 0; i < MAX_AUDIO_MIXES; i++) {
            auto audioContext = &audios[i];
            if (audioContext->encoder) {
                obs_log(
                    LOG_WARNING, "%s: No audio encoder selected for recording, using track %d", qUtf8Printable(name),
                    i + 1
                );
                obs_output_set_audio_encoder(recordingOutput, audioContext->encoder, encIndex++);
                break;
            }
        }
        if (!encIndex) {
            obs_log(LOG_ERROR, "%s: No audio encoder for recording", qUtf8Printable(name));
            return;
        }
    }

    obs_output_set_video_encoder(recordingOutput, videoEncoder);

    // Start recording output
    if (obs_output_start(recordingOutput)) {
        recordingStartCount++;
        recordingBytesStartCount++;
        recordingActive = true;
        recordingPending = false;
        updateRunningOutputs();
        acquireInputShowing();
        obs_log(LOG_INFO, "%s: Starting recording output succeeded", qUtf8Printable(name));
    } else {
        obs_log(LOG_ERROR, "%s: Starting recording output failed", qUtf8Printable(name));
    }
}

void BranchOutput::stopRecordingOutput(bool pending)
{
    outputMutex.checkHeld(__func__);
    checkUiOrDestroyThread(__func__);

    if (recordingOutput) {
        if (recordingActive) {
            releaseInputShowing();
            obs_output_stop(recordingOutput);
        }
    }
    recordingOutput = nullptr;

    if (recordingActive) {
        recordingActive = false;
        obs_log(LOG_INFO, "%s: Stopping recording output succeeded", qUtf8Printable(name));
    }

    recordingPending = pending;
    recordingSettingsOverridden = false;
    addChapterToRecordingEnabled = false;
    splitRecordingEnabled = false;

    updateRunningOutputs();
}

// FIXME: libobs pauses the shared encoders, so a streaming or replay buffer started while the
// recording is paused gets no packets until the source returns. Suspend the recording first.
bool BranchOutput::pauseRecordingForCollapse()
{
    OutputLock locked(outputMutex);

    if (!recordingActive || !recordingOutput || recordingPending || countActiveStreamings() > 0) {
        return false;
    }
    // A recording paused by hand stays out of the pending state. libobs keeps the paused flag of an
    // output that stopped while paused, so only an active output counts.
    if (obs_output_active(recordingOutput) && obs_output_paused(recordingOutput)) {
        return false;
    }

    // libobs pauses the encoders, which the replay buffer shares, and a CPU encoder with a frame
    // rate divisor may never finish unpausing. For WHIP, see canPauseRecording().
    if (replayBufferActive || whipAudioEncoder ||
        (videoEncoder && obs_encoder_get_frame_rate_divisor(videoEncoder) > 1)) {
        obs_log(
            LOG_INFO, "%s: The source resolution is corrupted, Attempting suspend the recording output",
            qUtf8Printable(name)
        );
        stopRecordingOutput(true);
        return true;
    }

    if (obs_output_pause(recordingOutput, true)) {
        obs_log(
            LOG_INFO, "%s: The source resolution is corrupted, Attempting pause the recording output",
            qUtf8Printable(name)
        );
        recordingPending = true;
        updateRunningOutputs();
        return true;
    }

    obs_log(
        LOG_WARNING, "%s: Pausing the recording output for the collapsed source failed, Suspending it",
        qUtf8Printable(name)
    );
    stopRecordingOutput(true);
    return true;
}

void BranchOutput::suspendRecording()
{
    OutputLock locked(outputMutex);

    if (!recordingActive || recordingPending) {
        return;
    }
    stopRecordingOutput(true);
}

void BranchOutput::resumeCollapsedRecording()
{
    OutputLock locked(outputMutex);

    if (!recordingActive || !recordingOutput || !recordingPending) {
        return;
    }

    if (!obs_output_active(recordingOutput)) {
        obs_log(LOG_INFO, "%s: The recording output stopped while pending, Suspending it", qUtf8Printable(name));
        stopRecordingOutput(true);
        return;
    }

    if (obs_output_paused(recordingOutput)) {
        obs_output_pause(recordingOutput, false);
    }
    // Cleared even when not paused: an active recording left pending would hold every tick.
    recordingPending = false;
    updateRunningOutputs();
}

void BranchOutput::recreateSuspendedRecording(obs_data_t *settings)
{
    OutputLock locked(outputMutex);

    if (recordingActive || !recordingPending) {
        return;
    }
    createAndStartRecordingOutput(settings);
}

BranchOutput::RecordingSplitRequest BranchOutput::maintainRecordingOutput()
{
    RecordingSplitRequest split;
    OutputLock locked(outputMutex);

    bool recordingAlive = recordingOutput && obs_output_active(recordingOutput);

    if (recordingSettingsOverridden) {
        if (recordingActive && recordingAlive && obs_output_paused(recordingOutput)) {
            // Recording is paused and alive: keep flag, apply it on unpause
        } else if (recordingActive && recordingAlive && !hasRecordingWrittenSinceStart()) {
            // Apply once written: a stop or split before the first packet leaves an empty file
        } else {
            recordingSettingsOverridden = false;
            if (recordingActive) {
                if (recordingPending) {
                    // Recording is pending (source collapsed): stop output so it will be
                    // re-created with new settings when the source is uncollapsed.
                    obs_log(
                        LOG_INFO, "%s: Stopping recording output for settings override (pending)", qUtf8Printable(name)
                    );
                    stopRecordingOutput(true);
                } else if (canSplitRecording()) {
                    obs_log(LOG_INFO, "%s: Splitting recording for filename format change", qUtf8Printable(name));
                    // Kept raised until finishRecordingSplit() so that a concurrent override proc
                    // defers to the next tick.
                    recordingSettingsOverridden = true;
                    split.format = recordingFilenameFormatOverride;
                    split.output = obs_output_get_ref(recordingOutput);
                } else {
                    obs_log(LOG_INFO, "%s: Restarting recording for filename format change", qUtf8Printable(name));
                    restartRecordingOutput();
                }
            }
        }
    } else if (recordingActive && !recordingAlive) {
        if (recordingPending) {
            obs_log(LOG_INFO, "%s: The recording output stopped while pending, Suspending it", qUtf8Printable(name));
            stopRecordingOutput(true);
        } else {
            // FIXME: With no other output alive the tick skips its collapse check, so this restarts a
            // recording while the source is collapsed. Check the collapse before restarting.
            obs_log(LOG_INFO, "%s: Attempting reactivate the recording output", qUtf8Printable(name));
            restartRecordingOutput();
        }
    }

    return split;
}

void BranchOutput::finishRecordingSplit(const RecordingSplitRequest &request)
{
    if (!request.output) {
        return;
    }

    OutputLock locked(outputMutex);

    if (recordingOutput.Get() == request.output.Get() && recordingFilenameFormatOverride == request.format) {
        recordingSettingsOverridden = false;
    }
}

void BranchOutput::restartRecordingOutput()
{
    outputMutex.checkHeld(__func__);
    checkUiThread(__func__);

    // FIXME: The stop / start below run under the caller's outputMutex and can deadlock with a
    // script proc on the graphics thread. Stop and start after the caller releases it; see
    // https://github.com/OPENSPHERE-Inc/branch-output/issues/195.
    if (recordingActive && recordingOutput) {
        // Re-create recording settings with current override values
        auto applied = appliedSettings.get();
        OBSDataAutoRelease newSettings = createRecordingSettings(applied);
        if (newSettings) {
            obs_output_update(recordingOutput, newSettings);
        }

        // FIXME: An unconsumed split request and the paused flag of an output that stopped while
        // paused survive this stop / start, so the new run splits before its first packet and the
        // collapse check takes it for one paused by hand. Recreate the output object instead.
        obs_output_stop(recordingOutput);

        if (obs_output_start(recordingOutput)) {
            recordingStartCount++;
            // mp4_output / mov_output keep their byte count across stop / start
            if (!strcmp(obs_output_get_id(recordingOutput), "ffmpeg_muxer")) {
                recordingBytesStartCount++;
            }
        } else {
            obs_log(LOG_ERROR, "%s: Restart recording output failed", qUtf8Printable(name));
        }
    }
}

void BranchOutput::setRecordingUserEnabled(bool enabled)
{
    bool previous = recordingUserEnabled.exchange(enabled, std::memory_order_relaxed);
    if (previous != enabled) {
        emit outputUserEnabledChanged();
    }
}

bool BranchOutput::isRecordingEnabled(obs_data_t *settings)
{
    return obs_data_get_bool(settings, "stream_recording");
}

bool BranchOutput::isSplitRecordingEnabled(obs_data_t *settings)
{
    // Split mode will be disabled when some streamings are enabled.
    return isRecordingEnabled(settings) && !!strlen(obs_data_get_string(settings, "split_file"));
}

bool BranchOutput::canPauseRecording()
{
    outputMutex.checkHeld(__func__);

    // Pausing recording will be disabled when some streamings are active.
    // A pause shifts the timestamps of the shared video encoder but not those of the WHIP Opus encoder,
    // and libobs then drops every packet of a WHIP slot started later, so WHIP rules out any pause.
    return countActiveStreamings() == 0 && !recordingPending && !whipAudioEncoder;
}

bool BranchOutput::canAddChapterToRecording()
{
    outputMutex.checkHeld(__func__);

    return recordingActive && recordingOutput && addChapterToRecordingEnabled && !obs_output_paused(recordingOutput);
}

bool BranchOutput::hasRecordingWrittenSinceStart()
{
    outputMutex.checkHeld(__func__);

    // libobs counts a video packet before muxing it; 2 ensures the first keyframe has been muxed.
    return recordingOutput && obs_output_get_total_frames(recordingOutput) >= 2;
}

bool BranchOutput::canSplitRecording()
{
    outputMutex.checkHeld(__func__);

    // A split requested before the first packet corrupts the file, and one left unconsumed by
    // a stopped or restarting output carries over into its next run.
    return splitRecordingEnabled && recordingActive && recordingOutput && !recordingPending &&
           !recordingSettingsOverridden && obs_output_active(recordingOutput) && hasRecordingWrittenSinceStart();
}

bool BranchOutput::splitRecording()
{
    OBSOutputAutoRelease recordingOutputRef;

    {
        OutputLock locked(outputMutex);

        if (!canSplitRecording()) {
            return false;
        }
        recordingOutputRef = obs_output_get_ref(recordingOutput);
    }

    if (!recordingOutputRef) {
        return false;
    }
    return splitRecording(recordingOutputRef.Get());
}

// Precondition: caller must verify canSplitRecording() under outputMutex before acquiring a
// strong ref to output.
bool BranchOutput::splitRecording(obs_output_t *output)
{
    if (!output) {
        return false;
    }

    // Immitate obs_frontend_recording_split_file()
    proc_handler_t *ph = obs_output_get_proc_handler(output);
    uint8_t stack[128];
    calldata cd;
    calldata_init_fixed(&cd, stack, sizeof(stack));
    proc_handler_call(ph, "split_file", &cd);
    return calldata_bool(&cd, "split_file_enabled");
}

void BranchOutput::updateRecordingFormatAndSplit(obs_output_t *output, const QString &formatOverride)
{
    auto applied = appliedSettings.get();
    bool noSpace = obs_data_get_bool(applied, "no_space_filename");
    QString appliedFormat = resolveFilenameFormat(formatOverride, applied, "filename_formatting", noSpace);

    OBSDataAutoRelease settings = obs_data_create();
    obs_data_set_string(settings, "format", qUtf8Printable(appliedFormat));
    // FIXME: Updating a running output's settings races with the muxer's generate_filename() on
    // its packet thread. https://github.com/OPENSPHERE-Inc/branch-output/issues/195
    obs_output_update(output, settings);

    obs_log(LOG_INFO, "%s: Recording output format updated: %s", qUtf8Printable(name), qUtf8Printable(appliedFormat));

    splitRecording(output);
}

bool BranchOutput::pauseRecording()
{
    {
        OutputLock locked(outputMutex);

        if (!recordingActive || !recordingOutput || !canPauseRecording()) {
            return false;
        }

        if (obs_output_paused(recordingOutput)) {
            // Already paused
            return false;
        }

        obs_output_pause(recordingOutput, true);
        return true;
    }
}

bool BranchOutput::unpauseRecording()
{
    {
        OutputLock locked(outputMutex);

        // A recording paused for a collapsed source resumes only when the source uncollapses
        if (!recordingActive || !recordingOutput || recordingPending) {
            return false;
        }

        if (!obs_output_paused(recordingOutput)) {
            // Already unpaused
            return false;
        }

        obs_output_pause(recordingOutput, false);
        return true;
    }
}

bool BranchOutput::addChapterToRecording(QString chapterName)
{
    {
        OutputLock locked(outputMutex);

        if (!addChapterToRecordingEnabled || !recordingActive || !recordingOutput) {
            return false;
        }

        if (obs_output_paused(recordingOutput)) {
            // Can't add chapter when paused
            return false;
        }

        // Immitate obs_frontend_recording_add_chapter()
        proc_handler_t *ph = obs_output_get_proc_handler(recordingOutput);
        calldata cd;
        calldata_init(&cd);
        // Use current date-time when name is empty
        calldata_set_string(
            &cd, "chapter_name",
            chapterName.isEmpty() ? qUtf8Printable(QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss.zzz"))
                                  : qUtf8Printable(chapterName)
        );
        bool result = proc_handler_call(ph, "add_chapter", &cd);
        calldata_free(&cd);
        return result;
    }
}

void BranchOutput::onOverrideRecordingFilenameFormat(void *data, calldata_t *cd)
{
    auto filter = fromCallbackData(data);

    const char *format = calldata_string(cd, "format");
    OBSOutputAutoRelease recordingOutputRef;
    QString resolvedOverride;

    {
        OutputLock locked(filter->outputMutex);

        if (!format || !format[0]) {
            // Empty format -> clear override (revert to filter settings)
            filter->recordingFilenameFormatOverride.clear();
            obs_log(LOG_INFO, "%s: Recording filename format override cleared", qUtf8Printable(filter->name));
        } else {
            filter->recordingFilenameFormatOverride = QString(format);
            obs_log(LOG_INFO, "%s: Recording filename format override set to: %s", qUtf8Printable(filter->name), format);
        }

        // If recording is not active, just store the override for next start
        if (!filter->recordingActive || !filter->recordingOutput) {
            return;
        }

        // Recording is active
        if (filter->canSplitRecording()) {
            // Called under outputMutex; obs_output_update() runs after release
            // to avoid mixing outputMutex with libobs's internal source mutex.
            // FIXME: if the output is stopped or replaced between mutex release
            // and obs_output_update(), the update is a no-op and the override
            // is silently dropped.
            resolvedOverride = filter->recordingFilenameFormatOverride;
            recordingOutputRef = obs_output_get_ref(filter->recordingOutput);
        } else {
            // Delegate to intervalTimer: stop (if pending), split, or restart
            filter->recordingSettingsOverridden = true;
        }
    }

    if (recordingOutputRef) {
        filter->updateRecordingFormatAndSplit(recordingOutputRef, resolvedOverride);
    }
}

// Caller must call ensureInfrastructure() before this function to set up
// the view, video/audio encoders, and related infrastructure.
bool BranchOutput::createAndStartRecordingOutputChecked(obs_data_t *settings)
{
    outputMutex.checkHeld(__func__);

    if (!isRecordingEnabled(settings)) {
        return false;
    }
    if (recordingActive || recordingPending) {
        return true;
    }

    uint32_t sourceWidth;
    uint32_t sourceHeight;
    getSourceResolution(sourceWidth, sourceHeight);

    recordingPending = (sourceWidth == 0 || sourceHeight == 0) && hasFilterPipeline() &&
                       obs_data_get_bool(settings, "suspend_recording_when_source_collapsed");
    if (!recordingPending) {
        createAndStartRecordingOutput(settings);
    } else {
        updateRunningOutputs();
        obs_log(LOG_INFO, "%s: The recording output pending until source is uncollapsed", qUtf8Printable(name));
    }

    return recordingActive || recordingPending;
}

bool BranchOutput::startRecordingIndividual(obs_data_t *applied)
{
    {
        OutputLock locked(outputMutex);

        if (!validateRecordingFormat(applied)) {
            return false;
        }

        // ensureInfrastructure() may fail gracefully if the source is collapsed
        // (calculateCrop returns nullopt). This is acceptable — the interval timer
        // will retry on the next tick when the source becomes available.
        if (!ensureInfrastructure(applied)) {
            return false;
        }

        bool started = createAndStartRecordingOutputChecked(applied);
        if (!started) {
            releaseInfrastructureIfIdle();
        }
        return started;
    }
}

bool BranchOutput::stopRecordingIndividual()
{
    bool wasActive = false;

    {
        OutputLock locked(outputMutex);

        // Read shared state under lock to avoid data race on non-atomic booleans.
        wasActive = recordingActive || recordingPending;

        // stopRecordingOutput() clears recordingPending and recordingActive.
        // If recording was in pending state (source collapsed), this simply clears the
        // pending flag. releaseInfrastructureIfIdle() will then release shared resources
        // if no other outputs are active. Re-enabling recording later will go through
        // ensureInfrastructure() which will retry from a clean state.
        stopRecordingOutput();
        releaseInfrastructureIfIdle();
    }
    return wasActive;
}

void BranchOutput::onSplitRecordingFileHotkeyPressed(void *data, obs_hotkey_id, obs_hotkey *, bool pressed)
{
    if (!pressed) {
        return;
    }

    BranchOutput *filter = fromCallbackData(data);
    filter->splitRecording();
}

bool BranchOutput::onPauseRecordingHotkeyPressed(void *data, obs_hotkey_pair_id, obs_hotkey *, bool pressed)
{
    if (!pressed) {
        return false;
    }

    BranchOutput *filter = fromCallbackData(data);
    return filter->pauseRecording();
}

bool BranchOutput::onUnpauseRecordingHotkeyPressed(void *data, obs_hotkey_pair_id, obs_hotkey *, bool pressed)
{
    if (!pressed) {
        return false;
    }

    BranchOutput *filter = fromCallbackData(data);
    return filter->unpauseRecording();
}

void BranchOutput::onAddChapterToRecordingFileHotkeyPressed(void *data, obs_hotkey_id, obs_hotkey *, bool pressed)
{
    if (!pressed) {
        return;
    }

    BranchOutput *filter = fromCallbackData(data);
    filter->addChapterToRecording();
}

bool BranchOutput::onEnableRecordingHotkeyPressed(void *data, obs_hotkey_pair_id, obs_hotkey *, bool pressed)
{
    if (!pressed) {
        return false;
    }

    auto filter = fromCallbackData(data);
    if (!obs_source_enabled(filter->contextSource)) {
        return false;
    }

    if (filter->isRecordingUserEnabled()) {
        // Already enabled
        return false;
    }

    filter->setRecordingUserEnabled(true);

    return true;
}

bool BranchOutput::onDisableRecordingHotkeyPressed(void *data, obs_hotkey_pair_id, obs_hotkey *, bool pressed)
{
    if (!pressed) {
        return false;
    }

    auto filter = fromCallbackData(data);
    if (!obs_source_enabled(filter->contextSource)) {
        return false;
    }

    if (!filter->isRecordingUserEnabled()) {
        // Already disabled
        return false;
    }

    filter->setRecordingUserEnabled(false);

    return true;
}
