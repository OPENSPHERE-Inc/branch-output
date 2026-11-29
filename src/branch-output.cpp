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

#include <algorithm>
#include <utility>

#include <QRegularExpression>

#include "audio/audio-capture.hpp"
#include "plugin-support.h"
#include "branch-output.hpp"
#include "utils.hpp"

static constexpr size_t CROP_KEY_COUNT = 4;
static const char *const RELATIVE_CROP_KEYS[CROP_KEY_COUNT] = {
    "crop_rel_top", "crop_rel_right", "crop_rel_bottom", "crop_rel_left"
};
static const char *const ABSOLUTE_CROP_KEYS[CROP_KEY_COUNT] = {
    "crop_abs_x", "crop_abs_y", "crop_abs_width", "crop_abs_height"
};

// Returns the first negative value's key of the selected crop type, or nullptr when there is none.
static const char *findNegativeCropKey(obs_data_t *settings)
{
    auto cropType = obs_data_get_string(settings, "crop_type");
    if (!cropType) {
        return nullptr;
    }

    const char *const *keys;
    if (!strcmp(cropType, "relative")) {
        keys = RELATIVE_CROP_KEYS;
    } else if (!strcmp(cropType, "absolute")) {
        keys = ABSOLUTE_CROP_KEYS;
    } else {
        return nullptr;
    }

    for (size_t i = 0; i < CROP_KEY_COUNT; i++) {
        if (obs_data_get_int(settings, keys[i]) < 0) {
            return keys[i];
        }
    }
    return nullptr;
}

static constexpr uint32_t RUNNING_RECORDING = 1u << 0;
static constexpr uint32_t RUNNING_REPLAY_BUFFER = 1u << 1;
static_assert(MAX_SERVICES + 2 <= 32, "runningOutputs holds one bit per output type");

static uint32_t runningStreamingBit(size_t index)
{
    return 1u << (index + 2);
}

// Returns the largest divisor of n that does not exceed limit, or 1 when no divisor above 1 does.
static uint32_t largestDivisorUpTo(uint32_t n, unsigned long long limit)
{
    uint32_t largest = 1;
    // Divisors pair up as (i, n / i) with i * i <= n, so this loops at most 65536 times.
    for (uint64_t i = 1; i * i <= n; i++) {
        if (n % i != 0) {
            continue;
        }
        if (n / i <= limit) {
            return (uint32_t)(n / i);
        }
        if (i <= limit) {
            largest = (uint32_t)i;
        }
    }
    return largest;
}

BranchOutput::BranchOutput(obs_data_t *settings, obs_source_t *source, QObject *parent)
    : QObject(parent),
      name(obs_source_get_name(source)),
      contextSource(source),
      initialized(false),
      recordingActive(false),
      recordingPending(false),
      outputGracefullyStopping(false),
      streamingIndividualStopping(false),
      recordingUserEnabled(obs_data_get_bool(settings, "recording_output_enabled")),
      replayBufferUserEnabled(obs_data_get_bool(settings, "replay_buffer_output_enabled")),
      recordingOutput(nullptr),
      videoEncoder(nullptr),
      videoOutput(nullptr),
      view(nullptr),
      infrastructureReady(false),
      videoOutputOwned(false),
      width(0),
      height(0),
      splitRecordingEnabled(false),
      addChapterToRecordingEnabled(false),
      toggleEnableHotkeyPairId(OBS_INVALID_HOTKEY_PAIR_ID),
      splitRecordingHotkeyId(OBS_INVALID_HOTKEY_ID),
      togglePauseRecordingHotkeyPairId(OBS_INVALID_HOTKEY_PAIR_ID),
      addChapterToRecordingHotkeyId(OBS_INVALID_HOTKEY_ID),
      recordingSettingsOverridden(false),
      replayBufferActive(false),
      saveReplayBufferHotkeyId(OBS_INVALID_HOTKEY_ID),
      enableAllStreamingHotkeyId(OBS_INVALID_HOTKEY_ID),
      disableAllStreamingHotkeyId(OBS_INVALID_HOTKEY_ID),
      toggleRecordingHotkeyPairId(OBS_INVALID_HOTKEY_PAIR_ID),
      toggleReplayBufferHotkeyPairId(OBS_INVALID_HOTKEY_PAIR_ID)
{
    // Per-stream user-enabled flags and hotkey IDs
    for (size_t i = 0; i < MAX_SERVICES; i++) {
        auto key = QString("streaming_output_enabled_%1").arg(i);
        streamingUserEnabled[i].store(obs_data_get_bool(settings, qUtf8Printable(key)), std::memory_order_relaxed);
        toggleStreamingServiceHotkeyPairIds[i] = OBS_INVALID_HOTKEY_PAIR_ID;
    }

    // Do not use memset
    for (size_t i = 0; i < MAX_AUDIO_MIXES; i++) {
        audios[i] = {0};
    }

    contextWeak = obs_source_get_weak_source(source);

    pthread_mutex_init_recursive(&outputMutex);
    pthread_mutex_init_recursive(&audioMutex);
}

BranchOutput::~BranchOutput()
{
    pthread_mutex_destroy(&outputMutex);
    pthread_mutex_destroy(&audioMutex);
}

void BranchOutput::initializeSettings(obs_data_t *settings, bool initialCreation, bool inheritRecentCrop)
{
    if (initialCreation) {
        // Maybe initial creation
        loadProfile(settings);
        loadRecently(settings, inheritRecentCrop);

        // Assit initial settings
        obs_data_set_bool(settings, "use_profile_recording_path", true);
    }

    hotkeyBindingsCache = obs_data_create();
    hotkeyCacheUuid = QString::fromUtf8(obs_source_get_uuid(contextSource));
    OBSDataAutoRelease savedHotkeyBindings = obs_data_get_obj(settings, HOTKEY_BINDINGS_KEY);
    if (savedHotkeyBindings) {
        obs_data_apply(hotkeyBindingsCache, savedHotkeyBindings);
    }
    hotkeyHarvestPending = !obs_data_has_user_value(settings, HOTKEY_BINDINGS_KEY);

    // Migrate audio_source schema
    auto audioSource = obs_data_get_string(settings, "audio_source");
    if (!strncmp(audioSource, "master_track_", strlen("master_track_"))) {
        // Separate out track number
        size_t trackNo = 0;
        sscanf(audioSource, "master_track_%zu", &trackNo);

        obs_data_set_string(settings, "audio_source", "master_track");
        obs_data_set_int(settings, "audio_track", trackNo);
    }

    // Migrate streaming_enabled (for pre-existing filters without this key)
    if (!obs_data_has_user_value(settings, "streaming_enabled")) {
        bool hasAnyServer = countEnabledStreamings(settings) > 0;
        obs_data_set_bool(settings, "streaming_enabled", hasAnyServer);
    }
    pinOutputLineup(settings);

    // FIXME: obs_save_source() / obs_source_duplicate() persist the live settings, so edits never
    // applied in the properties dialog arrive here and get published as applied. Store the
    // snapshot under a dedicated settings key in AppliedSettings::replace() and prefer it here; the
    // live object is shared with the properties view, so saveCallback() must not rewrite its keys.
    appliedSettings.replace(settings);

    // Fiter activate immediately when "server" or "stream_recording" or "replay_buffer" is exists.
    initialized = isStreamingGroupEnabled(settings) || obs_data_get_bool(settings, "stream_recording") ||
                  obs_data_get_bool(settings, "replay_buffer");

    // Register proc handlers for external script access. These handlers
    // live on contextSource and die with it. A well-behaved script acquires a
    // strong ref via obs_get_source_by_uuid() before calling; the weak-ref CAS
    // refuses to bump a count of 0, so the filter cannot be destroyed mid-call.
    // A misbehaving script that caches a proc_handler_t * past source release
    // and calls it without holding the strong ref triggers a UAF that the
    // plugin cannot prevent — that is a script-side bug.
    //
    // FIXME: libobs has no proc_handler_remove(). If it gains one, pair
    // unregistration with ~BranchOutput().
    proc_handler_t *ph = obs_source_get_proc_handler(contextSource);
    proc_handler_add(
        ph, "void override_replay_buffer_filename_format(in string format)", onOverrideReplayBufferFilenameFormat,
        toCallbackData()
    );
    proc_handler_add(
        ph, "void override_recording_filename_format(in string format)", onOverrideRecordingFilenameFormat,
        toCallbackData()
    );
}

