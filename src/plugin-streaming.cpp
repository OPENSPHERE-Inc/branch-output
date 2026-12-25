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
#include <util/threading.h>
#include <util/platform.h>
#include <obs.hpp>

#include "plugin-support.h"
#include "branch-output.hpp"
#include "locking.hpp"
#include "utils.hpp"

#define FTL_PROTOCOL "ftl"
#define RTMP_PROTOCOL "rtmp"
#define OUTPUT_MAX_RETRIES 7
#define OUTPUT_RETRY_DELAY_SECS 1
#define RECONNECT_ATTEMPTING_TIMEOUT_NS 2000000000ULL
// RECONNECT_STALL_TIMEOUT_NS must exceed RECONNECT_ATTEMPTING_TIMEOUT_NS:
// stall detection guarantees the graceful-stop timeout has already elapsed.
// It must also exceed the longest interval between "reconnect" signals that an attempt
// ending in a single OBS timeout can produce (about 44 s: retry wait up to ~13.9 s with
// OUTPUT_MAX_RETRIES / OUTPUT_RETRY_DELAY_SECS, plus the 30 s librtmp receive timeout),
// or stall recovery would preempt a retry OBS is about to make.
#define RECONNECT_STALL_TIMEOUT_NS 45000000000ULL

obs_data_t *BranchOutput::createStreamingSettings(obs_data_t *settings, size_t index)
{
    outputMutex.checkHeld(__func__);

    auto streamingSettings = obs_data_create();
    auto propNameFormat = getIndexedPropNameFormat(index);

    // Copy all settings
    obs_data_apply(streamingSettings, settings);

    if (index > 0) {
        // Apply indexed properties (Only on index >= 1 )
        obs_data_set_string(
            streamingSettings, "server", obs_data_get_string(settings, qUtf8Printable(propNameFormat.arg("server")))
        );
        obs_data_set_string(
            streamingSettings, "key", obs_data_get_string(settings, qUtf8Printable(propNameFormat.arg("key")))
        );
        obs_data_set_bool(
            streamingSettings, "use_auth", obs_data_get_bool(settings, qUtf8Printable(propNameFormat.arg("use_auth")))
        );
        obs_data_set_string(
            streamingSettings, "username", obs_data_get_string(settings, qUtf8Printable(propNameFormat.arg("username")))
        );
        obs_data_set_string(
            streamingSettings, "password", obs_data_get_string(settings, qUtf8Printable(propNameFormat.arg("password")))
        );
        obs_data_set_string(
            streamingSettings, "service_type",
            obs_data_get_string(settings, qUtf8Printable(propNameFormat.arg("service_type")))
        );
        obs_data_set_string(
            streamingSettings, "bearer_token",
            obs_data_get_string(settings, qUtf8Printable(propNameFormat.arg("bearer_token")))
        );
    }

    QString server = obs_data_get_string(streamingSettings, "server");
    QString adjustedServer = applyDefaultSrtListenTimeout(server);
    if (adjustedServer != server) {
        obs_log(LOG_INFO, "%s (%zu): Applied default SRT listen_timeout to listener URL", qUtf8Printable(name), index);
        obs_data_set_string(streamingSettings, "server", qUtf8Printable(adjustedServer));
    }

    return streamingSettings;
}

