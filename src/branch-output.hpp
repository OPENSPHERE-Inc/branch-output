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

#pragma once

#include <obs-module.h>
#include <obs.hpp>
#include <util/deque.h>
#include <util/threading.h>

#include <atomic>

#include <QObject>
#include <QSet>

#include "UI/output-status-dock.hpp"
#include "audio/audio-capture.hpp"
#include "video/crop-rect-preview-renderer.hpp"
#include "locking.hpp"
#include "utils.hpp"

#define FILTER_ID "osi_branch_output"
#define MAX_SERVICES 8
#define TASK_INTERVAL_MS 1000
#define HOTKEY_BINDINGS_KEY "hotkey_bindings"
#define RECENTLY_SETTINGS_JSON_NAME "recently.json"

// Defined in plugin-main.cpp. Returns nullptr while the status dock does not exist.
BranchOutputStatusDock *loadStatusDock();

// Publish a fresh output-list snapshot consumed by the global proc handlers.
// Defined in plugin-main.cpp; thread-safe (mutex-guarded).
void publishOutputListSnapshot(QList<BranchOutputInfo> snapshot);

class BranchOutput : public QObject {
    Q_OBJECT

public:
    enum InterlockType {
        INTERLOCK_TYPE_ALWAYS_ON,
        INTERLOCK_TYPE_STREAMING,
        INTERLOCK_TYPE_RECORDING,
        INTERLOCK_TYPE_STREAMING_RECORDING,
        INTERLOCK_TYPE_VIRTUAL_CAM,
        INTERLOCK_TYPE_REPLAY_BUFFER,
        INTERLOCK_TYPE_INDIVIDUAL,
        INTERLOCK_TYPE_ALWAYS_OFF = 9999,
    };

    enum BlankingState {
        BLANKING_STATE_NONE,
        BLANKING_STATE_VIDEO,
        BLANKING_STATE_VIDEO_AND_AUDIO,
    };

    struct OutputTypes {
        bool recording = false;
        bool replayBuffer = false;
        bool streaming[MAX_SERVICES] = {};
        bool anyStreaming() const;
    };

    // The state of one status dock row, read in one outputMutex section. Move-only.
    struct OutputControlState {
        // Strong reference to the row's output, null when there is none
        OBSOutputAutoRelease output;
        bool active = false;
        bool pending = false;  // Recording row: recordingPending
        bool paused = false;   // Recording row
        bool stopping = false; // Streaming row
        bool canSplit = false;
        bool canPause = false;
        bool canAddChapter = false;
        BlankingState blanking = BLANKING_STATE_NONE;
        uint64_t startCount = 0;
        // Recording row: recordingBytesStartCount. Other rows: same as startCount
        uint64_t bytesStartCount = 0;
    };

protected:
    struct BranchOutputAudioContext {
        AudioCapture *capture;
        OBSEncoderAutoRelease encoder;
        audio_t *audio;
        size_t mixIndex;
        bool streaming;
        bool recording;
        QString name;
    };

    // Guarded by outputMutex, except the atomics
    struct BranchOutputStreamingContext {
        OBSOutputAutoRelease output;
        OBSServiceAutoRelease service;
        std::atomic<uint64_t> reconnectAttemptingAt{0};
        std::atomic<bool> outputStarting{false};
        // Incremented on each "activate" (start, reconnect); never reset, even on output re-creation
        std::atomic<uint64_t> startCount{0};
        bool active = false;
        bool stopping = false;
        OBSSignal outputStartingSignal;
        OBSSignal outputActivateSignal;
        OBSSignal outputReconnectSignal;
        OBSSignal outputReconnectSuccessSignal;
        OBSSignal outputStopSignal;
    };

    // Copy of the outputMutex-guarded state that one interval timer tick decides from.
    struct OutputSnapshot {
        bool streamingActive = false;
        bool streamingAlive = false;
        bool streamingSlotActive[MAX_SERVICES] = {};
        bool streamingIndividualStopping = false;
        bool awaitingReconnectTimeout = false; // someStreamingsAwaitingReconnectTimeout()
        bool recordingActive = false;
        bool recordingPending = false;
        bool recordingAlive = false; // recordingOutput is active in libobs
        bool replayBufferActive = false;
        bool videoInputOutdated = false;
        uint32_t width = 0;
        uint32_t height = 0;
        OBSData activeSettings;
        bool anyRunning() const;
    };

