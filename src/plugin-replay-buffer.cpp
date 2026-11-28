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

#include <cstring>
#include <vector>

#include "plugin-support.h"
#include "branch-output.hpp"
#include "utils.hpp"

// Hotkey that obs-ffmpeg registers on every replay_buffer output in OBS 30.1 to 32.x.
static const char *const OBS_REPLAY_BUFFER_SAVE_HOTKEY_NAME = "ReplayBuffer.Save";

obs_data_t *BranchOutput::createReplayBufferSettings(obs_data_t *settings)
{
    auto replaySettings = obs_data_create();
    auto config = obs_frontend_get_profile_config();

    // Use replay buffer specific path settings
    auto useProfilePath = obs_data_get_bool(settings, "replay_buffer_use_profile_path");
    auto path = useProfilePath ? getProfileRecordingPath(config) : obs_data_get_string(settings, "replay_buffer_path");
    auto rbFormat = obs_data_get_string(settings, "replay_buffer_format");

    // Validate path
    if (!path || !path[0]) {
        obs_log(LOG_ERROR, "%s: Replay buffer path is not set", qUtf8Printable(name));
        obs_data_release(replaySettings);
        return nullptr;
    }

    // Create directory
    if (!ensureOutputDirectory(path)) {
        obs_log(LOG_ERROR, "%s: Failed to create replay buffer directory: %s", qUtf8Printable(name), path);
        obs_data_release(replaySettings);
        return nullptr;
    }

    bool noSpace = obs_data_get_bool(settings, "replay_buffer_no_space_filename");
    QString filenameFormat = resolveFilenameFormat(
        replayBufferFilenameFormatOverride, settings, "replay_buffer_filename_formatting", noSpace
    );

    obs_data_set_string(replaySettings, "directory", path);
    obs_data_set_string(replaySettings, "format", qUtf8Printable(filenameFormat));
    obs_data_set_string(replaySettings, "extension", qUtf8Printable(getFormatExt(rbFormat)));
    obs_data_set_bool(replaySettings, "allow_spaces", !noSpace);
    obs_data_set_int(replaySettings, "max_time_sec", obs_data_get_int(settings, "replay_buffer_duration"));
    obs_data_set_int(replaySettings, "max_size_mb", 0);

    // Fragmented MP4/MOV support
    bool isFragmented = strncmp(rbFormat, "fragmented", 10) == 0;
    if (isFragmented) {
        obs_data_set_string(replaySettings, "muxer_settings", "movflags=frag_keyframe+empty_moov+delay_moov");
    }

    return replaySettings;
}

void BranchOutput::createAndStartReplayBuffer(obs_data_t *settings, OBSWeakOutputAutoRelease &createdOutput)
{
    if (!videoEncoder) {
        return;
    }

    OBSDataAutoRelease rbSettings = createReplayBufferSettings(settings);
    if (!rbSettings) {
        obs_log(LOG_ERROR, "%s: Replay buffer settings creation failed", qUtf8Printable(name));
        return;
    }

    replayBufferOutput = obs_output_create("replay_buffer", qUtf8Printable(name), rbSettings, nullptr);
    if (!replayBufferOutput) {
        obs_log(LOG_ERROR, "%s: Replay buffer output creation failed", qUtf8Printable(name));
        return;
    }
    createdOutput = obs_output_get_weak_output(replayBufferOutput);

    // Bind audio encoders (same logic as recording)
    size_t encIndex = 0;
    for (size_t i = 0; i < MAX_AUDIO_MIXES; i++) {
        auto audioContext = &audios[i];
        if (!audioContext->encoder || !audioContext->recording) {
            continue;
        }

        obs_output_set_audio_encoder(replayBufferOutput, audioContext->encoder, encIndex++);
    }

    if (!encIndex) {
        // No audio encoder -> fallback first available encoder
        for (size_t i = 0; i < MAX_AUDIO_MIXES; i++) {
            auto audioContext = &audios[i];
            if (audioContext->encoder) {
                obs_log(
                    LOG_WARNING, "%s: No audio encoder selected for replay buffer, using track %d",
                    qUtf8Printable(name), i + 1
                );
                obs_output_set_audio_encoder(replayBufferOutput, audioContext->encoder, encIndex++);
                break;
            }
        }
        if (!encIndex) {
            obs_log(LOG_ERROR, "%s: No audio encoder for replay buffer", qUtf8Printable(name));
            return;
        }
    }

    obs_output_set_video_encoder(replayBufferOutput, videoEncoder);

    // Connect "saved" signal
    auto handler = obs_output_get_signal_handler(replayBufferOutput);
    replayBufferSavedSignal.Connect(handler, "saved", onReplayBufferSaved, toCallbackData());

    // Start replay buffer output
    if (obs_output_start(replayBufferOutput)) {
        replayBufferStartCount++;
        replayBufferActive = true;
        updateRunningOutputs();
        acquireInputShowing();
        obs_log(LOG_INFO, "%s: Starting replay buffer succeeded", qUtf8Printable(name));
    } else {
        obs_log(LOG_ERROR, "%s: Starting replay buffer failed", qUtf8Printable(name));
    }
}

