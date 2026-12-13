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

    friend class BranchOutputStatusDock;
    friend class OutputTableRow;

protected:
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

    struct BranchOutputAudioContext {
        AudioCapture *capture;
        OBSEncoderAutoRelease encoder;
        audio_t *audio;
        size_t mixIndex;
        bool streaming;
        bool recording;
        QString name;
    };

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

    struct OutputTypes {
        bool recording = false;
        bool replayBuffer = false;
        bool streaming[MAX_SERVICES] = {};
        bool anyStreaming() const;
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
    bool outputGracefullyStopping;
    bool streamingIndividualStopping;

    // Per-output user intent flags (persisted via save callback).
    // Atomic because setters are called from UI thread while saveCallback()
    // may be called from OBS core on a different thread.
    std::atomic<bool> streamingUserEnabled[MAX_SERVICES];
    std::atomic<bool> recordingUserEnabled;
    std::atomic<bool> replayBufferUserEnabled;

    // Filter source (Do not use OBSSourceAutoRelease)
    obs_source_t *contextSource;
    // Weak reference to contextSource, taken at construction. In info.destroy libobs may have freed
    // the source's own weak reference, so the stop paths must not call obs_source_get_weak_source().
    OBSWeakSourceAutoRelease contextWeak;

    // User choosed encoder
    OBSEncoderAutoRelease videoEncoder;

    // Video context
    OBSView view;
    video_t *videoOutput;
    // Set once ensureInfrastructure() has completed: videoOutput, videoEncoder and the audio
    // contexts are usable by the outputs. Guarded by outputMutex.
    bool infrastructureReady;
    // Set while this instance owns view and the video_t obtained from it. A video_t that is not
    // owned must be neither stopped nor removed by this instance. Guarded by outputMutex.
    bool videoOutputOwned;
    uint32_t width;
    uint32_t height;
    CropRectPreviewRenderer cropPreview;

    // Audio context
    pthread_mutex_t audioMutex; // Recursive mutex — protects audios[] capture pointers against audioFilterCallback
    BranchOutputAudioContext audios[MAX_AUDIO_MIXES];

    // Recording context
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

    // Replay buffer context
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

    void startOutput(obs_data_t *settings, int interlockType);
    void stopOutput();

    // The start helpers take the caller's applied-settings snapshot so one tick uses one copy.
    bool startStreamingIndividual(obs_data_t *applied);
    bool stopStreamingIndividual();
    bool startSingleStreamingIndividual(obs_data_t *applied, size_t index);
    bool stopSingleStreamingIndividual(size_t index);
    bool startRecordingIndividual(obs_data_t *applied);
    bool stopRecordingIndividual();
    bool startReplayBufferIndividual(obs_data_t *applied);
    bool stopReplayBufferIndividual();
    virtual void getSourceResolution(uint32_t &outWidth, uint32_t &outHeight) = 0;
    void determineOutputResolution(obs_data_t *settings, obs_video_info *ovi, const CropRect &crop);
    void loadProfile(obs_data_t *settings);
    void loadRecently(obs_data_t *settings, bool inheritCrop);
    void restartOutput(int interlockType);
    void stopOutputGracefully();

    // The status dock rows and the hotkey groups follow listedOutputTypes(): the output types enabled
    // in settings and the ones still running. None of these takes a lock.
    OutputTypes enabledOutputTypes(obs_data_t *settings);
    OutputTypes runningOutputTypes() const;
    OutputTypes listedOutputTypes(obs_data_t *settings);
    // UI thread, no plugin lock held.
    static void onRunningOutputsChanged(obs_weak_source_t *weak);

    // Input: what the outputs are built from
    virtual bool validateInput() = 0;
    virtual bool isInputAvailable() const = 0;
    virtual QString getInputName() const = 0;
    virtual QString getInputUuid() const = 0;
    virtual void acquireInputShowing() = 0;
    virtual void releaseInputShowing() = 0;
    virtual bool evaluateBlanking(obs_data_t *settings) = 0;
    // True when the input passes through a source's filter chain (filter audio, filter input, blanking)
    virtual bool hasFilterPipeline() const = 0;

    struct OutputControlState {
        BlankingState blanking = BLANKING_STATE_NONE;
        bool canSplit = false;
        bool canPause = false;
        bool canAddChapter = false;
    };
    // Each of these functions takes outputMutex for its whole body.
    bool anyStreamingActive();
    bool anyStreamingAlive();
    bool isAwaitingReconnectTimeout();
    void suspendRecording();
    OutputControlState getOutputControlState();

    // Functions that run with outputMutex held. The caller holds outputMutex; these functions
    // never take it themselves, start with outputMutex.checkHeld(__func__), and call no function
    // that takes it (audioMutex and AppliedSettings::mutex may be taken in lock order). The
    // overrides of the hooks below and BranchOutputFilter::setBlankingActive() follow the same
    // contract. A caller that does not hold outputMutex goes through a function that takes it.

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
    virtual BlankingState getBlankingState() const = 0;

    // Streaming (plugin-streaming.cpp)
    obs_data_t *createStreamingSettings(obs_data_t *settings, size_t index = 0);
    bool createStreamingOutput(obs_data_t *settings, size_t index = 0);
    void startStreamingOutput(size_t index = 0);
    void stopStreamingOutput(size_t index = 0);
    void reconnectStreamingOutput(size_t index = 0);
    // Needs ensureInfrastructure() first. True if any streaming output is active on return.
    bool createAndStartStreamingOutputs(obs_data_t *settings);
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

    // Per-output user intent setters/getters (thread-safe via std::atomic)
    // Streaming variants are implemented in plugin-streaming.cpp
    void setStreamingUserEnabled(size_t index, bool enabled);
    bool isStreamingUserEnabled(size_t index) const;
    bool isAnyStreamingUserEnabled() const;
    bool isAnyStreamingUserEnabled(obs_data_t *settings);
    void setRecordingUserEnabled(bool enabled);
    void setReplayBufferUserEnabled(bool enabled);
    bool isRecordingUserEnabled() const { return recordingUserEnabled.load(std::memory_order_relaxed); }
    bool isReplayBufferUserEnabled() const { return replayBufferUserEnabled.load(std::memory_order_relaxed); }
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

    // Implemented in plugin-stream-recording.cpp
    bool validateRecordingFormat(obs_data_t *settings);
    bool isRecordingEnabled(obs_data_t *settings);
    bool isSplitRecordingEnabled(obs_data_t *settings);
    bool splitRecording();
    bool splitRecording(obs_output_t *output);
    // Caller must not hold outputMutex, and must meet the splitRecording(obs_output_t *) precondition.
    void updateRecordingFormatAndSplit(obs_output_t *output, const QString &formatOverride);
    bool pauseRecording();
    bool unpauseRecording();
    bool addChapterToRecording(QString chapterName = QString());

    // Implemented in plugin-replay-buffer.cpp
    // Caller must not hold outputMutex, audioMutex or AppliedSettings::mutex.
    void unregisterReplayBufferOutputHotkey(obs_weak_output_t *output);
    bool isReplayBufferEnabled(obs_data_t *settings);
    bool saveReplayBuffer();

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

    virtual void openSettings() = 0;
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

    static void pinOutputLineup(obs_data_t *settings);

    // The only conversion between an instance and the data pointer handed to OBS callbacks
    static BranchOutput *fromCallbackData(void *data) { return static_cast<BranchOutput *>(data); }

    // Implemented in plugin-ui.cpp
    static BranchOutputStatusDock *createOutputStatusDock();
};