    // A filename format override to apply to the recording by a split. Move-only.
    struct RecordingSplitRequest {
        OBSOutputAutoRelease output; // Null when no split is due
        QString format;
    };

    struct BlankingDecision {
        bool blankWhenHidden = false; // Applying the decision changes nothing when false
        bool hidden = false;          // The input is not visible in the program
        bool muteAudio = false;
    };

    // Copy of the settings as they were last applied: the settings passed to the constructor
    // (after migration) or to the most recent updateCallback(). A published copy is never
    // modified and replace() always publishes a new object, so two get() results with the same
    // pointer are the same snapshot.
    class AppliedSettings {
        // Leaf lock: taken while holding any of the other mutexes, never the reverse.
        pthread_mutex_t mutex;
        OBSDataAutoRelease data;

    public:
        AppliedSettings();
        ~AppliedSettings();
        AppliedSettings(const AppliedSettings &) = delete;
        AppliedSettings &operator=(const AppliedSettings &) = delete;

        // Publish a copy of settings as the applied snapshot.
        void replace(obs_data_t *settings);
        // Strong reference to the current snapshot. Callers read it only.
        OBSDataAutoRelease get();
    };

    // FIXME: updateHotkeyDescriptions() rewrites this on the renaming thread while the UI, graphics and
    // script threads read it without a lock. Guard the copy with a leaf lock or an atomic swap (issue #217).
    QString name;
    std::atomic<bool> initialized; // Activate after first "Apply" click
    AppliedSettings appliedSettings;
    // Snapshot the current infrastructure was built from; guarded by outputMutex. The strong
    // reference keeps its address from being reused, which the pointer comparison against
    // appliedSettings.get() relies on.
    OBSData activeSettings;
    // Snapshot warnInvalidVideoSettings() last checked; guarded by outputMutex. Held strongly for
    // the same pointer comparison as activeSettings.
    OBSData lastCheckedSettings;
    std::atomic<bool> outputGracefullyStopping; // Written under outputMutex, read without a lock
    bool streamingIndividualStopping;           // Guarded by outputMutex

    // Per-output user intent flags (persisted via save callback).
    // Atomic because setters are called from UI thread while saveCallback()
    // may be called from OBS core on a different thread.
    std::atomic<bool> streamingUserEnabled[MAX_SERVICES];
    std::atomic<bool> recordingUserEnabled;
    std::atomic<bool> replayBufferUserEnabled;

    // Filter source, immutable after construction (Do not use OBSSourceAutoRelease)
    obs_source_t *contextSource;
    // Weak reference to contextSource, taken at construction. In info.destroy libobs may have freed
    // the source's own weak reference, so the stop paths must not call obs_source_get_weak_source().
    OBSWeakSourceAutoRelease contextWeak;

    // Infrastructure, guarded by outputMutex
    OBSEncoderAutoRelease videoEncoder; // User choosed encoder
    OBSView view;
    video_t *videoOutput;
    // Set once ensureInfrastructure() has completed: videoOutput, videoEncoder and the audio
    // contexts are usable by the outputs.
    bool infrastructureReady;
    // Set while this instance owns view and the video_t obtained from it. A video_t that is not
    // owned must be neither stopped nor removed by this instance.
    bool videoOutputOwned;
    uint32_t width;
    uint32_t height;

    CropRectPreviewRenderer cropPreview;

    // Audio context. An element of audios[] is written with both outputMutex and audioMutex held and
    // read with either held. Captures and encoders are created before audioMutex is taken.
    pthread_mutex_t audioMutex; // Recursive
    BranchOutputAudioContext audios[MAX_AUDIO_MIXES];
    // Opus encoder of the WHIP streaming slots, which accept Opus only. It encodes the first streaming
    // track, and is the encoder of that track when the selected audio encoder is already Opus.
    // Exists only while an enabled slot uses WHIP. Written and read as an element of audios[].
    OBSEncoderAutoRelease whipAudioEncoder;
    // Applied snapshot for which a WHIP error was last logged; the strong reference keeps its address from
    // being reused by a later snapshot. UI thread only.
    OBSData whipErrorSettings;