void BranchOutput::stopReplayBufferOutput()
{
    pthread_mutex_lock(&outputMutex);
    {
        OBSMutexAutoUnlock locked(&outputMutex);

        if (replayBufferOutput) {
            if (replayBufferActive) {
                releaseInputShowing();
                obs_output_stop(replayBufferOutput);
            }
        }
        replayBufferSavedSignal.Disconnect();
        replayBufferOutput = nullptr;

        if (replayBufferActive) {
            replayBufferActive = false;
            obs_log(LOG_INFO, "%s: Stopping replay buffer succeeded", qUtf8Printable(name));
        }

        updateRunningOutputs();
    }
}

void BranchOutput::setReplayBufferUserEnabled(bool enabled)
{
    bool previous = replayBufferUserEnabled.exchange(enabled, std::memory_order_relaxed);
    if (previous != enabled) {
        emit outputUserEnabledChanged();
    }
}

bool BranchOutput::isReplayBufferEnabled(obs_data_t *settings)
{
    return obs_data_get_bool(settings, "replay_buffer");
}

bool BranchOutput::saveReplayBuffer()
{
    pthread_mutex_lock(&outputMutex);
    {
        OBSMutexAutoUnlock locked(&outputMutex);

        if (!replayBufferActive || !replayBufferOutput) {
            return false;
        }

        auto ph = obs_output_get_proc_handler(replayBufferOutput);
        calldata_t cd = {0};
        proc_handler_call(ph, "save", &cd);
        calldata_free(&cd);

        obs_log(LOG_INFO, "%s: Replay buffer save triggered", qUtf8Printable(name));
        return true;
    }
}

void BranchOutput::onReplayBufferSaved(void *data, calldata_t *)
{
    auto filter = fromCallbackData(data);
    obs_log(LOG_INFO, "%s: Replay buffer saved", qUtf8Printable(filter->name));
}

void BranchOutput::onOverrideReplayBufferFilenameFormat(void *data, calldata_t *cd)
{
    auto filter = fromCallbackData(data);

    const char *format = calldata_string(cd, "format");
    OBSOutputAutoRelease replayBufferOutputRef;
    QString resolvedOverride;
    bool needsFormatUpdate = false;

    pthread_mutex_lock(&filter->outputMutex);
    {
        OBSMutexAutoUnlock locked(&filter->outputMutex);

        if (!format || !format[0]) {
            // Empty format -> clear override (revert to filter settings)
            filter->replayBufferFilenameFormatOverride.clear();
            obs_log(LOG_INFO, "%s: Replay buffer filename format override cleared", qUtf8Printable(filter->name));
        } else {
            // Store the override for next output start
            filter->replayBufferFilenameFormatOverride = QString(format);
            obs_log(
                LOG_INFO, "%s: Replay buffer filename format override stored: %s", qUtf8Printable(filter->name), format
            );
        }

        if (filter->replayBufferActive && filter->replayBufferOutput) {
            // Called under outputMutex; obs_output_update() runs after release
            // to avoid mixing outputMutex with libobs's internal source mutex.
            // FIXME: if the output is stopped or replaced between mutex release
            // and obs_output_update(), the update is a no-op and the override
            // is silently dropped.
            resolvedOverride = filter->replayBufferFilenameFormatOverride;
            replayBufferOutputRef = obs_output_get_ref(filter->replayBufferOutput);
            needsFormatUpdate = (replayBufferOutputRef != nullptr);
        }
    }

    if (needsFormatUpdate) {
        auto applied = filter->appliedSettings.get();
        bool noSpace = obs_data_get_bool(applied, "replay_buffer_no_space_filename");
        QString appliedFormat =
            filter->resolveFilenameFormat(resolvedOverride, applied, "replay_buffer_filename_formatting", noSpace);

        OBSDataAutoRelease settings = obs_data_create();
        obs_data_set_string(settings, "format", qUtf8Printable(appliedFormat));
        obs_output_update(replayBufferOutputRef, settings);

        obs_log(
            LOG_INFO, "%s: Replay buffer filename format changed to: %s", qUtf8Printable(filter->name),
            qUtf8Printable(appliedFormat)
        );
    }
}

void BranchOutput::onSaveReplayBufferHotkeyPressed(void *data, obs_hotkey_id, obs_hotkey *, bool pressed)
{
    if (!pressed) {
        return;
    }

    auto filter = fromCallbackData(data);
    filter->saveReplayBuffer();
}