// Discard in the properties dialog restores only the keys that had a user value when it opened,
// so the keys that decide which outputs run and where they stream keep their current value as a
// user value.
void BranchOutput::pinOutputLineup(obs_data_t *settings)
{
    auto pinBool = [settings](const char *key) {
        if (!obs_data_has_user_value(settings, key)) {
            obs_data_set_bool(settings, key, obs_data_get_bool(settings, key));
        }
    };
    auto pinString = [settings](const char *key) {
        if (!obs_data_has_user_value(settings, key)) {
            // Copied first: writing the user value can invalidate the returned pointer
            QByteArray value = obs_data_get_string(settings, key);
            obs_data_set_string(settings, key, value.constData());
        }
    };

    pinBool("streaming_enabled");
    pinBool("stream_recording");
    pinBool("replay_buffer");

    if (!obs_data_has_user_value(settings, "service_count")) {
        obs_data_set_int(settings, "service_count", obs_data_get_int(settings, "service_count"));
    }

    for (size_t i = 0; i < MAX_SERVICES; i++) {
        auto propNameFormat = getIndexedPropNameFormat(i);
        pinString(qUtf8Printable(propNameFormat.arg("server")));
        pinString(qUtf8Printable(propNameFormat.arg("key")));
        pinBool(qUtf8Printable(propNameFormat.arg("use_auth")));
        pinString(qUtf8Printable(propNameFormat.arg("username")));
        pinString(qUtf8Printable(propNameFormat.arg("password")));
    }
}

BranchOutput::AppliedSettings::AppliedSettings()
{
    pthread_mutex_init_recursive(&mutex);
}

BranchOutput::AppliedSettings::~AppliedSettings()
{
    pthread_mutex_destroy(&mutex);
}

// The live settings object keeps edits of the (deferred-update) properties dialog before
// Apply, so output start and configuration must read this copy instead.
void BranchOutput::AppliedSettings::replace(obs_data_t *settings)
{
    OBSDataAutoRelease copy = duplicateSettings(settings);

    pthread_mutex_lock(&mutex);
    {
        OBSMutexAutoUnlock locked(&mutex);
        std::swap(data, copy);
    }
    // "copy" now holds the previous snapshot and is released outside the lock.
}

OBSDataAutoRelease BranchOutput::AppliedSettings::get()
{
    pthread_mutex_lock(&mutex);
    OBSMutexAutoUnlock locked(&mutex);

    obs_data_addref(data);
    return OBSDataAutoRelease(data.Get());
}