    // Recording context, guarded by outputMutex except the start counts
    bool recordingActive;
    OBSOutputAutoRelease recordingOutput;
    bool recordingPending; // Pending due to collapsed source resolution
    bool splitRecordingEnabled;
    bool addChapterToRecordingEnabled;
    QString recordingFilenameFormatOverride;
    bool recordingSettingsOverridden;
    // Incremented when obs_output_start(recordingOutput) succeeds, under outputMutex; never reset
    std::atomic<uint64_t> recordingStartCount{0};
    // Like recordingStartCount, but only for starts that restart the byte count from 0; never reset
    std::atomic<uint64_t> recordingBytesStartCount{0};

    // Replay buffer context, guarded by outputMutex except the start count
    bool replayBufferActive;
    OBSOutputAutoRelease replayBufferOutput;
    OBSSignal replayBufferSavedSignal;
    QString replayBufferFilenameFormatOverride;
    // Incremented when obs_output_start(replayBufferOutput) succeeds, under outputMutex; never reset
    std::atomic<uint64_t> replayBufferStartCount{0};

    // Streaming context
    // Lock order: outputMutex -> audioMutex -> AppliedSettings::mutex (leaf). The libobs hotkey mutex
    // is outside this order: libobs takes it under outputMutex (the last release of an output, encoder
    // or service, and replay_buffer creation on OBS 30.1-32.x), and hotkey callbacks take outputMutex
    // under it (issue #183).
    OutputMutex outputMutex;
    BranchOutputStreamingContext streamings[MAX_SERVICES];

    // One bit per output type: recordingActive || recordingPending, replayBufferActive and
    // streamings[i].active. Written by updateRunningOutputs() under outputMutex, read without a lock.
    std::atomic<uint32_t> runningOutputs{0};

    // Hotkey context
    obs_hotkey_pair_id toggleEnableHotkeyPairId;
    obs_hotkey_id splitRecordingHotkeyId;
    obs_hotkey_pair_id togglePauseRecordingHotkeyPairId;
    obs_hotkey_id addChapterToRecordingHotkeyId;
    obs_hotkey_id saveReplayBufferHotkeyId;
    obs_hotkey_id enableAllStreamingHotkeyId;
    obs_hotkey_id disableAllStreamingHotkeyId;
    obs_hotkey_pair_id toggleStreamingServiceHotkeyPairIds[MAX_SERVICES];
    obs_hotkey_pair_id toggleRecordingHotkeyPairId;
    obs_hotkey_pair_id toggleReplayBufferHotkeyPairId;

    // Last known key bindings of this filter's hotkeys, keyed by hotkey full name.
    // OBS drops the bindings of hotkeys that are not registered at save time, so they are kept
    // here and persisted under HOTKEY_BINDINGS_KEY instead.
    OBSDataAutoRelease hotkeyBindingsCache;
    // Full names this instance captured on its own unregister. libobs restores a hotkey from the
    // parent's saved hotkey data on registration, and that data lags behind these entries until
    // the parent is saved.
    QSet<QString> hotkeyCacheOwnedNames;
    // The source UUID that the keys of hotkeyBindingsCache and the hotkey names end with.
    QString hotkeyCacheUuid;
    // Set when the settings carried no HOTKEY_BINDINGS_KEY: the first sync registers every group
    // once so that bindings still held by the scene collection are harvested into the cache.
    bool hotkeyHarvestPending;

    virtual void getSourceResolution(uint32_t &outWidth, uint32_t &outHeight) = 0;
    void determineOutputResolution(obs_data_t *settings, obs_video_info *ovi, const CropRect &crop);
    void loadProfile(obs_data_t *settings);
    void loadRecently(obs_data_t *settings, bool inheritCrop);

    // The status dock rows and the hotkey groups follow listedOutputTypes(): the output types enabled
    // in settings and the ones still running. None of these takes a lock.
    OutputTypes enabledOutputTypes(obs_data_t *settings);
    OutputTypes runningOutputTypes() const;
    // UI thread, no plugin lock held.
    static void onRunningOutputsChanged(obs_weak_source_t *weak);

    // Input: what the outputs are built from
    virtual bool validateInput() = 0;
    virtual void acquireInputShowing() = 0;
    virtual void releaseInputShowing() = 0;
    // Takes no lock: reads the settings and the visibility of the input only.
    virtual BlankingDecision decideBlanking(obs_data_t *settings) = 0;
    // True when the input passes through a source's filter chain (filter audio, filter input, blanking)
    virtual bool hasFilterPipeline() const = 0;