bool BranchOutput::createStreamingOutput(obs_data_t *settings, size_t index)
{
    outputMutex.checkHeld(__func__);
    checkUiThread(__func__);

    if (!canStartStreaming(settings, index)) {
        return false;
    }

    OBSDataAutoRelease streamingSettings = createStreamingSettings(settings, index);
    auto &ctx = streamings[index];

    // Create service - "rtmp_custom" (RTMP / SRT / RIST / FTL, selected by the URL) or "whip_custom"
    const char *serviceId = STREAMING_SERVICE_CUSTOM;
    if (isWhipStreaming(settings, index)) {
        if (!whipAudioEncoder) {
            logWhipError(settings, "No Opus audio encoder for WHIP streaming");
            return false;
        }
        serviceId = STREAMING_SERVICE_WHIP;
    }

    ctx.service = obs_service_create(serviceId, qUtf8Printable(name), streamingSettings, nullptr);
    if (!ctx.service) {
        obs_log(LOG_ERROR, "%s: Streaming %zu service creation failed", qUtf8Printable(name), index);
        return false;
    }
    obs_service_apply_encoder_settings(ctx.service, streamingSettings, nullptr);

    // Determine output type
    auto type = obs_service_get_preferred_output_type(ctx.service);
    if (!type) {
        type = "rtmp_output";
        auto url = obs_service_get_connect_info(ctx.service, OBS_SERVICE_CONNECT_INFO_SERVER_URL);
        if (url != nullptr && !strncmp(url, FTL_PROTOCOL, strlen(FTL_PROTOCOL))) {
            type = "ftl_output";
        } else if (url != nullptr && strncmp(url, RTMP_PROTOCOL, strlen(RTMP_PROTOCOL))) {
            type = "ffmpeg_mpegts_muxer";
        }
    }

    // Create streaming output
    ctx.output =
        obs_output_create(type, qUtf8Printable(QString("%1 (%2)").arg(name).arg(index)), streamingSettings, nullptr);
    if (!ctx.output) {
        obs_log(LOG_ERROR, "%s (%zu): Streaming output creation failed", qUtf8Printable(name), index);
        return false;
    }
    obs_output_set_reconnect_settings(ctx.output, OUTPUT_MAX_RETRIES, OUTPUT_RETRY_DELAY_SECS);
    obs_output_set_service(ctx.output, ctx.service);

    return true;
}