// Caller must hold outputMutex.
// Idempotent: if infrastructure already exists, return true.
// On failure after partial resource creation, all resources are cleaned up
// so that the next call can retry from a clean state.
bool BranchOutput::ensureInfrastructure(obs_data_t *settings)
{
    // FIXME: obs_reset_video() frees the mix of videoOutput (the view's, or the main mix on the direct
    // path) while no encoder is connected (an output still connecting or reconnecting), leaving videoOutput
    // and the encoder dangling. Only a Program Output detects a reset, and only one that changed the video
    // settings, at the next timer tick (issue #216).
    if (infrastructureReady) {
        return true;
    }

    // Abort when obs initializing or filter disabled.
    if (!obs_initialized() || !obs_source_enabled(contextSource)) {
        obs_log(LOG_ERROR, "%s: Ignore unavailable filter", qUtf8Printable(name));
        return false;
    }

    if (!validateInput()) {
        return false;
    }

    // Mandatory parameters
    if (!isStreamingGroupEnabled(settings) && !isRecordingEnabled(settings) && !isReplayBufferEnabled(settings)) {
        obs_log(LOG_ERROR, "%s: Nothing to do", qUtf8Printable(name));
        return false;
    }

    bool blankWhenHidden = hasFilterPipeline() && obs_data_get_bool(settings, "blank_when_not_visible");
    bool muteWhenHidden = hasFilterPipeline() && obs_data_get_bool(settings, "mute_audio_when_blank");

    obs_video_info ovi = {0};
    if (!obs_get_video_info(&ovi)) {
        // Abort when no video situation
        obs_log(LOG_ERROR, "%s: No video", qUtf8Printable(name));
        return false;
    }

    // Determine video source type first to choose correct resolution source
    selectVideoInputMode(settings);

    // Resolve input resolution based on video source type
    // sourceWidth/sourceHeight represent the actual input resolution for this filter,
    // used both for video capture and for collapsed-source detection (recording pending).
    uint32_t sourceWidth;
    uint32_t sourceHeight;
    getSourceResolution(sourceWidth, sourceHeight);

    width = sourceWidth;
    height = sourceHeight;

    if (width == 0 || height == 0) {
        // Default to canvas size
        width = ovi.base_width;
        height = ovi.base_height;
    }

    warnInvalidVideoSettings(settings);

    // Treat 0x0 crop result as source collapse — abort silently so that
    // the interval timer can retry when the resolution becomes compatible.
    auto crop = calculateCrop(width, height, settings);
    if (!crop) {
        // Abort when crop produces invalid resolution (0x0)
        obs_log(LOG_DEBUG, "%s: Crop produces invalid resolution, treat as collapsed source", qUtf8Printable(name));
        return false;
    }

    determineOutputResolution(settings, &ovi, *crop);

    if (ovi.output_width == 0 || ovi.output_height == 0 || ovi.fps_den == 0 || ovi.fps_num == 0) {
        // Abort when invalid video parameters situation
        obs_log(LOG_DEBUG, "%s: Invalid video spec", qUtf8Printable(name));
        return false;
    }

    // Record which snapshot this infrastructure is built from.
    activeSettings = settings;

    //--- Open video output ---//
    if (!setupVideoInput(settings, &ovi, *crop)) {
        return false;
    }

    //--- Open audio output(s) ---//
    // Do not use memset
    for (size_t i = 0; i < MAX_AUDIO_MIXES; i++) {
        audios[i] = {0};
    }

    obs_audio_info ai = {0};
    if (!obs_get_audio_info(&ai)) {
        obs_log(LOG_ERROR, "%s: Failed to get audio info", qUtf8Printable(name));
        releaseInfrastructureIfIdle();
        return false;
    }

    if (obs_data_get_bool(settings, "custom_audio_source")) {
        // Apply custom audio source
        bool multitrack = obs_data_get_bool(settings, "multitrack_audio");

        for (size_t i = 0; i < MAX_AUDIO_MIXES; i++) {
            auto audioContext = &audios[i];
            if (!multitrack && i > 0) {
                // Signle track mode
                break;
            }

            size_t track = i + 1;
            auto propNameFormat = getIndexedPropNameFormat(track, 1);

            auto audioDest = obs_data_get_string(settings, qUtf8Printable(propNameFormat.arg("audio_dest")));
            audioContext->streaming = !strcmp(audioDest, "streaming") || !strcmp(audioDest, "both");
            audioContext->recording = !strcmp(audioDest, "recording") || !strcmp(audioDest, "both");

            auto audioSourceUuid = obs_data_get_string(settings, qUtf8Printable(propNameFormat.arg("audio_source")));
            if (!strcmp(audioSourceUuid, "disabled")) {
                // Disabled track
                obs_log(LOG_INFO, "%s: Track %d is disabled", qUtf8Printable(name), track);
                continue;

            } else if (!strcmp(audioSourceUuid, "no_audio")) {
                // Silence audio
                obs_log(LOG_INFO, "%s: Use silence for track %d (%s)", qUtf8Printable(name), track, audioDest);

                audioContext->capture =
                    new AudioCapture("Silence", ai.samples_per_sec, ai.speakers, AudioCapture::silenceCapture, this);
                audioContext->audio = audioContext->capture->getAudio();
                audioContext->name = audioContext->capture->getName();

            } else if (!strcmp(audioSourceUuid, "master_track")) {
                // Master audio
                auto masterTrack = obs_data_get_int(settings, qUtf8Printable(propNameFormat.arg("audio_track")));
                if (masterTrack < 1 || masterTrack > MAX_AUDIO_MIXES) {
                    obs_log(
                        LOG_ERROR, "%s: Invalid master audio track No.%d for track %d", qUtf8Printable(name),
                        masterTrack, track
                    );
                    releaseInfrastructureIfIdle();
                    return false;
                }
                obs_log(
                    LOG_INFO, "%s: Use master audio track No.%d for track %d (%s)", qUtf8Printable(name), masterTrack,
                    track, audioDest
                );

                if (blankWhenHidden && muteWhenHidden) {
                    audioContext->capture =
                        new MasterAudioCapture(masterTrack - 1, ai.samples_per_sec, ai.speakers, this);
                    audioContext->audio = audioContext->capture->getAudio();
                    audioContext->mixIndex = 0;
                    audioContext->name = audioContext->capture->getName();
                } else {
                    audioContext->mixIndex = masterTrack - 1;
                    audioContext->audio = obs_get_audio();
                    audioContext->name = QTStr("MasterTrack%1").arg(masterTrack);
                }

            } else if (!strcmp(audioSourceUuid, "filter")) {
                if (!hasFilterPipeline()) {
                    // Non-stopping error
                    obs_log(
                        LOG_WARNING, "%s: Ignore filter audio for track %d (%s)", qUtf8Printable(name), track, audioDest
                    );
                    continue;
                }

                // Filter pipline's audio
                obs_log(LOG_INFO, "%s: Use filter audio for track %d (%s)", qUtf8Printable(name), track, audioDest);

                audioContext->capture =
                    new FilterAudioCapture(qUtf8Printable(name), ai.samples_per_sec, ai.speakers, this);
                audioContext->audio = audioContext->capture->getAudio();
                audioContext->name = audioContext->capture->getName();

            } else {
                // Specific source's audio
                OBSSourceAutoRelease source = obs_get_source_by_uuid(audioSourceUuid);
                if (!source) {
                    // Non-stopping error
                    obs_log(
                        LOG_WARNING, "%s: Ignore audio source for track %d (%s)", qUtf8Printable(name), track, audioDest
                    );
                    continue;
                }

                // Use custom audio source
                obs_log(
                    LOG_INFO, "%s: Use %s audio for track %d", qUtf8Printable(name), obs_source_get_name(source), track
                );

                audioContext->capture = new SourceAudioCapture(source, ai.samples_per_sec, ai.speakers, this);
                audioContext->audio = audioContext->capture->getAudio();
                audioContext->name = audioContext->capture->getName();
            }

            if (!audioContext->audio) {
                obs_log(
                    LOG_ERROR, "%s: Audio creation failed for track %d (%s)", qUtf8Printable(name), track, audioDest
                );
                if (audioContext->capture) {
                    delete audioContext->capture;
                    audioContext->capture = nullptr;
                }
                releaseInfrastructureIfIdle();
                return false;
            }
        }
    } else {
        if (!setupDefaultAudio(ai)) {
            return false;
        }
    }

    //--- Setup video encoder ---//
    auto video_encoder_id = obs_data_get_string(settings, "video_encoder");

    // The encoder shares the settings object it is given and writes into it (get_defaults, migrations).
    // It gets the user values only: the default layer also holds the defaults of encoders selected
    // earlier in the properties, and the encoder sets its own defaults.
    OBSDataAutoRelease encoderSettings = obs_data_create();
    obs_data_apply(encoderSettings, settings);
    videoEncoder = obs_video_encoder_create(video_encoder_id, qUtf8Printable(name), encoderSettings, nullptr);
    if (!videoEncoder) {
        obs_log(LOG_ERROR, "%s: Video encoder creation failed", qUtf8Printable(name));
        releaseInfrastructureIfIdle();
        return false;
    }

    // Apply frame rate divisor
    long long requestedDivider = obs_data_get_int(settings, "fps_divider");
    if (requestedDivider > 1) {
        // fps_num must be evenly divisible by the divisor, which keeps a clean frame rate for both
        // integer (60, 30, 24) and NTSC (60000/1001, 30000/1001) source rates.
        uint32_t fpsDivider = largestDivisorUpTo(ovi.fps_num, (unsigned long long)requestedDivider);

        if (fpsDivider != requestedDivider) {
            obs_log(
                LOG_WARNING, "%s: Frame rate divider 1/%lld invalid for %u/%u fps, falling back to 1/%u",
                qUtf8Printable(name), requestedDivider, ovi.fps_num, ovi.fps_den, fpsDivider
            );
        }

        if (fpsDivider > 1) {
            if (!obs_encoder_set_frame_rate_divisor(videoEncoder, fpsDivider)) {
                obs_log(LOG_WARNING, "%s: Failed to set frame rate divisor to %u", qUtf8Printable(name), fpsDivider);
            } else {
                obs_log(LOG_INFO, "%s: Frame rate divisor set to 1/%u", qUtf8Printable(name), fpsDivider);
            }
        }
    }

    obs_encoder_set_scaled_size(videoEncoder, 0, 0); // No scaling
    obs_encoder_set_video(videoEncoder, videoOutput);

    //--- Setup audio encoder ---//
    auto audio_encoder_id = obs_data_get_string(settings, "audio_encoder");
    auto audio_bitrate = obs_data_get_int(settings, "audio_bitrate");
    OBSDataAutoRelease audio_encoder_settings = obs_encoder_defaults(audio_encoder_id);
    obs_data_set_int(audio_encoder_settings, "bitrate", audio_bitrate);

    for (size_t i = 0; i < MAX_AUDIO_MIXES; i++) {
        auto audioContext = &audios[i];
        if (!audioContext->audio) {
            continue;
        }

        audioContext->encoder = obs_audio_encoder_create(
            audio_encoder_id, qUtf8Printable(audioContext->name), audio_encoder_settings, audioContext->mixIndex,
            nullptr
        );
        if (!audioContext->encoder) {
            obs_log(LOG_ERROR, "%s: Audio encoder creation failed for track %d", qUtf8Printable(name), i + 1);
            releaseInfrastructureIfIdle();
            return false;
        }
        obs_encoder_set_audio(audioContext->encoder, audioContext->audio);
    }

    infrastructureReady = true;

    evaluateBlanking(settings);

    return true;
}

// Start every output type that is enabled in settings and toggled on in the status dock.
// In Individual interlock mode, only the types whose OBS counterpart output is active are started.
// Restart running outputs with restartOutput(): stopOutput() below stops reconnecting slots directly.
void BranchOutput::startOutput(obs_data_t *settings, int interlockType)
{
    // Force release references
    stopOutput();

    OBSWeakOutputAutoRelease createdReplayBuffer;

    pthread_mutex_lock(&outputMutex);
    {
        OBSMutexAutoUnlock locked(&outputMutex);

        // Abort if outputs already active
        if (countActiveStreamings() > 0 || recordingActive || replayBufferActive) {
            obs_log(LOG_ERROR, "%s: Ignore unavailable filter", qUtf8Printable(name));
            return;
        }

        bool streamingEligible = isStreamingGroupEnabled(settings) && isAnyStreamingUserEnabled(settings);
        bool recordingEligible = isRecordingEnabled(settings) && isRecordingUserEnabled();
        bool replayBufferEligible = isReplayBufferEnabled(settings) && isReplayBufferUserEnabled();
        if (interlockType == INTERLOCK_TYPE_INDIVIDUAL) {
            streamingEligible = streamingEligible && obs_frontend_streaming_active();
            recordingEligible = recordingEligible && obs_frontend_recording_active();
            replayBufferEligible = replayBufferEligible && obs_frontend_replay_buffer_active();
        }
        recordingEligible = recordingEligible && validateRecordingFormat(settings);

        // Skip infrastructure setup when no output type is eligible, so that interlock modes
        // like ALWAYS_ON do not rebuild and immediately tear down infrastructure every tick.
        if (!streamingEligible && !recordingEligible && !replayBufferEligible) {
            return;
        }

        if (!ensureInfrastructure(settings)) {
            return;
        }

        bool anyStarted = false;
        if (recordingEligible) {
            anyStarted |= createAndStartRecordingOutputChecked(settings);
        }
        if (replayBufferEligible) {
            anyStarted |= createAndStartReplayBufferChecked(settings, createdReplayBuffer);
        }
        if (streamingEligible) {
            anyStarted |= createAndStartStreamingOutputs(settings);
        }

        // Release infrastructure if all outputs failed to start
        if (!anyStarted) {
            releaseInfrastructureIfIdle();
        }
    }

    unregisterReplayBufferOutputHotkey(createdReplayBuffer);
}