    // Actions. The caller holds no plugin lock (outputMutex, audioMutex, AppliedSettings::mutex). An
    // action takes outputMutex for exactly one section and checks inside it its preconditions on the
    // state outputMutex guards, returning without a change when they no longer hold. Before the
    // section it reads nothing that outputMutex guards, and after it does only what must run without
    // the lock. An action calls no other action. The public actions and the filename format override
    // procs follow the same contract.
    void startOutput(obs_data_t *settings, int interlockType);
    void stopOutput();
    void stopOutputGracefully();
    // True when nothing runs on return.
    bool stopOutputForRestart();
    // The start helpers take the caller's applied-settings snapshot so one tick uses one copy. The
    // *Individual() actions leave the user toggles and OBS's output state to the caller, except that
    // startStreamingIndividual() skips the slots whose toggle is off.
    bool startStreamingIndividual(obs_data_t *applied);
    bool stopStreamingIndividual();
    bool startSingleStreamingIndividual(obs_data_t *applied, size_t index);
    bool stopSingleStreamingIndividual(size_t index);
    bool startRecordingIndividual(obs_data_t *applied);
    bool stopRecordingIndividual();
    bool startReplayBufferIndividual(obs_data_t *applied);
    bool stopReplayBufferIndividual();
    OutputSnapshot takeOutputSnapshot();
    // True when blanking is enabled and the input is hidden.
    bool evaluateBlanking(obs_data_t *settings);
    // True when the recording has been made pending: paused, or suspended when it cannot be paused.
    bool pauseRecordingForCollapse();
    void suspendRecording();
    void resumeCollapsedRecording();
    void recreateSuspendedRecording(obs_data_t *settings);
    // A returned split is applied with updateRecordingFormatAndSplit() and then finishRecordingSplit().
    RecordingSplitRequest maintainRecordingOutput();
    void finishRecordingSplit(const RecordingSplitRequest &request);
    void monitorStreamingSlots();

    // Takes no lock: stops and starts through actions.
    void restartOutput(int interlockType);

    // Functions that run with outputMutex held. The caller holds outputMutex; these functions
    // never take it themselves, start with outputMutex.checkHeld(__func__), and call no function
    // that takes it (audioMutex and AppliedSettings::mutex may be taken in lock order). The
    // overrides of the hooks below and BranchOutputFilter::setBlankingActive() follow the same
    // contract. A caller that does not hold outputMutex goes through an action.

    // Infrastructure
    bool ensureInfrastructure(obs_data_t *settings);
    void releaseInfrastructureIfIdle();
    // Logs the crop and frame rate divider values that are not applied as set, once per snapshot.
    void warnInvalidVideoSettings(obs_data_t *settings);
    // Infrastructure parts that depend on the input
    virtual void selectVideoInputMode(obs_data_t *settings) = 0;
    virtual bool setupVideoInput(obs_data_t *settings, obs_video_info *ovi, const CropRect &crop) = 0;
    virtual void teardownVideoInput() = 0;
    // True when OBS's video settings differ from those the current video input was built from.
    virtual bool isVideoInputOutdated() const = 0;
    virtual bool setupDefaultAudio(const obs_audio_info &ai) = 0;
    virtual void applyBlanking(const BlankingDecision &decision) = 0;
    virtual BlankingState getBlankingState() const = 0;

    // All outputs
    // Stops every output at once, reconnecting streaming slots included, and releases the infrastructure.
    void stopAllOutputs();
    // True when every output has stopped and the infrastructure has been released.
    bool advanceGracefulStop();

    // Streaming (plugin-streaming.cpp)
    obs_data_t *createStreamingSettings(obs_data_t *settings, size_t index = 0);
    bool createStreamingOutput(obs_data_t *settings, size_t index = 0);
    void startStreamingOutput(size_t index = 0);
    void stopStreamingOutput(size_t index = 0);
    void reconnectStreamingOutput(size_t index = 0);
    // Needs ensureInfrastructure() first. True if any streaming output is active on return.
    bool createAndStartStreamingOutputs(obs_data_t *settings);
    void setupWhipAudioEncoder(const char *audioEncoderId, long long audioBitrate);
    bool stopAllStreamingOutputsGracefully();
    bool stopSingleStreamingOutputGracefully(size_t index);