void BranchOutput::startStreamingOutput(size_t index)
{
    outputMutex.checkHeld(__func__);
    checkUiThread(__func__);

    if (!streamings[index].output) {
        return;
    }

    size_t encIndex = 0;
    if (!strcmp(obs_output_get_id(streamings[index].output), WHIP_OUTPUT_ID)) {
        // whip_output sends Opus from audio encoder 0 only
        if (whipAudioEncoder) {
            obs_output_set_audio_encoder(streamings[index].output, whipAudioEncoder, encIndex++);
        }
    } else {
        for (size_t i = 0; i < MAX_AUDIO_MIXES; i++) {
            auto audioContext = &audios[i];
            if (!audioContext->encoder || !audioContext->streaming) {
                continue;
            }

            obs_output_set_audio_encoder(streamings[index].output, audioContext->encoder, encIndex++);
        }

        if (!encIndex) {
            // No audio encoder -> fallback first available encoder
            for (size_t i = 0; i < MAX_AUDIO_MIXES; i++) {
                auto audioContext = &audios[i];
                if (audioContext->encoder) {
                    obs_log(
                        LOG_WARNING, "%s (%zu): No audio encoder selected for streaming output, using track %d",
                        qUtf8Printable(name), index, i + 1
                    );
                    obs_output_set_audio_encoder(streamings[index].output, audioContext->encoder, encIndex++);
                    break;
                }
            }
        }
    }

    if (!encIndex) {
        obs_log(LOG_ERROR, "%s (%zu): No audio encoder for streaming output", qUtf8Printable(name), index);
        return;
    }

    obs_output_set_video_encoder(streamings[index].output, videoEncoder);

    streamings[index].outputStarting = true;

    // Track starting signal
    streamings[index].outputStartingSignal.Connect(
        obs_output_get_signal_handler(streamings[index].output), "starting",
        [](void *_data, calldata_t *) {
            auto context = static_cast<BranchOutputStreamingContext *>(_data);
            context->outputStarting = true;
            obs_log(LOG_DEBUG, "%s: Streaming output is starting", obs_output_get_name(context->output));
        },
        &streamings[index]
    );

    // Track activate signal
    streamings[index].outputActivateSignal.Connect(
        obs_output_get_signal_handler(streamings[index].output), "activate",
        [](void *_data, calldata_t *) {
            auto context = static_cast<BranchOutputStreamingContext *>(_data);
            context->outputStarting = false;
            // Clear any stale reconnect timestamp so a later reconnect episode is not
            // misjudged as stalled by reconnectStallDetected() / reconnectAttemptingTimedOut().
            context->reconnectAttemptingAt = 0;
            // Count here, not before obs_output_start(): the output clears the new run's counters
            // asynchronously, before emitting "activate".
            context->startCount++;
            obs_log(LOG_DEBUG, "%s: Streaming output has activated", obs_output_get_name(context->output));
        },
        &streamings[index]
    );

    // Track reconnect signal
    streamings[index].outputReconnectSignal.Connect(
        obs_output_get_signal_handler(streamings[index].output), "reconnect",
        [](void *_data, calldata_t *) {
            auto context = static_cast<BranchOutputStreamingContext *>(_data);
            context->reconnectAttemptingAt = os_gettime_ns();
            obs_log(LOG_DEBUG, "%s: Streaming output is reconnecting", obs_output_get_name(context->output));
        },
        &streamings[index]
    );

    // Track reconnect_success signal (delayed-capture reconnect path emits this without "activate")
    streamings[index].outputReconnectSuccessSignal.Connect(
        obs_output_get_signal_handler(streamings[index].output), "reconnect_success",
        [](void *_data, calldata_t *) {
            auto context = static_cast<BranchOutputStreamingContext *>(_data);
            context->reconnectAttemptingAt = 0;
            obs_log(LOG_DEBUG, "%s: Streaming output reconnected", obs_output_get_name(context->output));
        },
        &streamings[index]
    );

    // Track stop signal
    streamings[index].outputStopSignal.Connect(
        obs_output_get_signal_handler(streamings[index].output), "stop",
        [](void *_data, calldata_t *cd) {
            auto context = static_cast<BranchOutputStreamingContext *>(_data);
            context->outputStarting = false;
            auto code = calldata_int(cd, "code");
            obs_log(
                LOG_DEBUG, "%s: Streaming output has stopped with code=%lld", obs_output_get_name(context->output), code
            );
        },
        &streamings[index]
    );

    // Start streaming output
    if (obs_output_start(streamings[index].output)) {
        streamings[index].active = true;
        updateRunningOutputs();
        acquireInputShowing();
        obs_log(LOG_INFO, "%s (%zu): Starting streaming output succeeded", qUtf8Printable(name), index);
    } else {
        obs_log(LOG_ERROR, "%s (%zu): Starting streaming output failed", qUtf8Printable(name), index);
        // A failed start can emit no signal, which would leave outputStarting set and stall the interval timer
        stopStreamingOutput(index);
    }
}

void BranchOutput::stopStreamingOutput(size_t index)
{
    outputMutex.checkHeld(__func__);
    checkUiOrDestroyThread(__func__);

    if (streamings[index].output && streamings[index].active) {
        releaseInputShowing();
        obs_output_stop(streamings[index].output);
        obs_log(LOG_INFO, "%s (%zu): Stopping streaming output succeeded", qUtf8Printable(name), index);
    }

    // Ensure signals are disconnected to prevent leaks across restarts
    streamings[index].outputStartingSignal.Disconnect();
    streamings[index].outputActivateSignal.Disconnect();
    streamings[index].outputReconnectSignal.Disconnect();
    streamings[index].outputReconnectSuccessSignal.Disconnect();
    streamings[index].outputStopSignal.Disconnect();

    // FIXME: Releasing a whip_output that is still connecting causes a use-after-free in libobs (issue #161).
    // Hold the release until the start has succeeded or failed.
    // FIXME: Releasing a whip_output waits for its HTTP DELETE, which blocks the UI thread under outputMutex
    // while the server does not respond. Release it off the UI thread once its stop has completed.
    streamings[index].output = nullptr;
    streamings[index].service = nullptr;
    streamings[index].reconnectAttemptingAt = 0;
    streamings[index].outputStarting = false;
    streamings[index].active = false;
    streamings[index].stopping = false;

    updateRunningOutputs();
}