void BranchOutput::loadProfile(obs_data_t *settings)
{
    obs_log(LOG_DEBUG, "Profile settings loading");

    auto config = obs_frontend_get_profile_config();

    const char *videoEncoderId;
    const char *audioEncoderId;
    uint64_t audioBitrate;

    if (isAdvancedMode(config)) {
        videoEncoderId = config_get_string(config, "AdvOut", "Encoder");
        audioEncoderId = config_get_string(config, "AdvOut", "AudioEncoder");
        audioBitrate = config_get_uint(config, "AdvOut", "FFABitrate");

        OBSString profilePath = obs_frontend_get_current_profile_path();
        auto encoderJsonPath = QString("%1/%2").arg(QString(profilePath)).arg("streamEncoder.json");
        OBSDataAutoRelease encoderSettings = obs_data_create_from_json_file(qUtf8Printable(encoderJsonPath));

        if (encoderSettings) {
            // Include video bitrate
            obs_data_apply(settings, encoderSettings);
        }

    } else {
        videoEncoderId = getSimpleVideoEncoder(config_get_string(config, "SimpleOutput", "StreamEncoder"));
        audioEncoderId = getSimpleAudioEncoder(config_get_string(config, "SimpleOutput", "StreamAudioEncoder"));
        audioBitrate = config_get_uint(config, "SimpleOutput", "ABitrate");

        auto videoBitrate = config_get_uint(config, "SimpleOutput", "VBitrate");
        obs_data_set_int(settings, "bitrate", videoBitrate);

        auto preset = config_get_string(config, "SimpleOutput", "Preset");
        obs_data_set_string(settings, "preset", preset);

        auto preset2 = config_get_string(config, "SimpleOutput", "NVENCPreset2");
        obs_data_set_string(settings, "preset2", preset2);
    }

    obs_data_set_string(settings, "audio_encoder", audioEncoderId);
    obs_data_set_string(settings, "video_encoder", videoEncoderId);
    obs_data_set_int(settings, "audio_bitrate", audioBitrate);

    obs_log(LOG_INFO, "Profile settings loaded");
}

void BranchOutput::loadRecently(obs_data_t *settings, bool inheritCrop)
{
    obs_log(LOG_DEBUG, "Recently settings loading");
    OBSString path = obs_module_get_config_path(obs_current_module(), RECENTLY_SETTINGS_JSON_NAME);
    OBSDataAutoRelease recently_settings = obs_data_create_from_json_file(path);

    if (recently_settings) {
        for (size_t i = 0; i < MAX_SERVICES; i++) {
            auto propNameFormat = getIndexedPropNameFormat(i);
            obs_data_erase(recently_settings, qUtf8Printable(propNameFormat.arg("server")));
            obs_data_erase(recently_settings, qUtf8Printable(propNameFormat.arg("key")));
            obs_data_erase(recently_settings, qUtf8Printable(propNameFormat.arg("use_auth")));
            obs_data_erase(recently_settings, qUtf8Printable(propNameFormat.arg("username")));
            obs_data_erase(recently_settings, qUtf8Printable(propNameFormat.arg("password")));
        }

        obs_data_erase(recently_settings, "stream_recording");
        obs_data_erase(recently_settings, "streaming_enabled");
        obs_data_erase(recently_settings, "replay_buffer");
        obs_data_erase(recently_settings, "custom_audio_source");
        obs_data_erase(recently_settings, "multitrack_audio");

        for (size_t n = 1; n <= MAX_AUDIO_MIXES; n++) {
            auto propNameFormat = getIndexedPropNameFormat(n, 1);
            obs_data_erase(recently_settings, qUtf8Printable(propNameFormat.arg("audio_source")));
            obs_data_erase(recently_settings, qUtf8Printable(propNameFormat.arg("audio_track")));
            obs_data_erase(recently_settings, qUtf8Printable(propNameFormat.arg("audio_dest")));
        }

        obs_data_erase(recently_settings, "resolution");
        obs_data_erase(recently_settings, "custom_width");
        obs_data_erase(recently_settings, "custom_height");
        obs_data_erase(recently_settings, "downscale_filter");
        obs_data_erase(recently_settings, "fps_divider");
        if (!inheritCrop) {
            obs_data_erase(recently_settings, "crop_type");
            obs_data_erase(recently_settings, "crop_rel_top");
            obs_data_erase(recently_settings, "crop_rel_right");
            obs_data_erase(recently_settings, "crop_rel_bottom");
            obs_data_erase(recently_settings, "crop_rel_left");
            obs_data_erase(recently_settings, "crop_abs_x");
            obs_data_erase(recently_settings, "crop_abs_y");
            obs_data_erase(recently_settings, "crop_abs_width");
            obs_data_erase(recently_settings, "crop_abs_height");
        }
        // Hotkey bindings are keyed by the owning filter's UUID and must not be inherited.
        obs_data_erase(recently_settings, HOTKEY_BINDINGS_KEY);
        obs_data_apply(settings, recently_settings);
    }

    obs_log(LOG_INFO, "Recently settings loaded");
}

// Caller must hold outputMutex.
// Releases shared infrastructure (view, encoders, audio) if all outputs are idle.
void BranchOutput::releaseInfrastructureIfIdle()
{
    // Only release if all outputs are stopped
    if (countActiveStreamings() > 0 || recordingActive || recordingPending || replayBufferActive) {
        return;
    }

    pthread_mutex_lock(&audioMutex);
    {
        OBSMutexAutoUnlock audioLocked(&audioMutex);

        for (size_t i = 0; i < MAX_AUDIO_MIXES; i++) {
            auto audioContext = &audios[i];

            // Close the audio_t (joins its worker thread) before releasing the
            // encoder. The worker may still be inside receive_audio() for this
            // encoder; the encoder (and its pause.mutex) must outlive that final
            // iteration, otherwise the worker unlocks a destroyed mutex.
            if (audioContext->capture) {
                delete audioContext->capture;
                audioContext->capture = nullptr;
            }

            // audio is a borrowed pointer (capture-owned or obs_get_audio());
            // clear it so it does not dangle until the next startOutput().
            audioContext->audio = nullptr;
            audioContext->encoder = nullptr;
        }
    }

    // Stop the private video_t (joins its worker thread) before releasing the encoder, for
    // the same reason as the audio_t above. obs_view_remove() only flags the mix for removal
    // on the graphics thread, so it is not a synchronization point.
    // An outdated video_t has been freed by obs_reset_video(); only video_output_stop() would touch it.
    // FIXME: This covers the raw worker of an owned video_t only. Neither the main video_t of the direct
    // path nor libobs' GPU encode thread (detached only by obs_encoder_stop()) can be stopped here, and
    // an output whose start is unresolved already reports obs_output_active() false. Resolve every
    // output's start before releasing infrastructure (issue #161).
    if (videoOutput && videoOutputOwned && !isVideoInputOutdated()) {
        video_output_stop(videoOutput);
    }

    videoEncoder = nullptr;

    // FIXME: The view keeps rendering the proxy source until its source is cleared below, after
    // FilterVideoCapture is destroyed here. Clear the view's source before this call.
    teardownVideoInput();

    if (view && videoOutputOwned) {
        obs_view_set_source(view, 0, nullptr);
        obs_view_remove(view);
    }

    view = nullptr;
    videoOutput = nullptr;
    videoOutputOwned = false;
    infrastructureReady = false;
}

void BranchOutput::stopOutput()
{
    pthread_mutex_lock(&outputMutex);
    {
        OBSMutexAutoUnlock locked(&outputMutex);

        stopRecordingOutput();
        stopReplayBufferOutput();

        for (size_t i = 0; i < MAX_SERVICES; i++) {
            stopStreamingOutput(i);
        }

        // Reset individual stopping flag so it does not persist across
        // full stop/restart cycles (e.g., filter eye-icon toggle while
        // streamingIndividualStopping is still true).
        streamingIndividualStopping = false;

        releaseInfrastructureIfIdle();
    }
}

bool BranchOutput::OutputTypes::anyStreaming() const
{
    for (size_t i = 0; i < MAX_SERVICES; i++) {
        if (streaming[i]) {
            return true;
        }
    }
    return false;
}

BranchOutput::OutputTypes BranchOutput::enabledOutputTypes(obs_data_t *settings)
{
    OutputTypes types;
    types.recording = isRecordingEnabled(settings);
    types.replayBuffer = isReplayBufferEnabled(settings);

    bool streamingGroupEnabled = isStreamingGroupEnabled(settings);
    for (size_t i = 0; i < MAX_SERVICES; i++) {
        types.streaming[i] = streamingGroupEnabled && isStreamingEnabled(settings, i);
    }
    return types;
}