    // Recording (plugin-stream-recording.cpp)
    obs_data_t *createRecordingSettings(obs_data_t *settings, bool createFolder = false);
    void createAndStartRecordingOutput(obs_data_t *settings);
    // Needs ensureInfrastructure() first. True if the recording is active or pending on return.
    bool createAndStartRecordingOutputChecked(obs_data_t *settings);
    void stopRecordingOutput(bool pending = false);
    void restartRecordingOutput();

    // Replay buffer (plugin-replay-buffer.cpp)
    obs_data_t *createReplayBufferSettings(obs_data_t *settings);
    // createdOutput must be empty. It receives the output this call creates; once every lock is
    // released, the caller passes it to unregisterReplayBufferOutputHotkey().
    void createAndStartReplayBuffer(obs_data_t *settings, OBSWeakOutputAutoRelease &createdOutput);
    // Needs ensureInfrastructure() first. True if the replay buffer is active on return.
    bool createAndStartReplayBufferChecked(obs_data_t *settings, OBSWeakOutputAutoRelease &createdOutput);
    void stopReplayBufferOutput();

    // Running state mirror. Call this after writing a running flag. Calls no hotkey API.
    void updateRunningOutputs();

    // Predicates
    int countAliveStreamings();
    int countActiveStreamings();
    bool someStreamingsAwaitingReconnectTimeout();
    bool canPauseRecording();
    bool canAddChapterToRecording();
    bool hasRecordingWrittenSinceStart();
    bool canSplitRecording();

    // Hotkey synchronization. After construction, every libobs hotkey call and every access to
    // hotkeyBindingsCache, hotkeyCacheOwnedNames and hotkeyCacheUuid happens inside an
    // obs_hotkey_update_atomic() callback, which first calls rekeyHotkeyBindingsCache() when it
    // builds hotkey names or touches the cache.
    // A null settings reads the applied snapshot inside the sync pass.
    void syncHotkeys(obs_data_t *settings);
    virtual bool canRegisterHotkeys() = 0;
    void unregisterAllHotkeys();
    void updateHotkeyDescriptions(const QString &newName);
    void snapshotHotkeyBindings(obs_data_t *settings);

    // Hotkey helpers. Caller must hold the libobs hotkey mutex.
    void syncHotkeyGroups(obs_data_t *settings, bool registerAll);
    void syncFilterToggleHotkeys(bool desired);
    void syncStreamingAllHotkeys(bool desired);
    void syncStreamingSlotHotkeys(size_t index, bool desired);
    void syncRecordingHotkeys(bool desired);
    void syncReplayBufferHotkeys(bool desired);
    void captureRegisteredHotkeyBindings();
    void pruneHotkeyBindingsCache();
    void rekeyHotkeyBindingsCache();
    virtual bool beginHotkeyRegistration() = 0;
    virtual void endHotkeyRegistration() = 0;
    virtual obs_hotkey_id registerHotkey(const QString &fullName, const QString &description, obs_hotkey_func func) = 0;
    virtual obs_hotkey_pair_id registerHotkeyPair(
        const QString &fullName0, const QString &description0, const QString &fullName1, const QString &description1,
        obs_hotkey_active_func func0, obs_hotkey_active_func func1
    ) = 0;
    obs_hotkey_id registerHotkeyWithRestore(const QString &fullName, const QString &description, obs_hotkey_func func);
    obs_hotkey_pair_id registerHotkeyPairWithRestore(
        const QString &fullName0, const QString &description0, const QString &fullName1, const QString &description1,
        obs_hotkey_active_func func0, obs_hotkey_active_func func1
    );
    void unregisterHotkeyWithCapture(obs_hotkey_id &id, const QString &fullName);
    void unregisterHotkeyPairWithCapture(obs_hotkey_pair_id &id, const QString &fullName0, const QString &fullName1);

    // Hotkey name / description builders
    QString buildHotkeyName(const char *base) const;
    QString buildStreamingSlotHotkeyName(const char *base, size_t index) const;
    QString buildHotkeyDescription(const char *textKey) const;
    QString buildStreamingSlotHotkeyDescription(const char *textKey, size_t index) const;