void BranchOutput::reconnectStreamingOutput(size_t index)
{
    outputMutex.checkHeld(__func__);
    checkUiThread(__func__);

    if (streamings[index].active) {
        obs_output_stop(streamings[index].output);

        // FIXME: Starting a whip_output joins its previous stop thread, which blocks the UI thread under outputMutex
        // while the HTTP DELETE gets no response. Delay the start until that stop has finished.
        if (!obs_output_start(streamings[index].output)) {
            obs_log(LOG_ERROR, "%s (%zu): Reconnect streaming output failed", qUtf8Printable(name), index);
        }
    }
}

bool BranchOutput::reconnectAttemptingTimedOut(size_t index)
{
    auto attemptingAt = streamings[index].reconnectAttemptingAt.load();
    return attemptingAt && os_gettime_ns() - attemptingAt > RECONNECT_ATTEMPTING_TIMEOUT_NS;
}

bool BranchOutput::reconnectStallDetected(size_t index)
{
    auto attemptingAt = streamings[index].reconnectAttemptingAt.load();
    return attemptingAt && os_gettime_ns() - attemptingAt > RECONNECT_STALL_TIMEOUT_NS;
}

void BranchOutput::setStreamingUserEnabled(size_t index, bool enabled)
{
    if (index < MAX_SERVICES) {
        bool previous = streamingUserEnabled[index].exchange(enabled, std::memory_order_relaxed);
        if (previous != enabled) {
            emit outputUserEnabledChanged();
        }
    }
}

bool BranchOutput::isStreamingUserEnabled(size_t index) const
{
    return index < MAX_SERVICES ? streamingUserEnabled[index].load(std::memory_order_relaxed) : false;
}

bool BranchOutput::isAnyStreamingUserEnabled() const
{
    for (size_t i = 0; i < MAX_SERVICES; i++) {
        if (streamingUserEnabled[i].load(std::memory_order_relaxed)) {
            return true;
        }
    }
    return false;
}

bool BranchOutput::hasStartableStreamings(obs_data_t *settings)
{
    for (size_t i = 0; i < MAX_SERVICES; i++) {
        if (isStreamingUserEnabled(i) && canStartStreaming(settings, i)) {
            return true;
        }
    }
    return false;
}

bool BranchOutput::someStreamingsStarting()
{
    for (size_t i = 0; i < MAX_SERVICES; i++) {
        if (streamings[i].outputStarting) {
            return true;
        }
    }
    return false;
}

bool BranchOutput::someStreamingsAwaitingReconnectTimeout()
{
    outputMutex.checkHeld(__func__);

    for (size_t i = 0; i < MAX_SERVICES; i++) {
        if (streamings[i].active && streamings[i].output && obs_output_reconnecting(streamings[i].output) &&
            !reconnectAttemptingTimedOut(i)) {
            return true;
        }
    }
    return false;
}

int BranchOutput::countEnabledStreamings(obs_data_t *settings)
{
    int count = 0;
    for (size_t i = 0; i < MAX_SERVICES; i++) {
        if (isStreamingEnabled(settings, i)) {
            count++;
        }
    }
    return count;
}

int BranchOutput::countAliveStreamings()
{
    outputMutex.checkHeld(__func__);

    int count = 0;
    for (size_t i = 0; i < MAX_SERVICES; i++) {
        if (streamings[i].output && obs_output_active(streamings[i].output)) {
            count++;
        }
    }
    return count;
}

int BranchOutput::countActiveStreamings()
{
    outputMutex.checkHeld(__func__);

    int count = 0;
    for (size_t i = 0; i < MAX_SERVICES; i++) {
        if (streamings[i].active) {
            count++;
        }
    }
    return count;
}

bool BranchOutput::hasEnabledStreamings(obs_data_t *settings)
{
    for (int i = 0; i < MAX_SERVICES; i++) {
        if (isStreamingEnabled(settings, i)) {
            return true;
        }
    }
    return false;
}

bool BranchOutput::isStreamingGroupEnabled(obs_data_t *settings)
{
    return obs_data_get_bool(settings, "streaming_enabled") && countEnabledStreamings(settings) > 0;
}