BranchOutput::OutputTypes BranchOutput::runningOutputTypes() const
{
    auto mask = runningOutputs.load();

    OutputTypes types;
    types.recording = (mask & RUNNING_RECORDING) != 0;
    types.replayBuffer = (mask & RUNNING_REPLAY_BUFFER) != 0;
    for (size_t i = 0; i < MAX_SERVICES; i++) {
        types.streaming[i] = (mask & runningStreamingBit(i)) != 0;
    }
    return types;
}

BranchOutput::OutputTypes BranchOutput::listedOutputTypes(obs_data_t *settings)
{
    auto types = enabledOutputTypes(settings);
    auto running = runningOutputTypes();

    types.recording = types.recording || running.recording;
    types.replayBuffer = types.replayBuffer || running.replayBuffer;
    for (size_t i = 0; i < MAX_SERVICES; i++) {
        types.streaming[i] = types.streaming[i] || running.streaming[i];
    }
    return types;
}

void BranchOutput::updateRunningOutputs()
{
    uint32_t mask = 0;
    if (recordingActive || recordingPending) {
        mask |= RUNNING_RECORDING;
    }
    if (replayBufferActive) {
        mask |= RUNNING_REPLAY_BUFFER;
    }
    for (size_t i = 0; i < MAX_SERVICES; i++) {
        if (streamings[i].active) {
            mask |= runningStreamingBit(i);
        }
    }

    if (runningOutputs.exchange(mask) == mask) {
        return;
    }

    auto *dock = loadStatusDock();
    if (!dock) {
        return;
    }

    // Queues a copy of the member weak reference, never this: the call can run after info.destroy.
    OBSWeakSource weak = contextWeak.Get();
    QMetaObject::invokeMethod(
        dock, [weak]() { onRunningOutputsChanged(weak); }, Qt::QueuedConnection
    );
}

void BranchOutput::onRunningOutputsChanged(obs_weak_source_t *weak)
{
    // The strong reference keeps info.destroy from running until the resync has finished.
    OBSSourceAutoRelease source = obs_weak_source_get_source(weak);
    if (!source) {
        return;
    }
    auto *output = fromCallbackData(obs_obj_get_data(source));
    if (!output) {
        return;
    }

    output->syncHotkeys(nullptr);

    if (auto *dock = loadStatusDock()) {
        dock->syncOutputRows(weak);
    }
}

// Stop the running outputs gracefully, then start the enabled ones from the latest applied settings.
// Stops nothing while a reconnecting slot awaits its reconnect timeout; a later tick retries.
void BranchOutput::restartOutput(int interlockType)
{
    if (countActiveStreamings() > 0 || recordingActive || recordingPending || replayBufferActive) {
        pthread_mutex_lock(&pluginMutex);
        {
            OBSMutexAutoUnlock pluginLocked(&pluginMutex);

            pthread_mutex_lock(&outputMutex);
            {
                OBSMutexAutoUnlock outputLocked(&outputMutex);

                if (someStreamingsAwaitingReconnectTimeout()) {
                    return;
                }

                // Latch "stopping" so that the graceful stop below stops the reconnecting slots in this tick.
                for (size_t i = 0; i < MAX_SERVICES; i++) {
                    if (streamings[i].active && streamings[i].output && obs_output_reconnecting(streamings[i].output)) {
                        streamings[i].stopping = true;
                    }
                }

                // FIXME: obs_output_stop() on a reconnecting slot can join its connect thread, blocking the UI
                // thread under these locks, as in onIntervalTimerTimeout(). Needs a bounded / non-joining stop.
                stopOutputGracefully();
            }
        }
        if (outputGracefullyStopping) {
            return;
        }
    }

    auto applied = appliedSettings.get();
    if (isStreamingGroupEnabled(applied) || isRecordingEnabled(applied) || isReplayBufferEnabled(applied)) {
        startOutput(applied, interlockType);
    }
}

void BranchOutput::setAudioCapturesActive(bool active)
{
    pthread_mutex_lock(&audioMutex);
    {
        OBSMutexAutoUnlock locked(&audioMutex);

        for (size_t i = 0; i < MAX_AUDIO_MIXES; i++) {
            auto audioContext = &audios[i];
            if (audioContext->capture) {
                audioContext->capture->setActive(active);
            }
        }
    }
}

void BranchOutput::saveCallback(obs_data_t *settings)
{
    for (size_t i = 0; i < MAX_SERVICES; i++) {
        auto key = QString("streaming_output_enabled_%1").arg(i);
        obs_data_set_bool(settings, qUtf8Printable(key), isStreamingUserEnabled(i));
    }
    obs_data_set_bool(settings, "recording_output_enabled", isRecordingUserEnabled());
    obs_data_set_bool(settings, "replay_buffer_output_enabled", isReplayBufferUserEnabled());

    snapshotHotkeyBindings(settings);
}