    size_t findStreamingSlotByHotkeyPairId(obs_hotkey_pair_id id) const;
    void setAudioCapturesActive(bool active);
    void saveCallback(obs_data_t *settings);

    // Implemented in plugin-streaming.cpp
    bool isAnyStreamingUserEnabled() const;
    std::optional<CropRect> calculateCrop(uint32_t srcWidth, uint32_t srcHeight, obs_data_t *settings);
    QString applyFilenameFormatArgs(const QString &format, bool noSpace);
    QString
    resolveFilenameFormat(const QString &formatOverride, obs_data_t *settings, const char *formatKey, bool noSpace);

    // Implemented in plugin-streaming.cpp
    bool reconnectAttemptingTimedOut(size_t index = 0);
    bool reconnectStallDetected(size_t index = 0);
    bool someStreamingsStarting();
    int countEnabledStreamings(obs_data_t *settings);
    bool hasEnabledStreamings(obs_data_t *settings);
    bool isStreamingGroupEnabled(obs_data_t *settings);
    bool isStreamingEnabled(obs_data_t *settings, size_t index = 0);
    bool isWhipStreaming(obs_data_t *settings, size_t index = 0);
    bool hasEnabledWhipStreamings(obs_data_t *settings);
    // The reason why no WHIP slot can start with the settings, or an empty string.
    QString findWhipStartError(obs_data_t *settings);
    bool hasUsableAudioTrack(obs_data_t *settings);
    void logWhipError(obs_data_t *settings, const QString &error);
    // UI thread only. True when the slot is enabled and can start; logs why a WHIP slot cannot.
    bool canStartStreaming(obs_data_t *settings, size_t index);
    // UI thread only. True when a slot that can start is toggled on.
    bool hasStartableStreamings(obs_data_t *settings);

    // Implemented in plugin-stream-recording.cpp
    bool validateRecordingFormat(obs_data_t *settings);
    bool isRecordingEnabled(obs_data_t *settings);
    bool isSplitRecordingEnabled(obs_data_t *settings);
    bool splitRecording(obs_output_t *output);
    // Caller must not hold outputMutex, and must meet the splitRecording(obs_output_t *) precondition.
    void updateRecordingFormatAndSplit(obs_output_t *output, const QString &formatOverride);

    // Implemented in plugin-replay-buffer.cpp
    // Caller must not hold outputMutex, audioMutex or AppliedSettings::mutex.
    void unregisterReplayBufferOutputHotkey(obs_weak_output_t *output);
    bool isReplayBufferEnabled(obs_data_t *settings);

    // Implemented in plugin-ui.cpp
    void addApplyButton(obs_properties_t *props, const char *propName = "apply");
    void addPluginInfo(obs_properties_t *props);
    void addStreamingGroup(obs_properties_t *props);
    void addRecordingGroup(obs_properties_t *props);
    void addServices(obs_properties_t *props);
    void createServiceProperties(obs_properties_t *props, size_t index, bool visible = true);
    void createAudioTrackProperties(obs_properties_t *audioGroup, size_t track, bool visible = true);
    void addAudioGroup(obs_properties_t *props);
    void addAudioEncoderGroup(obs_properties_t *props);
    void addAdvancedSettingsGroup(obs_properties_t *props);
    void addReplayBufferGroup(obs_properties_t *props);
    void addVideoEncoderGroup(obs_properties_t *props);
    static void applyVideoEncoderDefaults(obs_data_t *settings);