bool BranchOutput::isStreamingEnabled(obs_data_t *settings, size_t index)
{
    if (index >= MAX_SERVICES) {
        return false;
    }
    auto serviceCount = (size_t)obs_data_get_int(settings, "service_count");
    if (index >= serviceCount) {
        return false;
    }
    auto propNameFormat = getIndexedPropNameFormat(index);
    return !!strlen(obs_data_get_string(settings, qUtf8Printable(propNameFormat.arg("server"))));
}

bool BranchOutput::isWhipStreaming(obs_data_t *settings, size_t index)
{
    auto propNameFormat = getIndexedPropNameFormat(index);
    return !strcmp(
        obs_data_get_string(settings, qUtf8Printable(propNameFormat.arg("service_type"))), STREAMING_SERVICE_WHIP
    );
}

// Decides from the settings and the OBS configuration alone, so it needs no infrastructure.
QString BranchOutput::findWhipStartError(obs_data_t *settings)
{
    if (!isWhipAvailable()) {
        return "WHIP is not available in this OBS Studio (obs-webrtc is missing)";
    }

    auto videoCodec = obs_get_encoder_codec(obs_data_get_string(settings, "video_encoder"));
    if (!outputSupportsVideoCodec(WHIP_OUTPUT_ID, videoCodec)) {
        return QString("WHIP does not support the video codec '%1' (supported: %2)")
            .arg(videoCodec, obs_get_output_supported_video_codecs(WHIP_OUTPUT_ID));
    }

    if (!isOpusEncoder(obs_data_get_string(settings, "audio_encoder")) && !isOpusEncoder(OPUS_AUDIO_ENCODER_ID)) {
        return "No Opus audio encoder for WHIP streaming";
    }

    // whip_output announces plain Opus (mono or stereo), but the encoder makes multistream Opus from 3 channels
    obs_audio_info ai = {0};
    if (obs_get_audio_info(&ai) && get_audio_channels(ai.speakers) > 2) {
        return QString("WHIP supports mono and stereo audio only (OBS audio has %1 channels)")
            .arg(get_audio_channels(ai.speakers));
    }

    if (!hasUsableAudioTrack(settings)) {
        return "No audio track for WHIP streaming";
    }

    return QString();
}

// False when ensureInfrastructure() would skip every audio track of the settings.
bool BranchOutput::hasUsableAudioTrack(obs_data_t *settings)
{
    if (!obs_data_get_bool(settings, "custom_audio_source")) {
        return true;
    }

    size_t trackCount = obs_data_get_bool(settings, "multitrack_audio") ? MAX_AUDIO_MIXES : 1;
    for (size_t track = 1; track <= trackCount; track++) {
        auto propNameFormat = getIndexedPropNameFormat(track, 1);
        auto audioSource = obs_data_get_string(settings, qUtf8Printable(propNameFormat.arg("audio_source")));

        if (!strcmp(audioSource, "disabled")) {
            continue;
        }
        if (!strcmp(audioSource, "no_audio") || !strcmp(audioSource, "master_track")) {
            return true;
        }
        if (!strcmp(audioSource, "filter")) {
            if (hasFilterPipeline()) {
                return true;
            }
            continue;
        }

        OBSSourceAutoRelease source = obs_get_source_by_uuid(audioSource);
        if (source) {
            return true;
        }
    }
    return false;
}

// The interval timer retries a slot that did not start on every tick, so the error is logged once per
// applied settings snapshot.
void BranchOutput::logWhipError(obs_data_t *settings, const QString &error)
{
    checkUiThread(__func__);

    if (whipErrorSettings.Get() == settings) {
        return;
    }
    whipErrorSettings = settings;
    obs_log(LOG_ERROR, "%s: %s", qUtf8Printable(name), qUtf8Printable(error));
}

bool BranchOutput::canStartStreaming(obs_data_t *settings, size_t index)
{
    if (!isStreamingEnabled(settings, index)) {
        return false;
    }
    if (!isWhipStreaming(settings, index)) {
        return true;
    }

    auto error = findWhipStartError(settings);
    if (!error.isEmpty()) {
        logWhipError(settings, error);
        return false;
    }
    return true;
}