// Controlling output status here.
// Start / Stop should only heppen in this function as possible because rapid manipulation caused crash easily.
// NOTE: Becareful this function is called so offen.
void BranchOutput::onIntervalTimerTimeout()
{
    // Block output initiation until filter is active.
    if (!initialized) {
        return;
    }

    if (outputGracefullyStopping) {
        stopOutputGracefully();
        return;
    }

    auto *dock = loadStatusDock();
    auto interlockType = dock ? dock->getInterlockType() : INTERLOCK_TYPE_ALWAYS_ON;
    auto sourceEnabled = obs_source_enabled(contextSource);
    auto streamingActive = countActiveStreamings() > 0;

    if (!streamingActive && !recordingActive && !recordingPending && !replayBufferActive) {
        // Evaluate start condition
        if (!isInputAvailable()) {
            // Ignore when source in no longer exists in frontend
            return;
        }

        if (sourceEnabled) {
            // Check interlock condition
            if (interlockType == INTERLOCK_TYPE_ALWAYS_OFF) {
                // Never start output
            } else if (interlockType == INTERLOCK_TYPE_STREAMING) {
                if (obs_frontend_streaming_active()) {
                    restartOutput(interlockType);
                    return;
                }
            } else if (interlockType == INTERLOCK_TYPE_RECORDING) {
                if (obs_frontend_recording_active()) {
                    restartOutput(interlockType);
                    return;
                }
            } else if (interlockType == INTERLOCK_TYPE_STREAMING_RECORDING) {
                if (obs_frontend_streaming_active() || obs_frontend_recording_active()) {
                    restartOutput(interlockType);
                    return;
                }
            } else if (interlockType == INTERLOCK_TYPE_VIRTUAL_CAM) {
                if (obs_frontend_virtualcam_active()) {
                    restartOutput(interlockType);
                    return;
                }
            } else if (interlockType == INTERLOCK_TYPE_REPLAY_BUFFER) {
                if (obs_frontend_replay_buffer_active()) {
                    restartOutput(interlockType);
                    return;
                }
            } else if (interlockType == INTERLOCK_TYPE_INDIVIDUAL) {
                // Individual start: follow OBS frontend state per output type.
                // Check both the user toggle (dock checkbox) and the filter setting
                // (whether the output type is configured) to avoid blocking subsequent
                // outputs when an unconfigured type matches first.
                auto applied = appliedSettings.get();
                bool anyStarted = false;
                if (isAnyStreamingUserEnabled(applied) && obs_frontend_streaming_active() &&
                    isStreamingGroupEnabled(applied)) {
                    anyStarted |= startStreamingIndividual(applied);
                }
                if (isRecordingUserEnabled() && obs_frontend_recording_active() && isRecordingEnabled(applied)) {
                    anyStarted |= startRecordingIndividual(applied);
                }
                if (isReplayBufferUserEnabled() && obs_frontend_replay_buffer_active() &&
                    isReplayBufferEnabled(applied)) {
                    anyStarted |= startReplayBufferIndividual(applied);
                }
                if (anyStarted) {
                    return;
                }
            } else {
                restartOutput(interlockType);
                return;
            }
        }

    } else {
        // Evaluate stop or restart condition
        auto streamingAlive = countAliveStreamings() > 0;
        auto recordingAlive = recordingOutput && obs_output_active(recordingOutput);

        if (sourceEnabled) {
            if (someStreamingsStarting()) {
                return;
            }

            // One snapshot per tick: every read below, the restart check and the individual start
            // helpers use the same copy, except that a tick deferring the restart monitors the input
            // with activeSettings. restartOutput() starts from the latest snapshot instead.
            auto applied = appliedSettings.get();
            obs_data_t *settings = applied;

            // Must run before anything below reuses the infrastructure. The stop is graceful because a
            // streaming slot is usually reconnecting here; a later idle tick rebuilds the infrastructure.
            bool videoInputOutdated;
            pthread_mutex_lock(&outputMutex);
            {
                OBSMutexAutoUnlock outputLocked(&outputMutex);
                videoInputOutdated = isVideoInputOutdated();
            }
            if (videoInputOutdated) {
                obs_log(LOG_INFO, "%s: OBS video settings changed, Attempting restart", qUtf8Printable(name));
                stopOutputGracefully();
                return;
            }

            // Start all eligible streaming slots as a single output group.
            // Returns true if any slot was started.
            // Guarded by streamingIndividualStopping to prevent starting slots while
            // a graceful stop is still in progress.
            auto startEligibleStreamings = [&]() -> bool {
                if (streamingIndividualStopping) {
                    return false;
                }
                bool anyStarted = false;
                for (size_t i = 0; i < MAX_SERVICES; i++) {
                    if (isStreamingUserEnabled(i) && !streamings[i].active && isStreamingEnabled(settings, i) &&
                        isStreamingGroupEnabled(settings)) {
                        if (startSingleStreamingIndividual(settings, i)) {
                            anyStarted = true;
                        }
                    }
                }
                return anyStarted;
            };

            // Decide the restart before any start below: an individual start reuses the running
            // infrastructure, which leaves activeSettings at the snapshot it was built from.
            OBSData builtSettings;
            bool settingsChanged;
            pthread_mutex_lock(&outputMutex);
            {
                OBSMutexAutoUnlock outputLocked(&outputMutex);
                builtSettings = activeSettings;
                settingsChanged = builtSettings.Get() != applied.Get();
            }

            // Check interlock condition
            if (interlockType == INTERLOCK_TYPE_ALWAYS_OFF) {
                // Always OFF: Stop output immediately
                stopOutputGracefully();
                return;
            } else if (interlockType == INTERLOCK_TYPE_STREAMING) {
                if (!obs_frontend_streaming_active()) {
                    // Stop output when streaming is not active
                    stopOutputGracefully();
                    return;
                }
            } else if (interlockType == INTERLOCK_TYPE_RECORDING) {
                if (!obs_frontend_recording_active()) {
                    // Stop output when recording is not active
                    stopOutputGracefully();
                    return;
                }
            } else if (interlockType == INTERLOCK_TYPE_STREAMING_RECORDING) {
                if (!obs_frontend_streaming_active() && !obs_frontend_recording_active()) {
                    // Stop output when streaming and recording are not active
                    stopOutputGracefully();
                    return;
                }
            } else if (interlockType == INTERLOCK_TYPE_VIRTUAL_CAM) {
                if (!obs_frontend_virtualcam_active()) {
                    // Stop output when virtual cam is not active
                    stopOutputGracefully();
                    return;
                }
            } else if (interlockType == INTERLOCK_TYPE_REPLAY_BUFFER) {
                if (!obs_frontend_replay_buffer_active()) {
                    // Stop output when replay buffer is not active
                    stopOutputGracefully();
                    return;
                }
            } else if (interlockType == INTERLOCK_TYPE_INDIVIDUAL) {
                // Individual stop: follow OBS frontend state per output type.
                // Only checks the OBS frontend state here; user toggle (per-output checkbox)
                // is handled separately in the common per-output toggle block below.
                bool anyStopped = false;
                if (!obs_frontend_streaming_active() && streamingActive) {
                    anyStopped |= stopStreamingIndividual();
                }
                if (!obs_frontend_recording_active() && (recordingActive || recordingPending)) {
                    anyStopped |= stopRecordingIndividual();
                }
                if (!obs_frontend_replay_buffer_active() && replayBufferActive) {
                    anyStopped |= stopReplayBufferIndividual();
                }
                if (anyStopped) {
                    return;
                }

                // Individual start for additional outputs while some are already active.
                if (!settingsChanged) {
                    bool anyStarted = false;
                    if (obs_frontend_streaming_active()) {
                        anyStarted |= startEligibleStreamings();
                    }
                    if (isRecordingUserEnabled() && obs_frontend_recording_active() && !recordingActive &&
                        !recordingPending && isRecordingEnabled(settings)) {
                        anyStarted |= startRecordingIndividual(settings);
                    }
                    if (isReplayBufferUserEnabled() && obs_frontend_replay_buffer_active() && !replayBufferActive &&
                        isReplayBufferEnabled(settings)) {
                        anyStarted |= startReplayBufferIndividual(settings);
                    }
                    if (anyStarted) {
                        return;
                    }
                }
            }

            // Per-output toggle check (all interlock modes including non-Individual)
            // Users can explicitly enable/disable each output type (streaming, recording,
            // replay buffer) via the status dock's output column checkbox, regardless of
            // the current interlock mode. This allows, for example, stopping recording
            // while keeping streaming active even in "Always ON" mode.
            // Only one start/stop per tick to avoid crash from rapid state transitions.
            // Streaming slots are treated as a single output group.
            {
                bool anyStopped = false;
                for (size_t i = 0; i < MAX_SERVICES; i++) {
                    if (!isStreamingUserEnabled(i) && streamings[i].active) {
                        anyStopped |= stopSingleStreamingIndividual(i);
                    }
                }
                if (!isRecordingUserEnabled() && (recordingActive || recordingPending)) {
                    anyStopped |= stopRecordingIndividual();
                }
                if (!isReplayBufferUserEnabled() && replayBufferActive) {
                    anyStopped |= stopReplayBufferIndividual();
                }
                if (anyStopped) {
                    return;
                }
            }

            // Retry graceful streaming stop if still in progress.
            // Placed after per-output toggle stops so recording/replay buffer stops
            // are not blocked during streaming graceful stop.
            if (streamingIndividualStopping) {
                stopStreamingIndividual();
                return;
            }

            bool restartDeferred = settingsChanged && someStreamingsAwaitingReconnectTimeout();
            // The running outputs stay built from activeSettings until the restart, so a blanking, audio
            // muting, or crop change applied meanwhile takes effect only at the restart. A collapse
            // meanwhile does not suspend the recording, and an uncollapse does not re-create a suspended
            // one: the restart would cut a re-created recording short, and only a re-creation undoes a
            // suspension.
            if (restartDeferred) {
                settings = builtSettings;
            }
            if (settingsChanged && !restartDeferred) {
                // Settings has been changed
                obs_log(LOG_INFO, "%s: Settings change detected, Attempting restart", qUtf8Printable(name));
                restartOutput(interlockType);
                return;
            }

            if (!restartDeferred && interlockType != INTERLOCK_TYPE_INDIVIDUAL) {
                // Per-output toggle re-enable check. The interlock checks above have returned unless
                // the interlock condition holds, so no recheck is needed here.
                bool anyStarted = false;
                anyStarted |= startEligibleStreamings();
                if (isRecordingUserEnabled() && !recordingActive && !recordingPending && isRecordingEnabled(settings)) {
                    anyStarted |= startRecordingIndividual(settings);
                }
                if (isReplayBufferUserEnabled() && !replayBufferActive && isReplayBufferEnabled(settings)) {
                    anyStarted |= startReplayBufferIndividual(settings);
                }
                if (anyStarted) {
                    return;
                }
            }

            if (streamingAlive || recordingAlive || recordingPending || replayBufferActive) {
                // Monitoring source
                // Resolve input resolution based on video source type
                uint32_t sourceWidth;
                uint32_t sourceHeight;
                getSourceResolution(sourceWidth, sourceHeight);

                if (!isInputAvailable()) {
                    // Stop output when source had been removed
                    stopOutputGracefully();
                    return;
                }

                bool inputHidden = evaluateBlanking(settings);

                // When blanking because the source is not visible, some sources report unstable base sizes.
                // Avoid restart storms while hidden; resolution will be re-evaluated when visible again.
                bool skipResolutionRestart = inputHidden;

                if (!skipResolutionRestart && (width != sourceWidth || height != sourceHeight)) {
                    // Source resolution was changed
                    bool sourceCollapsed = (sourceWidth == 0 || sourceHeight == 0);
                    bool cropCollapse = !calculateCrop(sourceWidth, sourceHeight, settings);

                    if (!sourceCollapsed && !cropCollapse) {
                        if (!obs_data_get_bool(settings, "keep_output_base_resolution")) {
                            if (someStreamingsAwaitingReconnectTimeout()) {
                                return;
                            }
                            // Restart output when source resolution was changed.
                            obs_log(
                                LOG_INFO, "%s: Source resolution change detected, Attempting restart",
                                qUtf8Printable(name)
                            );
                            restartOutput(interlockType);
                            return;
                        }
                    } else {
                        // The source is collapsed or crop would produce 0x0
                        if (!recordingPending && recordingActive && hasFilterPipeline() &&
                            obs_data_get_bool(settings, "suspend_recording_when_source_collapsed")) {
                            if (!streamingActive) {
                                // Recording only -> Pause the recording
                                if (!obs_output_paused(recordingOutput)) {
                                    // Don't pause when already paused manually
                                    obs_log(
                                        LOG_INFO,
                                        "%s: The source resolution is corrupted, Attempting pause the recording output",
                                        qUtf8Printable(name)
                                    );
                                    pauseRecording();
                                    recordingPending = true;
                                    return;
                                }
                            } else if (!restartDeferred) {
                                // There are some streamings -> Suspend recording output
                                obs_log(
                                    LOG_INFO,
                                    "%s: The source resolution is corrupted, Attempting suspend the recording output",
                                    qUtf8Printable(name)
                                );
                                stopRecordingOutput(true);
                                return;
                            }
                        } else {
                            // Ignore source collapse
                        }
                    }
                }

                if (recordingPending && sourceWidth > 0 && sourceHeight > 0 &&
                    !!calculateCrop(sourceWidth, sourceHeight, settings)) {
                    // Source is uncollapsed
                    // When recording output was pending
                    if (recordingActive) {
                        // If the recording output has already been created
                        // Unpause recording
                        obs_log(LOG_INFO, "%s: Attempting unpause the recording output", qUtf8Printable(name));
                        unpauseRecording();
                        return;
                    } else if (!restartDeferred) {
                        // If the output has not yet been created.
                        // Create and start recording when recording output was pending.
                        obs_log(LOG_INFO, "%s: Attempting resume the recording output", qUtf8Printable(name));
                        pthread_mutex_lock(&outputMutex);
                        {
                            OBSMutexAutoUnlock outputLocked(&outputMutex);
                            createAndStartRecordingOutput(settings);
                        }
                        return;
                    }
                }
            }

            if (restartDeferred) {
                return;
            }

            OBSOutputAutoRelease splitOutputRef;
            QString splitFormatOverride;

            pthread_mutex_lock(&outputMutex);
            {
                OBSMutexAutoUnlock outputLocked(&outputMutex);

                if (recordingSettingsOverridden) {
                    if (recordingActive && recordingAlive && recordingOutput && obs_output_paused(recordingOutput)) {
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
                                    LOG_INFO, "%s: Stopping recording output for settings override (pending)",
                                    qUtf8Printable(name)
                                );
                                stopRecordingOutput(true);
                            } else if (canSplitRecording()) {
                                obs_log(
                                    LOG_INFO, "%s: Splitting recording for filename format change", qUtf8Printable(name)
                                );
                                // Keep raised until applied below so that a concurrent override
                                // proc defers to the next tick.
                                recordingSettingsOverridden = true;
                                splitFormatOverride = recordingFilenameFormatOverride;
                                splitOutputRef = obs_output_get_ref(recordingOutput);
                            } else {
                                obs_log(
                                    LOG_INFO, "%s: Restarting recording for filename format change",
                                    qUtf8Printable(name)
                                );
                                restartRecordingOutput();
                            }
                        }
                    }
                } else if (recordingActive && !recordingAlive) {
                    // Restart recording
                    obs_log(LOG_INFO, "%s: Attempting reactivate the recording output", qUtf8Printable(name));
                    restartRecordingOutput();
                }
            }

            if (splitOutputRef) {
                updateRecordingFormatAndSplit(splitOutputRef, splitFormatOverride);

                pthread_mutex_lock(&outputMutex);
                {
                    OBSMutexAutoUnlock outputLocked(&outputMutex);

                    if (recordingOutput.Get() == splitOutputRef.Get() &&
                        recordingFilenameFormatOverride == splitFormatOverride) {
                        recordingSettingsOverridden = false;
                    }
                }
            }

            // Guard per-slot streamings[i].output access against concurrent nulling in
            // stopStreamingOutput() / releaseInfrastructureIfIdle(). Lock order:
            // pluginMutex -> outputMutex (matches stopOutputGracefully() and the
            // Individual stop functions). Inner calls re-enter these recursive mutexes.
            pthread_mutex_lock(&pluginMutex);
            {
                OBSMutexAutoUnlock pluginLocked(&pluginMutex);

                pthread_mutex_lock(&outputMutex);
                {
                    OBSMutexAutoUnlock outputLocked(&outputMutex);

                    for (size_t i = 0; i < MAX_SERVICES; i++) {
                        if (!streamings[i].active || !streamings[i].output) {
                            continue;
                        }
                        if (!obs_output_active(streamings[i].output) &&
                            !obs_output_reconnecting(streamings[i].output)) {
                            // Restart streaming
                            obs_log(
                                LOG_INFO, "%s (%zu): Attempting reactivate the streaming output", qUtf8Printable(name),
                                i
                            );
                            reconnectStreamingOutput(i);
                        } else if (obs_output_reconnecting(streamings[i].output) && reconnectStallDetected(i)) {
                            // OBS internal reconnect is stalled (TCP connect or RTMP handshake hung
                            // with no progress). obs_output_stop() must not be called directly while
                            // reconnecting (crashes OBS), so route recovery through the crash-safe
                            // graceful stop path. This only stops the slot; restart is performed by
                            // a later tick's startEligibleStreamings(). Limit to one slot per tick
                            // to avoid rapid state transitions.
                            obs_log(
                                LOG_WARNING, "%s (%zu): Reconnect stalled, forcing graceful restart",
                                qUtf8Printable(name), i
                            );
                            // Latch "stopping" first so the graceful stop path evaluates its
                            // reconnect-timeout gate in this tick instead of only latching. A
                            // detected stall implies reconnectAttemptingTimedOut(), so the gate is
                            // open.
                            streamings[i].stopping = true;
                            // FIXME: obs_output_stop() on a reconnecting output reaches the output
                            // implementation's stop callback, which joins the in-flight connect
                            // thread (rtmp_stream_stop() -> pthread_join(connect_thread)) with no
                            // bound other than the OS connect / handshake timeout, blocking this
                            // timer thread while pluginMutex and outputMutex are held. libobs' own
                            // reconnect-thread join is not the blocker; reconnect_stop_event
                            // releases it. Root-cause fix (bounded / non-joining stop) needs a
                            // separate PR.
                            stopSingleStreamingIndividual(i);
                            if (streamings[i].active) {
                                // The gate stayed closed: reconnectAttemptingAt changed after
                                // detection, because the attempt moved on to the next retry or the
                                // reconnect is succeeding. Nothing retries this stop, so do not
                                // leave the latch behind.
                                streamings[i].stopping = false;
                                obs_log(
                                    LOG_DEBUG, "%s (%zu): Reconnect moved on, stall stop canceled",
                                    qUtf8Printable(name), i
                                );
                            }
                            return;
                        }
                    }
                }
            }

        } else {
            if (streamingActive || recordingActive || recordingPending || replayBufferActive) {
                // Clicked filter's "Eye" icon (Hide)
                stopOutputGracefully();
                return;
            }
        }
    }
}