    // Callbacks from obs core
    static bool onEnableFilterHotkeyPressed(void *data, obs_hotkey_pair_id id, obs_hotkey *hotkey, bool pressed);
    static bool onDisableFilterHotkeyPressed(void *data, obs_hotkey_pair_id id, obs_hotkey *hotkey, bool pressed);
    static void onSplitRecordingFileHotkeyPressed(void *data, obs_hotkey_id id, obs_hotkey *hotkey, bool pressed);
    static bool onPauseRecordingHotkeyPressed(void *data, obs_hotkey_pair_id id, obs_hotkey *hotkey, bool pressed);
    static bool onUnpauseRecordingHotkeyPressed(void *data, obs_hotkey_pair_id id, obs_hotkey *hotkey, bool pressed);
    static void
    onAddChapterToRecordingFileHotkeyPressed(void *data, obs_hotkey_id id, obs_hotkey *hotkey, bool pressed);
    static void onSaveReplayBufferHotkeyPressed(void *data, obs_hotkey_id id, obs_hotkey *hotkey, bool pressed);
    static void onEnableAllStreamingHotkeyPressed(void *data, obs_hotkey_id id, obs_hotkey *hotkey, bool pressed);
    static void onDisableAllStreamingHotkeyPressed(void *data, obs_hotkey_id id, obs_hotkey *hotkey, bool pressed);
    static bool
    onEnableStreamingServiceHotkeyPressed(void *data, obs_hotkey_pair_id id, obs_hotkey *hotkey, bool pressed);
    static bool
    onDisableStreamingServiceHotkeyPressed(void *data, obs_hotkey_pair_id id, obs_hotkey *hotkey, bool pressed);
    static bool onEnableRecordingHotkeyPressed(void *data, obs_hotkey_pair_id id, obs_hotkey *hotkey, bool pressed);
    static bool onDisableRecordingHotkeyPressed(void *data, obs_hotkey_pair_id id, obs_hotkey *hotkey, bool pressed);
    static bool onEnableReplayBufferHotkeyPressed(void *data, obs_hotkey_pair_id id, obs_hotkey *hotkey, bool pressed);
    static bool onDisableReplayBufferHotkeyPressed(void *data, obs_hotkey_pair_id id, obs_hotkey *hotkey, bool pressed);
    static void onReplayBufferSaved(void *data, calldata_t *cd);
    static void onOverrideReplayBufferFilenameFormat(void *data, calldata_t *cd);
    static void onOverrideRecordingFilenameFormat(void *data, calldata_t *cd);

    virtual void updateCallback(obs_data_t *settings) = 0;

    // The only conversion between an instance and the data pointer handed to OBS callbacks
    void *toCallbackData() { return this; }
    static void getDefaults(obs_data_t *settings);

    explicit BranchOutput(obs_data_t *settings, obs_source_t *source, QObject *parent = nullptr);
    // Completes construction from the settings handed to info.create. Calls no virtual hook.
    void initializeSettings(obs_data_t *settings, bool initialCreation, bool inheritRecentCrop);

signals:
    void outputUserEnabledChanged();
    void inputNameChanged(const QString &newName);

protected slots:
    void onIntervalTimerTimeout();

public:
    ~BranchOutput();

    OBSDataAutoRelease getAppliedSettings() { return appliedSettings.get(); }
    obs_source_t *getContextSource() const { return contextSource; }
    QString getName() const { return name; }
    OutputTypes listedOutputTypes(obs_data_t *settings);
    // Action. Only blanking is set for ROW_OUTPUT_NONE and for a streaming slot out of range.
    OutputControlState getOutputControlState(RowOutputType outputType, size_t streamingIndex);

    virtual bool isInputAvailable() const = 0;
    virtual QString getInputName() const = 0;
    virtual QString getInputUuid() const = 0;
    virtual void openSettings() = 0;

    // Per-output user intent setters/getters (thread-safe via std::atomic)
    // Streaming variants are implemented in plugin-streaming.cpp
    void setStreamingUserEnabled(size_t index, bool enabled);
    bool isStreamingUserEnabled(size_t index) const;
    void setRecordingUserEnabled(bool enabled);
    bool isRecordingUserEnabled() const { return recordingUserEnabled.load(std::memory_order_relaxed); }
    void setReplayBufferUserEnabled(bool enabled);
    bool isReplayBufferUserEnabled() const { return replayBufferUserEnabled.load(std::memory_order_relaxed); }

    // Actions (plugin-stream-recording.cpp, plugin-replay-buffer.cpp)
    bool splitRecording();
    bool pauseRecording();
    bool unpauseRecording();
    bool addChapterToRecording(QString chapterName = QString());
    bool saveReplayBuffer();

    static void pinOutputLineup(obs_data_t *settings);

    // The only conversion between an instance and the data pointer handed to OBS callbacks
    static BranchOutput *fromCallbackData(void *data) { return static_cast<BranchOutput *>(data); }

    // Implemented in plugin-ui.cpp
    static BranchOutputStatusDock *createOutputStatusDock();
};