// True when the streaming group is on and an enabled slot uses WHIP that can start. Decides whether the
// infrastructure gets the Opus encoder and the WHIP video encoder rules, for all enabled slots, so that a
// slot started later on its own finds them.
bool BranchOutput::hasEnabledWhipStreamings(obs_data_t *settings)
{
    if (!obs_data_get_bool(settings, "streaming_enabled")) {
        return false;
    }
    for (size_t i = 0; i < MAX_SERVICES; i++) {
        if (isStreamingEnabled(settings, i) && isWhipStreaming(settings, i)) {
            return findWhipStartError(settings).isEmpty();
        }
    }
    return false;
}

// Called by ensureInfrastructure() after the audio encoders are created. A failure is logged only: the
// WHIP slots then fail to start, and the other outputs run.
void BranchOutput::setupWhipAudioEncoder(const char *audioEncoderId, long long audioBitrate)
{
    outputMutex.checkHeld(__func__);
    checkUiThread(__func__);

    // The first streaming track, else the first track: the same choice as startStreamingOutput()
    BranchOutputAudioContext *audioContext = nullptr;
    for (size_t i = 0; i < MAX_AUDIO_MIXES; i++) {
        if (audios[i].encoder && audios[i].streaming) {
            audioContext = &audios[i];
            break;
        }
    }
    if (!audioContext) {
        for (size_t i = 0; i < MAX_AUDIO_MIXES; i++) {
            if (audios[i].encoder) {
                audioContext = &audios[i];
                break;
            }
        }
    }
    if (!audioContext) {
        obs_log(LOG_ERROR, "%s: No audio track for WHIP streaming", qUtf8Printable(name));
        return;
    }

    OBSEncoderAutoRelease encoder;
    if (isOpusEncoder(audioEncoderId)) {
        // The selected encoder is already Opus: share it
        encoder = obs_encoder_get_ref(audioContext->encoder);
    } else {
        auto opusBitrate = limitOpusBitrate(audioBitrate, audio_output_get_channels(audioContext->audio));
        if (opusBitrate < audioBitrate) {
            obs_log(
                LOG_WARNING, "%s: WHIP lowered the Opus audio bit rate from %lld to %lld kbps", qUtf8Printable(name),
                audioBitrate, opusBitrate
            );
        }

        OBSDataAutoRelease opusSettings = obs_encoder_defaults(OPUS_AUDIO_ENCODER_ID);
        if (opusSettings) {
            obs_data_set_int(opusSettings, "bitrate", opusBitrate);
        }
        encoder = obs_audio_encoder_create(
            OPUS_AUDIO_ENCODER_ID, qUtf8Printable(QString("%1 (WHIP)").arg(audioContext->name)), opusSettings,
            audioContext->mixIndex, nullptr
        );
        if (!encoder) {
            obs_log(LOG_ERROR, "%s: Opus audio encoder creation failed for WHIP streaming", qUtf8Printable(name));
            return;
        }
        obs_encoder_set_audio(encoder, audioContext->audio);
    }

    {
        MutexLock audioLocked(&audioMutex);
        whipAudioEncoder = std::move(encoder);
    }

    obs_log(
        LOG_INFO, "%s: WHIP streaming uses Opus audio from %s", qUtf8Printable(name), qUtf8Printable(audioContext->name)
    );
}

// Caller must call ensureInfrastructure() before this function to set up
// the view, video/audio encoders, and related infrastructure.
// Note: stopStreamingOutput() sets streamings[i].output to nullptr, so stopped slots
// are always recreated with fresh settings via createStreamingOutput().
bool BranchOutput::createAndStartStreamingOutputs(obs_data_t *settings)
{
    outputMutex.checkHeld(__func__);

    if (!isStreamingGroupEnabled(settings)) {
        return false;
    }
    if (countActiveStreamings() > 0) {
        return true;
    }

    for (size_t i = 0; i < MAX_SERVICES; i++) {
        if (!streamings[i].output && isStreamingEnabled(settings, i) && isStreamingUserEnabled(i)) {
            createStreamingOutput(settings, i);
        }
    }

    for (size_t i = 0; i < MAX_SERVICES; i++) {
        if (streamings[i].output) {
            startStreamingOutput(i);
        }
    }

    return countActiveStreamings() > 0;
}