// Internal helper: caller must hold outputMutex.
// Caller must call ensureInfrastructure() before this function to set up
// the view, video/audio encoders, and related infrastructure.
bool BranchOutput::createAndStartReplayBufferChecked(obs_data_t *settings, OBSWeakOutputAutoRelease &createdOutput)
{
    if (!isReplayBufferEnabled(settings)) {
        return false;
    }
    if (replayBufferActive) {
        return true;
    }

    createAndStartReplayBuffer(settings, createdOutput);

    return replayBufferActive;
}

void BranchOutput::unregisterReplayBufferOutputHotkey(obs_weak_output_t *output)
{
    if (!output) {
        return;
    }

    struct UnregisterContext {
        obs_weak_output_t *output;
        size_t unregisteredCount;
    };
    UnregisterContext context{output, 0};

    obs_hotkey_update_atomic(
        [](void *param) {
            auto ctx = static_cast<UnregisterContext *>(param);

            struct EnumContext {
                obs_weak_output_t *output;
                std::vector<obs_hotkey_id> ids;
            };
            EnumContext enumContext{ctx->output, {}};

            obs_enum_hotkeys(
                [](void *data, obs_hotkey_id id, obs_hotkey_t *key) {
                    auto enumCtx = static_cast<EnumContext *>(data);
                    if (obs_hotkey_get_registerer_type(key) != OBS_HOTKEY_REGISTERER_OUTPUT) {
                        return true;
                    }
                    if (obs_hotkey_get_registerer(key) != enumCtx->output) {
                        return true;
                    }
                    auto hotkeyName = obs_hotkey_get_name(key);
                    if (hotkeyName && strcmp(hotkeyName, OBS_REPLAY_BUFFER_SAVE_HOTKEY_NAME) == 0) {
                        enumCtx->ids.push_back(id);
                    }
                    return true;
                },
                &enumContext
            );

            for (auto id : enumContext.ids) {
                obs_hotkey_unregister(id);
            }
            ctx->unregisteredCount = enumContext.ids.size();
        },
        &context
    );

    if (context.unregisteredCount > 0) {
        obs_log(
            LOG_DEBUG, "%s: Unregistered %zu hotkey(s) of the replay buffer output", qUtf8Printable(name),
            context.unregisteredCount
        );
    }
}

bool BranchOutput::startReplayBufferIndividual(obs_data_t *applied)
{
    bool started = false;
    OBSWeakOutputAutoRelease createdOutput;

    pthread_mutex_lock(&pluginMutex);
    {
        OBSMutexAutoUnlock pluginLocked(&pluginMutex);

        pthread_mutex_lock(&outputMutex);
        {
            OBSMutexAutoUnlock outputLocked(&outputMutex);

            if (!ensureInfrastructure(applied)) {
                return false;
            }

            started = createAndStartReplayBufferChecked(applied, createdOutput);
            if (!started) {
                releaseInfrastructureIfIdle();
            }
        }
    }

    unregisterReplayBufferOutputHotkey(createdOutput);
    return started;
}

bool BranchOutput::stopReplayBufferIndividual()
{
    bool wasActive = false;

    pthread_mutex_lock(&pluginMutex);
    {
        OBSMutexAutoUnlock pluginLocked(&pluginMutex);

        pthread_mutex_lock(&outputMutex);
        {
            OBSMutexAutoUnlock outputLocked(&outputMutex);

            // Read shared state under lock to avoid data race on non-atomic booleans.
            wasActive = replayBufferActive;

            stopReplayBufferOutput();
            releaseInfrastructureIfIdle();
        }
    }
    return wasActive;
}

bool BranchOutput::onEnableReplayBufferHotkeyPressed(void *data, obs_hotkey_pair_id, obs_hotkey *, bool pressed)
{
    if (!pressed) {
        return false;
    }

    auto filter = fromCallbackData(data);
    if (!obs_source_enabled(filter->contextSource)) {
        return false;
    }

    if (filter->isReplayBufferUserEnabled()) {
        // Already enabled
        return false;
    }

    filter->setReplayBufferUserEnabled(true);

    return true;
}

bool BranchOutput::onDisableReplayBufferHotkeyPressed(void *data, obs_hotkey_pair_id, obs_hotkey *, bool pressed)
{
    if (!pressed) {
        return false;
    }

    auto filter = fromCallbackData(data);
    if (!obs_source_enabled(filter->contextSource)) {
        return false;
    }

    if (!filter->isReplayBufferUserEnabled()) {
        // Already disabled
        return false;
    }

    filter->setReplayBufferUserEnabled(false);

    return true;
}