void BranchOutput::stopOutputGracefully()
{
    outputGracefullyStopping = true;

    // Lock out other output thread to prevent crash.
    // Lock order: pluginMutex -> outputMutex (consistent with stopOutput() and Individual stop functions).
    pthread_mutex_lock(&pluginMutex);
    {
        OBSMutexAutoUnlock pluginLocked(&pluginMutex);

        pthread_mutex_lock(&outputMutex);
        {
            OBSMutexAutoUnlock outputLocked(&outputMutex);

            // Stop recording and replay buffer immediately first (under outputMutex)
            stopRecordingOutput();
            stopReplayBufferOutput();

            if (!stopAllStreamingOutputsGracefully()) {
                return;
            }
        }
    }

    // All streaming has been stopped
    outputGracefullyStopping = false;

    // Finalize termination
    stopOutput();
}

std::optional<CropRect> BranchOutput::calculateCrop(uint32_t srcWidth, uint32_t srcHeight, obs_data_t *settings)
{
    auto cropType = obs_data_get_string(settings, "crop_type");

    if (!cropType || !strcmp(cropType, "none")) {
        return CropRect{0, 0, srcWidth, srcHeight};
    }

    CropRect crop = {};

    // The bounds are compared in 64 bits, so nothing wraps around.
    if (!strcmp(cropType, "relative")) {
        auto top = (uint64_t)std::max(obs_data_get_int(settings, RELATIVE_CROP_KEYS[0]), 0LL);
        auto right = (uint64_t)std::max(obs_data_get_int(settings, RELATIVE_CROP_KEYS[1]), 0LL);
        auto bottom = (uint64_t)std::max(obs_data_get_int(settings, RELATIVE_CROP_KEYS[2]), 0LL);
        auto left = (uint64_t)std::max(obs_data_get_int(settings, RELATIVE_CROP_KEYS[3]), 0LL);

        if (left + right >= srcWidth || top + bottom >= srcHeight) {
            return std::nullopt;
        }

        crop.left = (uint32_t)left;
        crop.top = (uint32_t)top;
        crop.width = (uint32_t)(srcWidth - left - right);
        crop.height = (uint32_t)(srcHeight - top - bottom);

    } else if (!strcmp(cropType, "absolute")) {
        long long x = obs_data_get_int(settings, ABSOLUTE_CROP_KEYS[0]);
        long long y = obs_data_get_int(settings, ABSOLUTE_CROP_KEYS[1]);
        long long w = obs_data_get_int(settings, ABSOLUTE_CROP_KEYS[2]);
        long long h = obs_data_get_int(settings, ABSOLUTE_CROP_KEYS[3]);

        // A negative size is an empty rectangle. Checked first, so w + x and h + y cannot overflow.
        if (w < 0 || h < 0) {
            return std::nullopt;
        }

        // Intersect the rectangle with the source.
        if (x < 0) {
            w = std::max(w + x, 0LL);
            x = 0;
        }
        if (y < 0) {
            h = std::max(h + y, 0LL);
            y = 0;
        }

        if ((uint64_t)x >= srcWidth || (uint64_t)y >= srcHeight) {
            return std::nullopt;
        }

        crop.left = (uint32_t)x;
        crop.top = (uint32_t)y;
        crop.width = (uint32_t)std::min<uint64_t>((uint64_t)w, srcWidth - (uint64_t)x);
        crop.height = (uint32_t)std::min<uint64_t>((uint64_t)h, srcHeight - (uint64_t)y);

    } else {
        return CropRect{0, 0, srcWidth, srcHeight};
    }

    if (crop.width == 0 || crop.height == 0) {
        return std::nullopt;
    }

    return crop;
}