// Returns true if all streamings have stopped.
bool BranchOutput::stopAllStreamingOutputsGracefully()
{
    outputMutex.checkHeld(__func__);

    for (size_t i = 0; i < MAX_SERVICES; i++) {
        stopSingleStreamingOutputGracefully(i);
    }
    return countActiveStreamings() == 0;
}

bool BranchOutput::startStreamingIndividual(obs_data_t *applied)
{
    {
        OutputLock locked(outputMutex);

        if (!ensureInfrastructure(applied)) {
            return false;
        }

        if (!createAndStartStreamingOutputs(applied)) {
            releaseInfrastructureIfIdle();
            return false;
        }
    }
    return true;
}

bool BranchOutput::stopStreamingIndividual()
{
    {
        OutputLock locked(outputMutex);

        streamingIndividualStopping = true;

        if (!stopAllStreamingOutputsGracefully()) {
            return true;
        }

        streamingIndividualStopping = false;

        releaseInfrastructureIfIdle();
    }
    return true;
}

bool BranchOutput::startSingleStreamingIndividual(obs_data_t *applied, size_t index)
{
    {
        OutputLock locked(outputMutex);

        if (!ensureInfrastructure(applied)) {
            return false;
        }

        if (!isStreamingGroupEnabled(applied) || !isStreamingEnabled(applied, index)) {
            releaseInfrastructureIfIdle();
            return false;
        }

        if (streamings[index].active) {
            return false;
        }

        if (!streamings[index].output) {
            createStreamingOutput(applied, index);
        }

        startStreamingOutput(index);

        if (!streamings[index].active) {
            releaseInfrastructureIfIdle();
            return false;
        }
    }
    return true;
}

// Returns true to indicate that a stop operation was attempted (regardless of whether
// the stream has fully stopped yet). The caller uses this to track whether any action
// was taken during the current tick via `anyStopped |= stopSingleStreamingIndividual(i)`.
bool BranchOutput::stopSingleStreamingIndividual(size_t index)
{
    {
        OutputLock locked(outputMutex);

        if (!stopSingleStreamingOutputGracefully(index)) {
            return true; // reconnecting, will retry next tick
        }

        releaseInfrastructureIfIdle();
    }
    return true;
}

// Returns true if the stream at the given index has stopped.
// Returns false if the stream is still waiting for reconnect timeout.
bool BranchOutput::stopSingleStreamingOutputGracefully(size_t index)
{
    outputMutex.checkHeld(__func__);

    if (index >= MAX_SERVICES) {
        return true;
    }

    if (streamings[index].output && streamings[index].active) {
        if (streamings[index].stopping) {
            // A reconnect that succeeds clears reconnectAttemptingAt, so the timeout gate alone
            // would never open once "stopping" is latched. Leaving the reconnecting state is
            // itself sufficient grounds to stop.
            if (!obs_output_reconnecting(streamings[index].output) || reconnectAttemptingTimedOut(index)) {
                stopStreamingOutput(index);
            } else {
                return false;
            }
        } else if (obs_output_reconnecting(streamings[index].output)) {
            streamings[index].stopping = true;
            return false;
        } else {
            stopStreamingOutput(index);
        }
    }

    return true;
}

void BranchOutput::monitorStreamingSlots()
{
    OutputLock locked(outputMutex);

    for (size_t i = 0; i < MAX_SERVICES; i++) {
        if (!streamings[i].active || !streamings[i].output) {
            continue;
        }
        if (!obs_output_active(streamings[i].output) && !obs_output_reconnecting(streamings[i].output)) {
            obs_log(LOG_INFO, "%s (%zu): Attempting reactivate the streaming output", qUtf8Printable(name), i);
            reconnectStreamingOutput(i);
        } else if (obs_output_reconnecting(streamings[i].output) && reconnectStallDetected(i)) {
            // obs_output_stop() must not be called directly while reconnecting (crashes OBS), so the
            // stalled slot is stopped through the graceful stop path, one slot per tick to avoid rapid
            // state transitions. A later tick's startEligibleStreamings() restarts it.
            obs_log(LOG_WARNING, "%s (%zu): Reconnect stalled, forcing graceful restart", qUtf8Printable(name), i);
            // Latched first so that the graceful stop evaluates its reconnect-timeout gate in this tick;
            // a detected stall implies reconnectAttemptingTimedOut(), so the gate is open.
            streamings[i].stopping = true;
            // FIXME: The output's stop (rtmp_stream_stop()) joins its in-flight connect thread, blocking
            // the tick under outputMutex up to the OS connect timeout. Make the stop bounded or non-joining.
            if (stopSingleStreamingOutputGracefully(i)) {
                releaseInfrastructureIfIdle();
            }
            if (streamings[i].active) {
                // The gate stayed closed because the reconnect moved on after detection (next retry or
                // success). Nothing retries this stop, so the latch is cleared.
                streamings[i].stopping = false;
                obs_log(LOG_DEBUG, "%s (%zu): Reconnect moved on, stall stop canceled", qUtf8Printable(name), i);
            }
            return;
        }
    }
}

size_t BranchOutput::findStreamingSlotByHotkeyPairId(obs_hotkey_pair_id id) const
{
    for (size_t i = 0; i < MAX_SERVICES; i++) {
        if (toggleStreamingServiceHotkeyPairIds[i] == id) {
            return i;
        }
    }
    return SIZE_MAX;
}

void BranchOutput::onEnableAllStreamingHotkeyPressed(void *data, obs_hotkey_id, obs_hotkey *, bool pressed)
{
    if (!pressed) {
        return;
    }

    auto filter = fromCallbackData(data);
    if (!obs_source_enabled(filter->contextSource)) {
        return;
    }

    auto applied = filter->appliedSettings.get();
    auto listed = filter->listedOutputTypes(applied);
    for (size_t i = 0; i < MAX_SERVICES; i++) {
        if (listed.streaming[i]) {
            filter->setStreamingUserEnabled(i, true);
        }
    }
}

void BranchOutput::onDisableAllStreamingHotkeyPressed(void *data, obs_hotkey_id, obs_hotkey *, bool pressed)
{
    if (!pressed) {
        return;
    }

    auto filter = fromCallbackData(data);
    if (!obs_source_enabled(filter->contextSource)) {
        return;
    }

    auto applied = filter->appliedSettings.get();
    auto listed = filter->listedOutputTypes(applied);
    for (size_t i = 0; i < MAX_SERVICES; i++) {
        if (listed.streaming[i]) {
            filter->setStreamingUserEnabled(i, false);
        }
    }
}

bool BranchOutput::onEnableStreamingServiceHotkeyPressed(void *data, obs_hotkey_pair_id id, obs_hotkey *, bool pressed)
{
    if (!pressed) {
        return false;
    }

    auto filter = fromCallbackData(data);
    if (!obs_source_enabled(filter->contextSource)) {
        return false;
    }

    size_t index = filter->findStreamingSlotByHotkeyPairId(id);
    if (index == SIZE_MAX) {
        return false;
    }

    if (filter->isStreamingUserEnabled(index)) {
        // Already enabled
        return false;
    }

    filter->setStreamingUserEnabled(index, true);

    return true;
}

bool BranchOutput::onDisableStreamingServiceHotkeyPressed(void *data, obs_hotkey_pair_id id, obs_hotkey *, bool pressed)
{
    if (!pressed) {
        return false;
    }

    auto filter = fromCallbackData(data);
    if (!obs_source_enabled(filter->contextSource)) {
        return false;
    }

    size_t index = filter->findStreamingSlotByHotkeyPairId(id);
    if (index == SIZE_MAX) {
        return false;
    }

    if (!filter->isStreamingUserEnabled(index)) {
        // Already disabled
        return false;
    }

    filter->setStreamingUserEnabled(index, false);

    return true;
}