void BranchOutput::warnInvalidVideoSettings(obs_data_t *settings)
{
    if (lastCheckedSettings.Get() == settings) {
        return;
    }
    lastCheckedSettings = settings;

    auto cropKey = findNegativeCropKey(settings);
    if (cropKey) {
        obs_log(
            LOG_WARNING,
            "%s: Negative crop value %s=%lld, the crop rectangle is clipped to the source (empty when its width or "
            "height is negative)",
            qUtf8Printable(name), cropKey, obs_data_get_int(settings, cropKey)
        );
    }

    auto fpsDivider = obs_data_get_int(settings, "fps_divider");
    if (fpsDivider < 1) {
        obs_log(
            LOG_WARNING, "%s: Ignoring non-positive frame rate divider %lld, frame rate is not divided",
            qUtf8Printable(name), fpsDivider
        );
    }
}

void BranchOutput::determineOutputResolution(obs_data_t *settings, obs_video_info *ovi, const CropRect &crop)
{
    uint32_t baseWidth = crop.width;
    uint32_t baseHeight = crop.height;

    auto resolution = obs_data_get_string(settings, "resolution");
    if (!strcmp(resolution, "custom")) {
        // Custom resolution
        // FIXME: Negative custom_width / custom_height wrap around in these casts. Reject them before
        // the cast and treat them as unset.
        ovi->output_width = (uint32_t)obs_data_get_int(settings, "custom_width");
        ovi->output_height = (uint32_t)obs_data_get_int(settings, "custom_height");

    } else if (!strcmp(resolution, "output")) {
        // Nothing to do

    } else if (!strcmp(resolution, "canvas")) {
        // Copy canvas resolution
        ovi->output_width = ovi->base_width;
        ovi->output_height = ovi->base_height;

    } else if (!strcmp(resolution, "three_quarters")) {
        // Rescale source resolution
        ovi->output_width = baseWidth * 3 / 4;
        ovi->output_height = baseHeight * 3 / 4;

    } else if (!strcmp(resolution, "half")) {
        // Rescale source resolution
        ovi->output_width = baseWidth / 2;
        ovi->output_height = baseHeight / 2;

    } else if (!strcmp(resolution, "quarter")) {
        // Rescale source resolution
        ovi->output_width = baseWidth / 4;
        ovi->output_height = baseHeight / 4;

    } else {
        // Copy source resolution
        ovi->output_width = baseWidth;
        ovi->output_height = baseHeight;
    }

    // Round up to a multiple of 2
    ovi->output_width += (ovi->output_width & 1);
    ovi->output_height += (ovi->output_height & 1);

    // Copy base resolution
    ovi->base_width = baseWidth;
    ovi->base_height = baseHeight;

    auto downscaleFilter = obs_data_get_string(settings, "downscale_filter");
    if (!strcmp(downscaleFilter, "bilinear")) {
        ovi->scale_type = OBS_SCALE_BILINEAR;
    } else if (!strcmp(downscaleFilter, "area")) {
        ovi->scale_type = OBS_SCALE_AREA;
    } else if (!strcmp(downscaleFilter, "bicubic")) {
        ovi->scale_type = OBS_SCALE_BICUBIC;
    } else if (!strcmp(downscaleFilter, "lanczos")) {
        ovi->scale_type = OBS_SCALE_LANCZOS;
    }
}

// The result is still an OBS filename format: "%%" is kept for OBS to unescape, and "%" in the inserted
// names is doubled so that a name never starts an OBS specifier.
QString BranchOutput::applyFilenameFormatArgs(const QString &format, bool noSpace)
{
    auto re = noSpace ? QRegularExpression("[\\s/\\\\.:;*?\"<>|&$,]") : QRegularExpression("[/\\\\.:;*?\"<>|&$,]");
    auto escapeName = [&re](QString value) {
        return value.replace(re, "-").replace(u'%', QStringLiteral("%%"));
    };
    const QString sourceName = escapeName(getInputName());
    const QString filterName = escapeName(name);

    QString result;
    result.reserve(format.size());
    for (qsizetype i = 0; i < format.size(); i++) {
        const QChar c = format[i];
        if (c != u'%' || i + 1 >= format.size()) {
            result += c;
            continue;
        }

        const QChar next = format[i + 1];
        if (next == u'%') {
            result += QStringLiteral("%%");
            i++;
        } else if (next == u'1') {
            result += sourceName;
            i++;
        } else if (next == u'2') {
            result += filterName;
            i++;
        } else {
            result += c;
        }
    }
    return result;
}

QString BranchOutput::resolveFilenameFormat(
    const QString &formatOverride, obs_data_t *settings, const char *formatKey, bool noSpace
)
{
    QString format = formatOverride;
    if (format.isEmpty()) {
        format = obs_data_get_string(settings, formatKey);
        if (format.isEmpty()) {
            format = config_get_string(obs_frontend_get_profile_config(), "Output", "FilenameFormatting");
        }
    }

    // Sanitize filename
#ifdef __APPLE__
    format.replace(QRegularExpression("[:]"), "");
#elif defined(_WIN32)
    format.replace(QRegularExpression("[<>:\"\\|\\?\\*]"), "");
#else
    // TODO: Add filtering for other platforms
#endif

    return applyFilenameFormatArgs(format, noSpace);
}
