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
#include <util/dstr.h>
#include <util/platform.h>
#include <obs.hpp>

#include <QMainWindow>

#include "plugin-support.h"
#include "plugin-main.hpp"

// Imitate obs-studio/UI/window-basic-settings.cpp
inline QString makeFormatToolTip()
{
    static const char *format_list[][2] = {
        {"1", "FilenameFormatting.TT.1"},       {"2", "FilenameFormatting.TT.2"},
        {"CCYY", "FilenameFormatting.TT.CCYY"}, {"YY", "FilenameFormatting.TT.YY"},
        {"MM", "FilenameFormatting.TT.MM"},     {"DD", "FilenameFormatting.TT.DD"},
        {"hh", "FilenameFormatting.TT.hh"},     {"mm", "FilenameFormatting.TT.mm"},
        {"ss", "FilenameFormatting.TT.ss"},     {"%", "FilenameFormatting.TT.Percent"},
        {"a", "FilenameFormatting.TT.a"},       {"A", "FilenameFormatting.TT.A"},
        {"b", "FilenameFormatting.TT.b"},       {"B", "FilenameFormatting.TT.B"},
        {"d", "FilenameFormatting.TT.d"},       {"H", "FilenameFormatting.TT.H"},
        {"I", "FilenameFormatting.TT.I"},       {"m", "FilenameFormatting.TT.m"},
        {"M", "FilenameFormatting.TT.M"},       {"p", "FilenameFormatting.TT.p"},
        {"s", "FilenameFormatting.TT.s"},       {"S", "FilenameFormatting.TT.S"},
        {"y", "FilenameFormatting.TT.y"},       {"Y", "FilenameFormatting.TT.Y"},
        {"z", "FilenameFormatting.TT.z"},       {"Z", "FilenameFormatting.TT.Z"},
        {"FPS", "FilenameFormatting.TT.FPS"},   {"CRES", "FilenameFormatting.TT.CRES"},
        {"ORES", "FilenameFormatting.TT.ORES"}, {"VF", "FilenameFormatting.TT.VF"},
    };

    QString html = "<table>";

    for (auto f : format_list) {
        html += "<tr><th align='left'>%";
        html += f[0];
        html += "</th><td>";
        html += QTStr(f[1]);
        html += "</td></tr>";
    }

    html += "</table>";
    return html;
}

//--- BranchOutputFiilter class ---//

void BranchOutput::getDefaults(obs_data_t *defaults)
{
    obs_log(LOG_DEBUG, "Default settings applying.");

    auto config = obs_frontend_get_profile_config();

    const char *videoEncoderId;
    const char *audioEncoderId;
    uint64_t audioBitrate;
    const char *recFormat;
    bool recSplitFile = false;
    const char *recSplitFileType = "Time";
    uint64_t recSplitFileTimeMins = 15;
    uint64_t recSplitFileSizeMb = 2048;
    bool fileNameWithoutSpace = true;
    const char *mux;

    // Capture values from OBS settings
    if (isAdvancedMode(config)) {
        videoEncoderId = config_get_string(config, "AdvOut", "Encoder");
        audioEncoderId = config_get_string(config, "AdvOut", "AudioEncoder");
        audioBitrate = config_get_uint(config, "AdvOut", "FFABitrate");
        recFormat = config_get_string(config, "AdvOut", "RecFormat2");
        recSplitFile = config_get_bool(config, "AdvOut", "RecSplitFile");
        recSplitFileTimeMins = config_get_uint(config, "AdvOut", "RecSplitFileTime");
        recSplitFileSizeMb = config_get_uint(config, "AdvOut", "RecSplitFileSize");
        fileNameWithoutSpace = config_get_bool(config, "AdvOut", "RecFileNameWithoutSpace");
        mux = config_get_string(config, "AdvOut", "RecMuxerCustom");
    } else {
        videoEncoderId = getSimpleVideoEncoder(config_get_string(config, "SimpleOutput", "StreamEncoder"));
        audioEncoderId = getSimpleAudioEncoder(config_get_string(config, "SimpleOutput", "StreamAudioEncoder"));
        audioBitrate = config_get_uint(config, "SimpleOutput", "ABitrate");
        recFormat = config_get_string(config, "SimpleOutput", "RecFormat2");
        fileNameWithoutSpace = config_get_bool(config, "SimpleOutput", "FileNameWithoutSpace");
        mux = config_get_string(config, "SimpleOutput", "MuxerCustom");
    }

    const char *splitFileValue = "";
    if (recSplitFile && strcmp(recSplitFileType, "Manual")) {
        if (!strcmp(recSplitFileType, "Size")) {
            splitFileValue = "by_size";
        } else if (!strcmp(recSplitFileType, "Time")) {
            splitFileValue = "by_time";
        } else {
            splitFileValue = "manual";
        }
    }
    obs_data_set_default_string(defaults, "split_file", splitFileValue);

    obs_data_set_default_string(defaults, "audio_encoder", audioEncoderId);
    obs_data_set_default_string(defaults, "video_encoder", videoEncoderId);
    obs_data_set_default_int(defaults, "audio_bitrate", audioBitrate);
    obs_data_set_default_bool(defaults, "streaming_enabled", false);
    for (size_t i = 0; i < MAX_SERVICES; i++) {
        obs_data_set_default_string(
            defaults, qUtf8Printable(getIndexedPropNameFormat(i).arg("service_type")), STREAMING_SERVICE_CUSTOM
        );
    }
    obs_data_set_default_bool(defaults, "stream_recording", false);
    obs_data_set_default_bool(defaults, "use_profile_recording_path", false);
    obs_data_set_default_string(defaults, "audio_source", "master_track");
    obs_data_set_default_int(defaults, "audio_track", 1);
    obs_data_set_default_string(defaults, "audio_dest", "both");
    obs_data_set_default_string(defaults, "audio_source_2", "disabled");
    obs_data_set_default_int(defaults, "audio_track_2", 1);
    obs_data_set_default_string(defaults, "audio_dest_2", "both");
    obs_data_set_default_string(defaults, "audio_source_3", "disabled");
    obs_data_set_default_int(defaults, "audio_track_3", 1);
    obs_data_set_default_string(defaults, "audio_dest_3", "both");
    obs_data_set_default_string(defaults, "audio_source_4", "disabled");
    obs_data_set_default_int(defaults, "audio_track_4", 1);
    obs_data_set_default_string(defaults, "audio_dest_4", "both");
    obs_data_set_default_string(defaults, "audio_source_5", "disabled");
    obs_data_set_default_int(defaults, "audio_track_5", 1);
    obs_data_set_default_string(defaults, "audio_dest_5", "both");
    obs_data_set_default_string(defaults, "audio_source_6", "disabled");
    obs_data_set_default_int(defaults, "audio_track_6", 1);
    obs_data_set_default_string(defaults, "audio_dest_6", "both");
    obs_data_set_default_int(defaults, "custom_width", config_get_int(config, "Video", "OutputCX"));
    obs_data_set_default_int(defaults, "custom_height", config_get_int(config, "Video", "OutputCY"));
    obs_data_set_default_bool(defaults, "no_space_filename", fileNameWithoutSpace);
    obs_data_set_default_string(defaults, "rec_format", recFormat);
    obs_data_set_default_int(defaults, "split_file_time_mins", recSplitFileTimeMins);
    obs_data_set_default_int(defaults, "split_file_size_mb", recSplitFileSizeMb);
    obs_data_set_default_bool(defaults, "keep_output_base_resolution", false);
    obs_data_set_default_bool(defaults, "suspend_recording_when_source_collapsed", false);
    obs_data_set_default_bool(defaults, "blank_when_not_visible", false);
    obs_data_set_default_bool(defaults, "mute_audio_when_blank", false);
    obs_data_set_default_string(defaults, "video_source_type", "source");
    obs_data_set_default_string(defaults, "crop_type", "none");
    obs_data_set_default_int(defaults, "crop_rel_top", 0);
    obs_data_set_default_int(defaults, "crop_rel_right", 0);
    obs_data_set_default_int(defaults, "crop_rel_bottom", 0);
    obs_data_set_default_int(defaults, "crop_rel_left", 0);
    obs_data_set_default_int(defaults, "crop_abs_x", 0);
    obs_data_set_default_int(defaults, "crop_abs_y", 0);
    obs_data_set_default_int(defaults, "crop_abs_width", 0);
    obs_data_set_default_int(defaults, "crop_abs_height", 0);
    obs_data_set_default_int(defaults, "fps_divider", 1);
    obs_data_set_default_string(defaults, "rec_muxer_custom", mux);

    auto path = getProfileRecordingPath(config);
    obs_data_set_default_string(defaults, "path", path);

    // Override filename_formatting
    auto filenameFormatting = QString("%1 %2 ") + QString(config_get_string(config, "Output", "FilenameFormatting"));
    obs_data_set_default_string(defaults, "filename_formatting", qUtf8Printable(filenameFormatting));

    // Replay buffer defaults
    obs_data_set_default_bool(defaults, "replay_buffer", false);
    obs_data_set_default_int(defaults, "replay_buffer_duration", 20);
    obs_data_set_default_bool(defaults, "replay_buffer_use_profile_path", false);
    obs_data_set_default_string(defaults, "replay_buffer_path", path);
    obs_data_set_default_string(defaults, "replay_buffer_filename_formatting", qUtf8Printable(filenameFormatting));
    obs_data_set_default_bool(defaults, "replay_buffer_no_space_filename", fileNameWithoutSpace);
    // The replay_buffer output is ffmpeg based, so hybrid formats fall back to their plain container
    const char *rbFormat = recFormat;
    if (rbFormat && !strcmp(rbFormat, "hybrid_mp4")) {
        rbFormat = "mp4";
    } else if (rbFormat && !strcmp(rbFormat, "hybrid_mov")) {
        rbFormat = "mov";
    }
    obs_data_set_default_string(defaults, "replay_buffer_format", rbFormat);

    // Per-output user intent defaults (not shown in UI, persisted in settings)
    for (size_t i = 0; i < MAX_SERVICES; i++) {
        auto key = QString("streaming_output_enabled_%1").arg(i);
        obs_data_set_default_bool(defaults, qUtf8Printable(key), true);
    }
    obs_data_set_default_bool(defaults, "recording_output_enabled", true);
    obs_data_set_default_bool(defaults, "replay_buffer_output_enabled", true);

    obs_log(LOG_INFO, "Default settings applied.");
}

void BranchOutput::addApplyButton(obs_properties_t *props, const char *propName)
{
    obs_properties_add_button2(
        props, propName, obs_module_text("Apply"),
        [](obs_properties_t *, obs_property_t *, void *param) {
            auto filter = fromCallbackData(param);

            // Force filter activation
            filter->initialized = true;

            OBSDataAutoRelease settings = obs_source_get_settings(filter->contextSource);
            filter->updateCallback(settings);

            return true;
        },
        toCallbackData()
    );
}

void BranchOutput::addPluginInfo(obs_properties_t *props)
{
    char plugin_info_format[] = "<a href=\"https://github.com/OPENSPHERE-Inc/branch-output\">Branch Output</a> (v%s) "
                                "developed by <a href=\"https://opensphere.co.jp\">OPENSPHERE Inc.</a>";

    size_t buffer_size = sizeof(plugin_info_format) + strlen(PLUGIN_VERSION);
    auto plugin_info_text = (char *)bzalloc(buffer_size);
    snprintf(plugin_info_text, buffer_size, plugin_info_format, PLUGIN_VERSION);

    obs_properties_add_text(props, "plugin_info", plugin_info_text, OBS_TEXT_INFO);

    bfree(plugin_info_text);
}

static void updateServiceVisibility(obs_properties_t *props, obs_data_t *settings);

// index 0: No prefix on prop names (for compatibility)
// index 1~: "service_x." prefix on prop names
void BranchOutput::createServiceProperties(obs_properties_t *props, size_t index, bool visible)
{
    QString propNameFormat = getIndexedPropNameFormat(index);

    // Add gap line
    auto gap = obs_properties_add_text(props, qUtf8Printable(propNameFormat.arg("service_group")), "", OBS_TEXT_INFO);
    obs_property_set_visible(gap, visible);

    auto serviceType = obs_properties_add_list(
        props, qUtf8Printable(propNameFormat.arg("service_type")), obs_module_text("ServiceType"), OBS_COMBO_TYPE_LIST,
        OBS_COMBO_FORMAT_STRING
    );
    obs_property_list_add_string(serviceType, obs_module_text("ServiceType.Custom"), STREAMING_SERVICE_CUSTOM);
    auto whipItem =
        obs_property_list_add_string(serviceType, obs_module_text("ServiceType.Whip"), STREAMING_SERVICE_WHIP);
    if (!isWhipAvailable()) {
        // Keep the item, so that a saved WHIP slot still shows its type
        obs_property_list_item_disable(serviceType, whipItem, true);
    }
    obs_property_set_visible(serviceType, visible);
    obs_property_set_modified_callback2(
        serviceType,
        [](void *, obs_properties_t *_props, obs_property_t *, obs_data_t *settings) {
            updateServiceVisibility(_props, settings);
            return true;
        },
        nullptr
    );

    auto server = obs_properties_add_text(
        props, qUtf8Printable(propNameFormat.arg("server")), qUtf8Printable(QTStr("Server%1").arg(index + 1)),
        OBS_TEXT_DEFAULT
    );
    obs_property_set_visible(server, visible);

    auto key = obs_properties_add_text(
        props, qUtf8Printable(propNameFormat.arg("key")), obs_module_text("Key"), OBS_TEXT_PASSWORD
    );
    obs_property_set_visible(key, visible);

    auto bearerToken = obs_properties_add_text(
        props, qUtf8Printable(propNameFormat.arg("bearer_token")), obs_module_text("BearerToken"), OBS_TEXT_PASSWORD
    );
    obs_property_set_visible(bearerToken, false);

    auto whipNote = obs_properties_add_text(
        props, qUtf8Printable(propNameFormat.arg("whip_note")), obs_module_text("WhipNote"), OBS_TEXT_INFO
    );
    obs_property_set_visible(whipNote, false);

    auto useAuth = obs_properties_add_bool(
        props, qUtf8Printable(propNameFormat.arg("use_auth")), obs_module_text("UseAuthentication")
    );
    obs_property_set_visible(useAuth, visible);

    auto username = obs_properties_add_text(
        props, qUtf8Printable(propNameFormat.arg("username")), obs_module_text("Username"), OBS_TEXT_DEFAULT
    );
    obs_property_set_visible(username, false);

    auto password = obs_properties_add_text(
        props, qUtf8Printable(propNameFormat.arg("password")), obs_module_text("Password"), OBS_TEXT_PASSWORD
    );
    obs_property_set_visible(password, false);

    obs_property_set_modified_callback2(
        useAuth,
        [](void *, obs_properties_t *_props, obs_property_t *, obs_data_t *settings) {
            updateServiceVisibility(_props, settings);
            return true;
        },
        nullptr
    );
}

static void updateServiceVisibility(obs_properties_t *props, obs_data_t *settings)
{
    auto streamingEnabled = obs_data_get_bool(settings, "streaming_enabled");
    auto count = obs_data_get_int(settings, "service_count");

    for (int i = 0; i < MAX_SERVICES; i++) {
        QString propNameFormat = getIndexedPropNameFormat(i);
        bool visible = streamingEnabled && i < count;
        auto useAuth = obs_data_get_bool(settings, qUtf8Printable(propNameFormat.arg("use_auth")));
        bool whip = !strcmp(
            obs_data_get_string(settings, qUtf8Printable(propNameFormat.arg("service_type"))), STREAMING_SERVICE_WHIP
        );

        obs_property_set_visible(
            obs_properties_get(props, qUtf8Printable(propNameFormat.arg("service_group"))), visible
        );
        obs_property_set_visible(obs_properties_get(props, qUtf8Printable(propNameFormat.arg("service_type"))), visible);
        obs_property_set_visible(obs_properties_get(props, qUtf8Printable(propNameFormat.arg("server"))), visible);
        obs_property_set_visible(obs_properties_get(props, qUtf8Printable(propNameFormat.arg("key"))), visible && !whip);
        obs_property_set_visible(
            obs_properties_get(props, qUtf8Printable(propNameFormat.arg("use_auth"))), visible && !whip
        );
        obs_property_set_visible(
            obs_properties_get(props, qUtf8Printable(propNameFormat.arg("username"))), visible && !whip && useAuth
        );
        obs_property_set_visible(
            obs_properties_get(props, qUtf8Printable(propNameFormat.arg("password"))), visible && !whip && useAuth
        );
        obs_property_set_visible(
            obs_properties_get(props, qUtf8Printable(propNameFormat.arg("bearer_token"))), visible && whip
        );
        obs_property_set_visible(
            obs_properties_get(props, qUtf8Printable(propNameFormat.arg("whip_note"))), visible && whip
        );
    }
}

void BranchOutput::addServices(obs_properties_t *props)
{
    auto serviceCountList = obs_properties_add_list(
        props, "service_count", obs_module_text("ServiceCount"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT
    );

    for (int n = 1; n <= MAX_SERVICES; n++) {
        obs_property_list_add_int(serviceCountList, qUtf8Printable(QString("%1").arg(n)), n);
    }

    createServiceProperties(props, 0);
    for (size_t i = 1; i < MAX_SERVICES; i++) {
        createServiceProperties(props, i, false);
    }

    obs_property_set_modified_callback2(
        serviceCountList,
        [](void *, obs_properties_t *_props, obs_property_t *, obs_data_t *settings) {
            updateServiceVisibility(_props, settings);
            return true;
        },
        nullptr
    );
}

void BranchOutput::addStreamingGroup(obs_properties_t *props)
{
    auto streamingGroup = obs_properties_create();

    // Description text shown when group is unchecked
    obs_properties_add_text(
        streamingGroup, "streaming_description", obs_module_text("StreamingDescription"), OBS_TEXT_INFO
    );

    // Add multi services properties
    addServices(streamingGroup);

    // Group with checkable toggle
    auto streamingProp = obs_properties_add_group(
        props, "streaming_enabled", obs_module_text("Streaming"), OBS_GROUP_CHECKABLE, streamingGroup
    );

    // Hide group contents when unchecked
    obs_property_set_modified_callback2(
        streamingProp,
        [](void *, obs_properties_t *_props, obs_property_t *, obs_data_t *settings) {
            auto _streamingEnabled = obs_data_get_bool(settings, "streaming_enabled");
            obs_property_set_visible(obs_properties_get(_props, "streaming_description"), !_streamingEnabled);
            obs_property_set_visible(obs_properties_get(_props, "service_count"), _streamingEnabled);
            updateServiceVisibility(_props, settings);
            obs_property_set_visible(obs_properties_get(_props, "apply1"), _streamingEnabled);
            return true;
        },
        nullptr
    );

    addApplyButton(props, "apply1");
}

void BranchOutput::addRecordingGroup(obs_properties_t *props)
{
    auto recordingGroup = obs_properties_create();

    // Description text shown when group is unchecked
    obs_properties_add_text(
        recordingGroup, "recording_description", obs_module_text("RecordingDescription"), OBS_TEXT_INFO
    );

    //--- Recording options ---//
    auto useProfilePath = obs_properties_add_bool(
        recordingGroup, "use_profile_recording_path", obs_module_text("UseProfileRecordingPath")
    );

    auto useProfilePathChangeHandler = [](void *, obs_properties_t *_props, obs_property_t *, obs_data_t *settings) {
        auto _useProfilePath = obs_data_get_bool(settings, "use_profile_recording_path");
        obs_property_set_enabled(obs_properties_get(_props, "path"), !_useProfilePath);
        return true;
    };
    obs_property_set_modified_callback2(useProfilePath, useProfilePathChangeHandler, nullptr);

    obs_properties_add_path(recordingGroup, "path", obs_module_text("Path"), OBS_PATH_DIRECTORY, nullptr, nullptr);
    auto filenameFormatting = obs_properties_add_text(
        recordingGroup, "filename_formatting", obs_module_text("FilenameFormatting"), OBS_TEXT_DEFAULT
    );
    obs_property_set_long_description(filenameFormatting, qUtf8Printable(makeFormatToolTip()));
    obs_properties_add_bool(recordingGroup, "no_space_filename", obs_module_text("NoSpaceFileName"));

    // Only support limited formats
    auto fileFormatList = obs_properties_add_list(
        recordingGroup, "rec_format", obs_module_text("VideoFormat"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING
    );
    obs_property_list_add_string(fileFormatList, obs_module_text("MKV"), "mkv");
    obs_property_list_add_string(fileFormatList, obs_module_text("MP4"), "mp4");
    obs_property_list_add_string(fileFormatList, obs_module_text("fMP4"), "fragmented_mp4");
    obs_property_list_add_string(fileFormatList, obs_module_text("hMP4"), "hybrid_mp4"); // beta
    obs_property_list_add_string(fileFormatList, obs_module_text("MOV"), "mov");
    obs_property_list_add_string(fileFormatList, obs_module_text("fMOV"), "fragmented_mov");
    obs_property_list_add_string(fileFormatList, obs_module_text("hMOV"), "hybrid_mov");
    obs_property_list_add_string(fileFormatList, obs_module_text("TS"), "mpegts");
    obs_property_set_long_description(fileFormatList, obs_module_text("VideoFormatNote"));

    // Disable instead of hiding: an unlisted saved value would be overwritten with the first item
    for (size_t i = 0; i < obs_property_list_item_count(fileFormatList); i++) {
        auto outputId = getNativeMuxerOutputId(obs_property_list_item_string(fileFormatList, i));
        if (outputId && !isOutputTypeRegistered(outputId)) {
            obs_property_list_item_disable(fileFormatList, i, true);
        }
    }

    auto splitFileList = obs_properties_add_list(
        recordingGroup, "split_file", obs_module_text("SplitFile"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING
    );
    obs_property_list_add_string(splitFileList, obs_module_text("SplitFile.NoSplit"), "");
    obs_property_list_add_string(splitFileList, obs_module_text("SplitFile.ByTime"), "by_time");
    obs_property_list_add_string(splitFileList, obs_module_text("SplitFile.BySize"), "by_size");
    obs_property_list_add_string(splitFileList, obs_module_text("SplitFile.Manual"), "manual");

    auto splitFileChangeHandler = [](void *, obs_properties_t *_props, obs_property_t *, obs_data_t *settings) {
        auto splitFile = obs_data_get_string(settings, "split_file");
        obs_property_set_visible(obs_properties_get(_props, "split_file_time_mins"), !strcmp(splitFile, "by_time"));
        obs_property_set_visible(obs_properties_get(_props, "split_file_size_mb"), !strcmp(splitFile, "by_size"));
        return true;
    };
    obs_property_set_modified_callback2(splitFileList, splitFileChangeHandler, nullptr);

    obs_properties_add_int(recordingGroup, "split_file_time_mins", obs_module_text("SplitFile.Time"), 1, 525600, 1);
    obs_properties_add_int(recordingGroup, "split_file_size_mb", obs_module_text("SplitFile.Size"), 1, 1073741824, 1);

    // Mux custom setting
    obs_properties_add_text(
        recordingGroup, "rec_muxer_custom", obs_module_text("CustomMuxerSettings"), OBS_TEXT_DEFAULT
    );

    // Pausing settings
    if (hasFilterPipeline()) {
        auto suspendRecordingWhenSourceCollapsed = obs_properties_add_bool(
            recordingGroup, "suspend_recording_when_source_collapsed",
            obs_module_text("SuspendRecordingWhenSourceCollapsed")
        );
        obs_property_set_long_description(
            suspendRecordingWhenSourceCollapsed, obs_module_text("SuspendRecordingWhenSourceCollapsedNote")
        );
    }

    // Group with checkable toggle (reuse stream_recording key for backward compat)
    auto recordingProp = obs_properties_add_group(
        props, "stream_recording", obs_module_text("StreamRecording"), OBS_GROUP_CHECKABLE, recordingGroup
    );

    // Hide group contents when unchecked
    obs_property_set_modified_callback2(
        recordingProp,
        [](void *, obs_properties_t *_props, obs_property_t *, obs_data_t *settings) {
            auto _recordingEnabled = obs_data_get_bool(settings, "stream_recording");
            obs_property_set_visible(obs_properties_get(_props, "recording_description"), !_recordingEnabled);
            obs_property_set_visible(obs_properties_get(_props, "use_profile_recording_path"), _recordingEnabled);
            obs_property_set_visible(obs_properties_get(_props, "path"), _recordingEnabled);
            obs_property_set_visible(obs_properties_get(_props, "filename_formatting"), _recordingEnabled);
            obs_property_set_visible(obs_properties_get(_props, "no_space_filename"), _recordingEnabled);
            obs_property_set_visible(obs_properties_get(_props, "rec_format"), _recordingEnabled);
            obs_property_set_visible(obs_properties_get(_props, "split_file"), _recordingEnabled);
            obs_property_set_visible(obs_properties_get(_props, "rec_muxer_custom"), _recordingEnabled);
            obs_property_set_visible(
                obs_properties_get(_props, "suspend_recording_when_source_collapsed"), _recordingEnabled
            );

            auto splitFile = obs_data_get_string(settings, "split_file");
            obs_property_set_visible(
                obs_properties_get(_props, "split_file_time_mins"), _recordingEnabled && !strcmp(splitFile, "by_time")
            );
            obs_property_set_visible(
                obs_properties_get(_props, "split_file_size_mb"), _recordingEnabled && !strcmp(splitFile, "by_size")
            );
            obs_property_set_visible(obs_properties_get(_props, "apply2"), _recordingEnabled);
            return true;
        },
        nullptr
    );

    addApplyButton(props, "apply2");
}

void BranchOutput::addAdvancedSettingsGroup(obs_properties_t *props)
{
    auto advancedGroup = obs_properties_create();

    // Source resolution trackability
    auto keepOutputBaseResolution = obs_properties_add_bool(
        advancedGroup, "keep_output_base_resolution", obs_module_text("KeepOutputBaseResolution")
    );
    obs_property_set_long_description(keepOutputBaseResolution, obs_module_text("KeepOutputBaseResolutionNote"));

    if (hasFilterPipeline()) {
        auto blankWhenNotVisible =
            obs_properties_add_bool(advancedGroup, "blank_when_not_visible", obs_module_text("BlankWhenNotVisible"));
        obs_property_set_long_description(blankWhenNotVisible, obs_module_text("BlankWhenNotVisibleNote"));

        auto muteAudioWhenBlank =
            obs_properties_add_bool(advancedGroup, "mute_audio_when_blank", obs_module_text("MuteAudioWhenBlank"));
        obs_property_set_long_description(muteAudioWhenBlank, obs_module_text("MuteAudioWhenBlankNote"));
        obs_property_set_enabled(muteAudioWhenBlank, false);

        obs_property_set_modified_callback2(
            blankWhenNotVisible,
            [](void *, obs_properties_t *_props, obs_property_t *, obs_data_t *settings) {
                bool enabled = obs_data_get_bool(settings, "blank_when_not_visible");
                obs_property_set_enabled(obs_properties_get(_props, "mute_audio_when_blank"), enabled);
                return true;
            },
            nullptr
        );
    }

    obs_properties_add_group(
        props, "advanced_settings", obs_module_text("AdvancedSettings"), OBS_GROUP_NORMAL, advancedGroup
    );
}

static void updateReplayBufferEstimate(obs_properties_t *props, obs_data_t *settings)
{
    auto estimateProp = obs_properties_get(props, "replay_buffer_estimate");
    if (!estimateProp) {
        return;
    }

    auto seconds = obs_data_get_int(settings, "replay_buffer_duration");
    auto vbitrate = obs_data_get_int(settings, "bitrate");
    auto abitrate = obs_data_get_int(settings, "audio_bitrate");

    if (vbitrate > 0 || abitrate > 0) {
        int64_t memMB = int64_t(seconds) * int64_t(vbitrate + abitrate) * 1000 / 8 / 1024 / 1024;
        if (memMB < 1) {
            memMB = 1;
        }
        char buf[256];
        snprintf(buf, sizeof(buf), obs_module_text("ReplayBufferEstimate"), static_cast<int>(memMB));
        obs_property_set_description(estimateProp, buf);
    } else {
        obs_property_set_description(estimateProp, obs_module_text("ReplayBufferEstimateUnknown"));
    }
}

void BranchOutput::addReplayBufferGroup(obs_properties_t *props)
{
    auto replayBufferGroup = obs_properties_create();

    // Description text shown when group is unchecked
    obs_properties_add_text(
        replayBufferGroup, "replay_buffer_description", obs_module_text("ReplayBufferDescription"), OBS_TEXT_INFO
    );

    obs_properties_add_int(
        replayBufferGroup, "replay_buffer_duration", obs_module_text("ReplayBufferDuration"), 1, 21600, 1
    );

    // Estimated memory usage checkbox (checking triggers recalculation)
    auto rbEstimate = obs_properties_add_bool(
        replayBufferGroup, "replay_buffer_estimate", obs_module_text("ReplayBufferEstimate.Show")
    );
    obs_property_set_long_description(rbEstimate, obs_module_text("ReplayBufferEstimate.ToolTip"));
    obs_property_set_modified_callback2(
        rbEstimate,
        [](void *, obs_properties_t *_props, obs_property_t *, obs_data_t *settings) {
            if (obs_data_get_bool(settings, "replay_buffer_estimate")) {
                updateReplayBufferEstimate(_props, settings);
            } else {
                obs_property_set_description(
                    obs_properties_get(_props, "replay_buffer_estimate"), obs_module_text("ReplayBufferEstimate.Show")
                );
            }
            return true;
        },
        nullptr
    );

    //--- Replay buffer path settings ---//
    auto rbUseProfilePath = obs_properties_add_bool(
        replayBufferGroup, "replay_buffer_use_profile_path", obs_module_text("UseProfileRecordingPath")
    );
    auto rbUseProfilePathChangeHandler = [](void *, obs_properties_t *_props, obs_property_t *, obs_data_t *settings) {
        auto _useProfilePath = obs_data_get_bool(settings, "replay_buffer_use_profile_path");
        obs_property_set_enabled(obs_properties_get(_props, "replay_buffer_path"), !_useProfilePath);
        return true;
    };
    obs_property_set_modified_callback2(rbUseProfilePath, rbUseProfilePathChangeHandler, nullptr);

    obs_properties_add_path(
        replayBufferGroup, "replay_buffer_path", obs_module_text("Path"), OBS_PATH_DIRECTORY, nullptr, nullptr
    );
    auto rbFilenameFormatting = obs_properties_add_text(
        replayBufferGroup, "replay_buffer_filename_formatting", obs_module_text("FilenameFormatting"), OBS_TEXT_DEFAULT
    );
    obs_property_set_long_description(rbFilenameFormatting, qUtf8Printable(makeFormatToolTip()));
    obs_properties_add_bool(replayBufferGroup, "replay_buffer_no_space_filename", obs_module_text("NoSpaceFileName"));

    //--- Replay buffer format (replay_buffer output compatible formats only) ---//
    auto rbFormatList = obs_properties_add_list(
        replayBufferGroup, "replay_buffer_format", obs_module_text("VideoFormat"), OBS_COMBO_TYPE_LIST,
        OBS_COMBO_FORMAT_STRING
    );
    obs_property_list_add_string(rbFormatList, obs_module_text("MKV"), "mkv");
    obs_property_list_add_string(rbFormatList, obs_module_text("MP4"), "mp4");
    obs_property_list_add_string(rbFormatList, obs_module_text("fMP4"), "fragmented_mp4");
    obs_property_list_add_string(rbFormatList, obs_module_text("MOV"), "mov");
    obs_property_list_add_string(rbFormatList, obs_module_text("fMOV"), "fragmented_mov");
    obs_property_list_add_string(rbFormatList, obs_module_text("TS"), "mpegts");

    // Hotkey registration note (shown when replay buffer is enabled)
    auto rbHotkeyNote = obs_properties_add_text(
        replayBufferGroup, "replay_buffer_hotkey_note", obs_module_text("ReplayBufferHotkeyNote"), OBS_TEXT_INFO
    );
    obs_property_set_visible(rbHotkeyNote, false);

    // Group with checkable toggle
    auto replayBufferProp = obs_properties_add_group(
        props, "replay_buffer", obs_module_text("ReplayBuffer"), OBS_GROUP_CHECKABLE, replayBufferGroup
    );

    // Hide group contents when unchecked
    obs_property_set_modified_callback2(
        replayBufferProp,
        [](void *, obs_properties_t *_props, obs_property_t *, obs_data_t *settings) {
            auto _replayBufferEnabled = obs_data_get_bool(settings, "replay_buffer");
            obs_property_set_visible(obs_properties_get(_props, "replay_buffer_description"), !_replayBufferEnabled);
            obs_property_set_visible(obs_properties_get(_props, "replay_buffer_duration"), _replayBufferEnabled);
            obs_property_set_visible(obs_properties_get(_props, "replay_buffer_estimate"), _replayBufferEnabled);
            obs_property_set_visible(obs_properties_get(_props, "replay_buffer_use_profile_path"), _replayBufferEnabled);
            obs_property_set_visible(obs_properties_get(_props, "replay_buffer_path"), _replayBufferEnabled);
            obs_property_set_visible(
                obs_properties_get(_props, "replay_buffer_filename_formatting"), _replayBufferEnabled
            );
            obs_property_set_visible(
                obs_properties_get(_props, "replay_buffer_no_space_filename"), _replayBufferEnabled
            );
            obs_property_set_visible(obs_properties_get(_props, "replay_buffer_format"), _replayBufferEnabled);
            obs_property_set_visible(obs_properties_get(_props, "replay_buffer_hotkey_note"), _replayBufferEnabled);
            obs_property_set_visible(obs_properties_get(_props, "apply3"), _replayBufferEnabled);
            return true;
        },
        nullptr
    );

    addApplyButton(props, "apply3");
}

void BranchOutput::createAudioTrackProperties(obs_properties_t *audioGroup, size_t track, bool visible)
{
    auto propNameFormat = getIndexedPropNameFormat(track, 1);

    if (track > 1) {
        // Add gap line (Except track 1)
        obs_properties_add_text(
            audioGroup, qUtf8Printable(propNameFormat.arg("multitrack_audio_group")), "", OBS_TEXT_INFO
        );
    }

    auto audioSourceList = obs_properties_add_list(
        audioGroup, qUtf8Printable(propNameFormat.arg("audio_source")),
        qUtf8Printable(QTStr("TrackSource%1").arg(track)), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING
    );
    obs_property_set_visible(audioSourceList, visible);
    obs_property_set_long_description(audioSourceList, obs_module_text("AudioSourceNote"));

    if (track > 1) {
        // Upper tracks can be disabled individually
        obs_property_list_add_string(audioSourceList, obs_module_text("TrackDisabled"), "disabled");
    }
    obs_property_list_add_string(audioSourceList, obs_module_text("NoAudio"), "no_audio");
    obs_property_list_add_string(audioSourceList, obs_module_text("MasterTrack"), "master_track");
    if (hasFilterPipeline()) {
        obs_property_list_add_string(audioSourceList, obs_module_text("FilterAudio"), "filter");
    }
    obs_enum_sources(
        [](void *param, obs_source_t *source) {
            auto prop = (obs_property_t *)param;
            const uint32_t flags = obs_source_get_output_flags(source);
            if (flags & OBS_SOURCE_AUDIO) {
                obs_property_list_add_string(prop, obs_source_get_name(source), obs_source_get_uuid(source));
            }
            return true;
        },
        audioSourceList
    );
    obs_property_set_modified_callback2(
        audioSourceList,
        [](void *, obs_properties_t *_props, obs_property_t *_audioSourceList, obs_data_t *settings) {
            size_t _track = 1;
            auto _audioSourceListName = obs_property_name(_audioSourceList);
            sscanf(_audioSourceListName, "audio_source_%zu", &_track);

            auto _propNameFormat = getIndexedPropNameFormat(_track, 1);

            auto audioSource = obs_data_get_string(settings, _audioSourceListName);
            obs_property_set_enabled(
                obs_properties_get(_props, qUtf8Printable(_propNameFormat.arg("audio_track"))),
                !strcmp(audioSource, "master_track")
            );
            obs_property_set_enabled(
                obs_properties_get(_props, qUtf8Printable(_propNameFormat.arg("audio_dest"))),
                !!strcmp(audioSource, "disabled")
            );

            return true;
        },
        nullptr
    );

    auto audioTrackList = obs_properties_add_list(
        audioGroup, qUtf8Printable(propNameFormat.arg("audio_track")), obs_module_text("Track"), OBS_COMBO_TYPE_LIST,
        OBS_COMBO_FORMAT_INT
    );
    for (int i = 1; i <= MAX_AUDIO_MIXES; i++) {
        char trackNo[] = "Track1";
        snprintf(trackNo, sizeof(trackNo), "Track%d", i);
        obs_property_list_add_int(audioTrackList, obs_module_text(trackNo), i);
    }
    obs_property_set_enabled(audioTrackList, false); // Initially disabled
    obs_property_set_visible(audioTrackList, visible);

    auto audioDestList = obs_properties_add_list(
        audioGroup, qUtf8Printable(propNameFormat.arg("audio_dest")), obs_module_text("AudioDestination"),
        OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING
    );
    obs_property_list_add_string(audioDestList, obs_module_text("StreamingAndRecording"), "both");
    obs_property_list_add_string(audioDestList, obs_module_text("Streaming"), "streaming");
    obs_property_list_add_string(audioDestList, obs_module_text("Recording"), "recording");
    obs_property_set_enabled(audioDestList, false); // Initially disabled
    obs_property_set_visible(audioDestList, visible);
}

static void updateAudioTrackVisibility(obs_properties_t *audioProps, bool customAudio, bool multitrackAudio)
{
    for (size_t track = 1; track <= MAX_AUDIO_MIXES; track++) {
        auto propNameFormat = getIndexedPropNameFormat(track, 1);

        if (track > 1) {
            obs_property_set_visible(
                obs_properties_get(audioProps, qUtf8Printable(propNameFormat.arg("multitrack_audio_group"))),
                customAudio && multitrackAudio
            );
            obs_property_set_visible(
                obs_properties_get(audioProps, qUtf8Printable(propNameFormat.arg("audio_source"))),
                customAudio && multitrackAudio
            );
            obs_property_set_visible(
                obs_properties_get(audioProps, qUtf8Printable(propNameFormat.arg("audio_track"))),
                customAudio && multitrackAudio
            );
        } else {
            obs_property_set_visible(
                obs_properties_get(audioProps, qUtf8Printable(propNameFormat.arg("audio_source"))), customAudio
            );
            obs_property_set_visible(
                obs_properties_get(audioProps, qUtf8Printable(propNameFormat.arg("audio_track"))), customAudio
            );
        }

        obs_property_set_visible(
            obs_properties_get(audioProps, qUtf8Printable(propNameFormat.arg("audio_dest"))),
            customAudio && multitrackAudio
        );
    }
}

void BranchOutput::addAudioGroup(obs_properties_t *props)
{
    auto audioGroup = obs_properties_create();

    // Description text shown when group is unchecked
    obs_properties_add_text(
        audioGroup, "custom_audio_description", obs_module_text("CustomAudioSourceDescription"), OBS_TEXT_INFO
    );

    createAudioTrackProperties(audioGroup, 1);

    auto multitrackAudio = obs_properties_add_bool(audioGroup, "multitrack_audio", obs_module_text("MultitrackAudio"));

    for (size_t track = 2; track <= MAX_AUDIO_MIXES; track++) {
        createAudioTrackProperties(audioGroup, track, false);
    }

    obs_property_set_modified_callback2(
        multitrackAudio,
        [](void *, obs_properties_t *_props, obs_property_t *, obs_data_t *settings) {
            auto customAudio = obs_data_get_bool(settings, "custom_audio_source");
            auto _multitrackAudio = obs_data_get_bool(settings, "multitrack_audio");
            updateAudioTrackVisibility(_props, customAudio, _multitrackAudio);
            return true;
        },
        nullptr
    );

    obs_properties_add_group(
        props, "custom_audio_source", obs_module_text("CustomAudioSource"), OBS_GROUP_CHECKABLE, audioGroup
    );

    addApplyButton(props, "apply4");

    // Control visibility of AudioGroup contents and apply4 based on custom_audio_source
    auto customAudioSourceProp = obs_properties_get(props, "custom_audio_source");
    obs_property_set_modified_callback2(
        customAudioSourceProp,
        [](void *, obs_properties_t *_props, obs_property_t *, obs_data_t *settings) {
            auto customAudio = obs_data_get_bool(settings, "custom_audio_source");
            auto _multitrackAudio = obs_data_get_bool(settings, "multitrack_audio");

            // Get group content properties
            auto groupProp = obs_properties_get(_props, "custom_audio_source");
            auto groupContent = obs_property_group_content(groupProp);

            // Show/hide description text (inverse of customAudio)
            obs_property_set_visible(obs_properties_get(groupContent, "custom_audio_description"), !customAudio);

            // Show/hide multitrack_audio checkbox
            obs_property_set_visible(obs_properties_get(groupContent, "multitrack_audio"), customAudio);

            updateAudioTrackVisibility(groupContent, customAudio, _multitrackAudio);

            // Show/hide apply4
            obs_property_set_visible(obs_properties_get(_props, "apply4"), customAudio);

            return true;
        },
        nullptr
    );
}

void BranchOutput::addAudioEncoderGroup(obs_properties_t *props)
{
    auto audioEncoderGroup = obs_properties_create();
    auto audioEncoderList = obs_properties_add_list(
        audioEncoderGroup, "audio_encoder", obs_module_text("AudioEncoder"), OBS_COMBO_TYPE_LIST,
        OBS_COMBO_FORMAT_STRING
    );
    // The bitrate list is empty initially.
    obs_properties_add_list(
        audioEncoderGroup, "audio_bitrate", obs_module_text("AudioBitrate"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT
    );

    // Enum audio encoders
    const char *encoderId = nullptr;
    size_t i = 0;
    while (obs_enum_encoder_types(i++, &encoderId)) {
        auto caps = obs_get_encoder_caps(encoderId);
        if (caps & (OBS_ENCODER_CAP_DEPRECATED | OBS_ENCODER_CAP_INTERNAL)) {
            // Ignore deprecated and internal
            continue;
        }

        auto encoderName = obs_encoder_get_display_name(encoderId);

        if (obs_get_encoder_type(encoderId) == OBS_ENCODER_AUDIO) {
            obs_property_list_add_string(audioEncoderList, encoderName, encoderId);
        }
    }

    obs_properties_add_group(
        props, "audio_encoder_group", obs_module_text("AudioEncoder"), OBS_GROUP_NORMAL, audioEncoderGroup
    );

    obs_property_set_modified_callback2(
        audioEncoderList,
        [](void *param, obs_properties_t *_props, obs_property_t *, obs_data_t *settings) {
            auto filter = fromCallbackData(param);
            obs_log(LOG_DEBUG, "%s: Audio encoder chainging.", qUtf8Printable(filter->name));

            const auto encoder_id = obs_data_get_string(settings, "audio_encoder");
            const OBSProperties encoder_props = obs_get_encoder_properties(encoder_id);
            const auto encoder_bitrate_prop = obs_properties_get(encoder_props, "bitrate");

            auto audio_encoder_group = obs_property_group_content(obs_properties_get(_props, "audio_encoder_group"));
            auto audio_bitrate_prop = obs_properties_get(audio_encoder_group, "audio_bitrate");

            obs_property_list_clear(audio_bitrate_prop);

            const auto type = obs_property_get_type(encoder_bitrate_prop);
            auto result = true;
            switch (type) {
            case OBS_PROPERTY_INT: {
                const auto max_value = obs_property_int_max(encoder_bitrate_prop);
                const auto step_value = obs_property_int_step(encoder_bitrate_prop);

                for (int val = obs_property_int_min(encoder_bitrate_prop); val <= max_value; val += step_value) {
                    char bitrateTitle[6];
                    snprintf(bitrateTitle, sizeof(bitrateTitle), "%d", val);
                    obs_property_list_add_int(audio_bitrate_prop, bitrateTitle, val);
                }

                break;
            }

            case OBS_PROPERTY_LIST: {
                const auto format = obs_property_list_format(encoder_bitrate_prop);
                if (format != OBS_COMBO_FORMAT_INT) {
                    obs_log(
                        LOG_ERROR, "%s: Invalid bitrate property given by encoder: %s", qUtf8Printable(filter->name),
                        encoder_id
                    );
                    result = false;
                    break;
                }

                const auto count = obs_property_list_item_count(encoder_bitrate_prop);
                for (size_t idx = 0; idx < count; idx++) {
                    if (obs_property_list_item_disabled(encoder_bitrate_prop, idx)) {
                        continue;
                    }
                    const auto bitrate = obs_property_list_item_int(encoder_bitrate_prop, idx);
                    char bitrateTitle[6];
                    snprintf(bitrateTitle, sizeof(bitrateTitle), "%lld", bitrate);
                    obs_property_list_add_int(audio_bitrate_prop, bitrateTitle, bitrate);
                }
                break;
            }

            default:
                break;
            }

            obs_log(LOG_INFO, "%s: Audio encoder changed.", qUtf8Printable(filter->name));
            return result;
        },
        toCallbackData()
    );
}

#define ENCODER_LIST_RESET_MAX_PASSES 16

static bool getSettingsItemType(obs_data_t *settings, const char *name, obs_data_type &type)
{
    auto item = obs_data_item_byname(settings, name);
    if (!item) {
        return false;
    }

    type = obs_data_item_gettype(item);
    obs_data_item_release(&item);
    return true;
}

static bool isComparableListFormat(obs_combo_format format)
{
    switch (format) {
    case OBS_COMBO_FORMAT_STRING:
    case OBS_COMBO_FORMAT_INT:
    case OBS_COMBO_FORMAT_FLOAT:
    case OBS_COMBO_FORMAT_BOOL:
        return true;
    default:
        return false;
    }
}

static bool listFormatAcceptsType(obs_combo_format format, obs_data_type type)
{
    switch (format) {
    case OBS_COMBO_FORMAT_STRING:
        return type == OBS_DATA_STRING;
    case OBS_COMBO_FORMAT_INT:
    case OBS_COMBO_FORMAT_FLOAT:
        return type == OBS_DATA_NUMBER;
    case OBS_COMBO_FORMAT_BOOL:
        return type == OBS_DATA_BOOLEAN;
    default:
        return false;
    }
}

// Disabled items count as listed, the same as the properties view matches them.
static bool listContainsSettingsValue(obs_property_t *list, obs_data_t *settings)
{
    auto name = obs_property_name(list);
    auto count = obs_property_list_item_count(list);

    switch (obs_property_list_format(list)) {
    case OBS_COMBO_FORMAT_STRING: {
        auto value = obs_data_get_string(settings, name);
        for (size_t idx = 0; idx < count; idx++) {
            auto itemValue = obs_property_list_item_string(list, idx);
            if (!strcmp(value, itemValue ? itemValue : "")) {
                return true;
            }
        }
        return false;
    }
    case OBS_COMBO_FORMAT_INT: {
        auto value = obs_data_get_int(settings, name);
        for (size_t idx = 0; idx < count; idx++) {
            if (obs_property_list_item_int(list, idx) == value) {
                return true;
            }
        }
        return false;
    }
    case OBS_COMBO_FORMAT_FLOAT: {
        auto value = obs_data_get_double(settings, name);
        for (size_t idx = 0; idx < count; idx++) {
            if (obs_property_list_item_float(list, idx) == value) {
                return true;
            }
        }
        return false;
    }
    case OBS_COMBO_FORMAT_BOOL: {
        auto value = obs_data_get_bool(settings, name);
        for (size_t idx = 0; idx < count; idx++) {
            if (obs_property_list_item_bool(list, idx) == value) {
                return true;
            }
        }
        return false;
    }
    default:
        return false;
    }
}

// Resets the setting of the first non-editable list in props (groups included) whose value is
// not among the list items to the default, and returns whether a setting was reset. The reset
// key is added to resetNames and skipped from then on, since an encoder may keep it unlisted.
// Must stay on the properties side: an encoder migrates legacy values when it is created, so
// resetting them before creation would lose values the encoder can still read.
static bool resetFirstUnlistedListValue(
    obs_properties_t *props, obs_data_t *settings, const QString &logName, QSet<QString> &resetNames
)
{
    for (auto prop = obs_properties_first(props); prop; obs_property_next(&prop)) {
        auto propType = obs_property_get_type(prop);
        if (propType == OBS_PROPERTY_GROUP) {
            if (resetFirstUnlistedListValue(obs_property_group_content(prop), settings, logName, resetNames)) {
                return true;
            }
            continue;
        }
        if (propType != OBS_PROPERTY_LIST) {
            continue;
        }

        auto comboType = obs_property_list_type(prop);
        if (comboType != OBS_COMBO_TYPE_LIST && comboType != OBS_COMBO_TYPE_RADIO) {
            continue;
        }

        auto format = obs_property_list_format(prop);
        if (!isComparableListFormat(format) || obs_property_list_item_count(prop) == 0) {
            continue;
        }

        auto name = obs_property_name(prop);
        auto nameKey = QString::fromUtf8(name);
        if (resetNames.contains(nameKey)) {
            continue;
        }

        obs_data_type itemType = OBS_DATA_NULL;
        if (!getSettingsItemType(settings, name, itemType)) {
            continue;
        }

        if (!listFormatAcceptsType(format, itemType)) {
            // An item keeps its type without a user value and rejects a default of another type,
            // so the item itself has to go for the encoder default to be set.
            if (obs_data_has_user_value(settings, name)) {
                obs_log(
                    LOG_INFO, "%s: Video encoder setting \"%s\" was reset to the default.", qUtf8Printable(logName),
                    name
                );
            } else {
                obs_log(
                    LOG_DEBUG, "%s: Video encoder setting \"%s\" had a default of another type removed.",
                    qUtf8Printable(logName), name
                );
            }
            obs_data_erase(settings, name);
            resetNames.insert(nameKey);
            return true;
        } else if (obs_data_has_user_value(settings, name) && !listContainsSettingsValue(prop, settings)) {
            obs_log(
                LOG_INFO, "%s: Video encoder setting \"%s\" was reset to the default.", qUtf8Printable(logName), name
            );
            obs_data_unset_user_value(settings, name);
            resetNames.insert(nameKey);
            return true;
        }
    }

    return false;
}

void BranchOutput::applyVideoEncoderDefaults(obs_data_t *settings)
{
    auto encoderId = obs_data_get_string(settings, "video_encoder");
    OBSDataAutoRelease encoderDefaults = obs_encoder_defaults(encoderId);
    applyDefaults(settings, encoderDefaults);
}

void BranchOutput::addVideoEncoderGroup(obs_properties_t *props)
{
    auto videoEncoderGroup = obs_properties_create();

    if (hasFilterPipeline()) {
        // Video source type selection
        auto videoSourceType = obs_properties_add_list(
            videoEncoderGroup, "video_source_type", obs_module_text("VideoSourceType"), OBS_COMBO_TYPE_LIST,
            OBS_COMBO_FORMAT_STRING
        );
        obs_property_set_long_description(videoSourceType, obs_module_text("VideoSourceType.LongDescription"));
        obs_property_list_add_string(videoSourceType, obs_module_text("VideoSourceType.Source"), "source");
        obs_property_list_add_string(videoSourceType, obs_module_text("VideoSourceType.FilterInput"), "filter_input");
    }

    // Cropping prop
    auto croppingList = obs_properties_add_list(
        videoEncoderGroup, "crop_type", obs_module_text("Cropping"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING
    );
    obs_property_list_add_string(croppingList, obs_module_text("Cropping.None"), "none");
    obs_property_list_add_string(croppingList, obs_module_text("Cropping.Relative"), "relative");
    obs_property_list_add_string(croppingList, obs_module_text("Cropping.Absolute"), "absolute");

    obs_property_set_modified_callback2(
        croppingList,
        [](void *param, obs_properties_t *_props, obs_property_t *, obs_data_t *settings) {
            auto filter = fromCallbackData(param);
            auto cropType = obs_data_get_string(settings, "crop_type");
            bool isRelative = cropType && !strcmp(cropType, "relative");
            bool isAbsolute = cropType && !strcmp(cropType, "absolute");

            obs_property_set_visible(obs_properties_get(_props, "crop_relative_group"), isRelative);
            obs_property_set_visible(obs_properties_get(_props, "crop_absolute_group"), isAbsolute);

            // Sync preview checkbox state between crop modes
            bool previewOn = obs_data_get_bool(settings, "preview_crop_rect_rel") ||
                             obs_data_get_bool(settings, "preview_crop_rect_abs");
            obs_data_set_bool(settings, "preview_crop_rect_rel", previewOn);
            obs_data_set_bool(settings, "preview_crop_rect_abs", previewOn);

            if ((isRelative || isAbsolute) && previewOn) {
                uint32_t srcWidth, srcHeight;
                filter->getSourceResolution(srcWidth, srcHeight);
                if (srcWidth > 0 && srcHeight > 0) {
                    filter->cropPreview.show(filter->calculateCrop(srcWidth, srcHeight, settings), srcWidth, srcHeight);
                }
            } else {
                filter->cropPreview.hide();
            }

            return true;
        },
        toCallbackData()
    );

    // Crop value modified callback: updates preview rectangle in real-time
    auto cropValueModified = [](void *param, obs_properties_t *, obs_property_t *, obs_data_t *settings) {
        auto filter = fromCallbackData(param);
        // Check the preview checkbox for the active crop type (not isVisible, which may be false
        // due to previous invalid crop values)
        auto cropType = obs_data_get_string(settings, "crop_type");
        bool previewOn = false;
        if (cropType && !strcmp(cropType, "relative")) {
            previewOn = obs_data_get_bool(settings, "preview_crop_rect_rel");
        } else if (cropType && !strcmp(cropType, "absolute")) {
            previewOn = obs_data_get_bool(settings, "preview_crop_rect_abs");
        }
        if (previewOn) {
            uint32_t srcWidth, srcHeight;
            filter->getSourceResolution(srcWidth, srcHeight);
            if (srcWidth > 0 && srcHeight > 0) {
                filter->cropPreview.show(filter->calculateCrop(srcWidth, srcHeight, settings), srcWidth, srcHeight);
            }
        }
        return false;
    };

    // Crop preview checkbox callback
    auto previewCropModified = [](void *param, obs_properties_t *, obs_property_t *prop, obs_data_t *settings) {
        auto filter = fromCallbackData(param);
        bool checked = obs_data_get_bool(settings, obs_property_name(prop));

        // Sync both checkboxes so the preview state persists across crop type switches
        obs_data_set_bool(settings, "preview_crop_rect_rel", checked);
        obs_data_set_bool(settings, "preview_crop_rect_abs", checked);

        if (checked) {
            uint32_t srcWidth, srcHeight;
            filter->getSourceResolution(srcWidth, srcHeight);
            if (srcWidth > 0 && srcHeight > 0) {
                filter->cropPreview.show(filter->calculateCrop(srcWidth, srcHeight, settings), srcWidth, srcHeight);
            }
        } else {
            filter->cropPreview.hide();
        }
        return false;
    };

    // Relative crop group
    auto cropRelativeGroup = obs_properties_create();
    const char *relProps[] = {"crop_rel_top", "crop_rel_right", "crop_rel_bottom", "crop_rel_left"};
    const char *relLabels[] = {"CropRelative.Top", "CropRelative.Right", "CropRelative.Bottom", "CropRelative.Left"};
    for (int i = 0; i < 4; i++) {
        auto prop = obs_properties_add_int(cropRelativeGroup, relProps[i], obs_module_text(relLabels[i]), 0, 8192, 2);
        obs_property_set_modified_callback2(prop, cropValueModified, toCallbackData());
    }
    auto previewCropRel =
        obs_properties_add_bool(cropRelativeGroup, "preview_crop_rect_rel", obs_module_text("PreviewCropRect"));
    obs_property_set_long_description(previewCropRel, obs_module_text("PreviewCropRect.LongDescription"));
    obs_property_set_modified_callback2(previewCropRel, previewCropModified, toCallbackData());

    obs_properties_add_group(
        videoEncoderGroup, "crop_relative_group", obs_module_text("CropRelative"), OBS_GROUP_NORMAL, cropRelativeGroup
    );

    // Absolute crop group
    auto cropAbsoluteGroup = obs_properties_create();
    const char *absProps[] = {"crop_abs_x", "crop_abs_y", "crop_abs_width", "crop_abs_height"};
    const char *absLabels[] = {"CropAbsolute.X", "CropAbsolute.Y", "CropAbsolute.Width", "CropAbsolute.Height"};
    for (int i = 0; i < 4; i++) {
        auto prop = obs_properties_add_int(cropAbsoluteGroup, absProps[i], obs_module_text(absLabels[i]), 0, 8192, 2);
        obs_property_set_modified_callback2(prop, cropValueModified, toCallbackData());
    }
    auto previewCropAbs =
        obs_properties_add_bool(cropAbsoluteGroup, "preview_crop_rect_abs", obs_module_text("PreviewCropRect"));
    obs_property_set_long_description(previewCropAbs, obs_module_text("PreviewCropRect.LongDescription"));
    obs_property_set_modified_callback2(previewCropAbs, previewCropModified, toCallbackData());

    obs_properties_add_group(
        videoEncoderGroup, "crop_absolute_group", obs_module_text("CropAbsolute"), OBS_GROUP_NORMAL, cropAbsoluteGroup
    );

    // Resolution prop
    auto resolutionList = obs_properties_add_list(
        videoEncoderGroup, "resolution", obs_module_text("Resolution"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING
    );
    const char *sourceKey = "Resolution.Source";
    const char *threeQuartersKey = "Resolution.ThreeQuarters";
    const char *halfKey = "Resolution.Half";
    const char *quarterKey = "Resolution.Quarter";
    if (!hasFilterPipeline()) {
        // Program Outputs take the canvas as their input
        sourceKey = "Resolution.Program.Source";
        threeQuartersKey = "Resolution.Program.ThreeQuarters";
        halfKey = "Resolution.Program.Half";
        quarterKey = "Resolution.Program.Quarter";
    }
    obs_property_list_add_string(resolutionList, obs_module_text(sourceKey), "");
    obs_property_list_add_string(resolutionList, obs_module_text("Resolution.Output"), "output");
    obs_property_list_add_string(resolutionList, obs_module_text("Resolution.Canvas"), "canvas");
    obs_property_list_add_string(resolutionList, obs_module_text(threeQuartersKey), "three_quarters");
    obs_property_list_add_string(resolutionList, obs_module_text(halfKey), "half");
    obs_property_list_add_string(resolutionList, obs_module_text(quarterKey), "quarter");
    obs_property_list_add_string(resolutionList, obs_module_text("Resolution.Custom"), "custom");

    obs_property_set_modified_callback2(
        resolutionList,
        [](void *, obs_properties_t *_props, obs_property_t *, obs_data_t *settings) {
            auto resolution = obs_data_get_string(settings, "resolution");

            auto _customResolutionGroup = obs_properties_get(_props, "custom_resolution_group");
            obs_property_set_visible(_customResolutionGroup, !strcmp(resolution, "custom"));

            auto _downscaleFilterList = obs_properties_get(_props, "downscale_filter");
            obs_property_set_enabled(_downscaleFilterList, strlen(resolution) != 0);

            return true;
        },
        nullptr
    );

    auto customResolutionGroup = obs_properties_create();
    obs_properties_add_int(customResolutionGroup, "custom_width", obs_module_text("Width"), 2, 8192, 2);
    obs_properties_add_int(customResolutionGroup, "custom_height", obs_module_text("Height"), 2, 8192, 2);

    obs_properties_add_group(
        videoEncoderGroup, "custom_resolution_group", obs_module_text("CustomResolution"), OBS_GROUP_NORMAL,
        customResolutionGroup
    );

    // "Downscale Filter" prop
    auto downscaleFilterList = obs_properties_add_list(
        videoEncoderGroup, "downscale_filter", obs_module_text("DownscaleFilter"), OBS_COMBO_TYPE_LIST,
        OBS_COMBO_FORMAT_STRING
    );
    obs_property_list_add_string(downscaleFilterList, obs_module_text("DownscaleFilter.Global"), "");
    obs_property_list_add_string(downscaleFilterList, obs_module_text("DownscaleFilter.Bilinear"), "bilinear");
    obs_property_list_add_string(downscaleFilterList, obs_module_text("DownscaleFilter.Area"), "area");
    obs_property_list_add_string(downscaleFilterList, obs_module_text("DownscaleFilter.Bicubic"), "bicubic");
    obs_property_list_add_string(downscaleFilterList, obs_module_text("DownscaleFilter.Lanczos"), "lanczos");

    // "Frame Rate Divider" prop
    auto fpsDividerList = obs_properties_add_list(
        videoEncoderGroup, "fps_divider", obs_module_text("FpsDiv"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT
    );
    obs_property_set_long_description(fpsDividerList, obs_module_text("FpsDiv.LongDescription"));
    obs_property_list_add_int(fpsDividerList, obs_module_text("FpsDiv.None"), 1);
    obs_property_list_add_int(fpsDividerList, obs_module_text("FpsDiv.Half"), 2);
    obs_property_list_add_int(fpsDividerList, obs_module_text("FpsDiv.Third"), 3);
    obs_property_list_add_int(fpsDividerList, obs_module_text("FpsDiv.Quarter"), 4);
    obs_property_list_add_int(fpsDividerList, obs_module_text("FpsDiv.Fifth"), 5);
    obs_property_list_add_int(fpsDividerList, obs_module_text("FpsDiv.Sixth"), 6);

    // "Video Encoder" prop
    auto videoEncoderList = obs_properties_add_list(
        videoEncoderGroup, "video_encoder", obs_module_text("VideoEncoder"), OBS_COMBO_TYPE_LIST,
        OBS_COMBO_FORMAT_STRING
    );

    // Enum video encoders
    const char *encoderId = nullptr;
    size_t i = 0;
    while (obs_enum_encoder_types(i++, &encoderId)) {
        auto caps = obs_get_encoder_caps(encoderId);
        if (caps & (OBS_ENCODER_CAP_DEPRECATED | OBS_ENCODER_CAP_INTERNAL)) {
            // Ignore deprecated and internal
            continue;
        }

        auto encoderName = obs_encoder_get_display_name(encoderId);

        if (obs_get_encoder_type(encoderId) == OBS_ENCODER_VIDEO) {
            obs_property_list_add_string(videoEncoderList, encoderName, encoderId);
        }
    }

    obs_property_set_modified_callback2(
        videoEncoderList,
        [](void *param, obs_properties_t *_props, obs_property_t *, obs_data_t *settings) {
            auto filter = fromCallbackData(param);
            obs_log(LOG_DEBUG, "%s: Video encoder chainging.", qUtf8Printable(filter->name));

            auto _videoEncoderGroup = obs_property_group_content(obs_properties_get(_props, "video_encoder_group"));

            applyVideoEncoderDefaults(settings);
            auto _encoderId = obs_data_get_string(settings, "video_encoder");

            obs_properties_remove_by_name(_videoEncoderGroup, "video_encoder_settings_group");

            auto encoderProps = obs_get_encoder_properties(_encoderId);
            if (encoderProps) {
                auto encoderSettingsGroup = obs_properties_add_group(
                    _videoEncoderGroup, "video_encoder_settings_group", obs_encoder_get_display_name(_encoderId),
                    OBS_GROUP_NORMAL, encoderProps
                );

                if (!encoderSettingsGroup) {
                    // A rejected group stays owned by the caller.
                    obs_properties_destroy(encoderProps);
                    obs_log(LOG_ERROR, "%s: Failed to add video encoder properties.", qUtf8Printable(filter->name));
                } else {
                    // Do not apply to _videoEncoderGroup because it will cause memoryleak.
                    obs_properties_apply_settings(encoderProps, settings);

                    // The encoder's modified callbacks may rebuild list items from other values,
                    // so the lists are checked again after each reset.
                    QSet<QString> resetNames;
                    int pass = 0;
                    for (; pass < ENCODER_LIST_RESET_MAX_PASSES; pass++) {
                        if (!resetFirstUnlistedListValue(encoderProps, settings, filter->name, resetNames)) {
                            break;
                        }
                        applyVideoEncoderDefaults(settings);
                        obs_properties_apply_settings(encoderProps, settings);
                    }
                    if (pass == ENCODER_LIST_RESET_MAX_PASSES) {
                        obs_log(
                            LOG_WARNING, "%s: Stopped checking the video encoder lists after %d resets.",
                            qUtf8Printable(filter->name), ENCODER_LIST_RESET_MAX_PASSES
                        );
                    }
                }
            }

            obs_log(LOG_INFO, "%s: Video encoder changed.", qUtf8Printable(filter->name));
            return true;
        },
        toCallbackData()
    );

    //--- "Video Encoder Settings" group (Initially empty) ---//
    auto video_encoder_settings_group = obs_properties_create();
    obs_properties_add_group(
        videoEncoderGroup, "video_encoder_settings_group", obs_module_text("VideoEncoderSettings"), OBS_GROUP_NORMAL,
        video_encoder_settings_group
    );

    obs_properties_add_group(
        props, "video_encoder_group", obs_module_text("VideoEncoder"), OBS_GROUP_NORMAL, videoEncoderGroup
    );
}

obs_properties_t *BranchOutputFilter::getProperties()
{
    auto props = obs_properties_create();
    obs_properties_set_flags(props, OBS_PROPERTIES_DEFER_UPDATE);

    // Ensure transient checkboxes start unchecked
    OBSDataAutoRelease settings = obs_source_get_settings(contextSource);
    obs_data_set_bool(settings, "preview_crop_rect_rel", false);
    obs_data_set_bool(settings, "preview_crop_rect_abs", false);
    obs_data_set_bool(settings, "replay_buffer_estimate", false);

    // Reset crop preview when properties dialog is closed
    obs_properties_set_param(props, toCallbackData(), [](void *param) {
        auto filter = fromFilterCallbackData(param);
        filter->cropPreview.hide();
    });

    //--- "Streaming" group ---//
    addStreamingGroup(props);

    //--- "Recording" group ---//
    addRecordingGroup(props);

    //--- "Replay Buffer" group ---//
    addReplayBufferGroup(props);

    //--- "Audio" gorup ---//
    addAudioGroup(props);

    //--- "Audio Encoder" group ---//
    addAudioEncoderGroup(props);

    //--- "Video Encoder" group ---//
    addVideoEncoderGroup(props);

    //--- "Advanced Settings" group ---//
    addAdvancedSettingsGroup(props);

    addApplyButton(props, "applyLast");
    addPluginInfo(props);

    return props;
}

BranchOutputStatusDock *BranchOutput::createOutputStatusDock()
{
    auto mainWindow = (QMainWindow *)obs_frontend_get_main_window();
    if (!mainWindow) {
        return nullptr;
    }

    auto dock = new BranchOutputStatusDock(mainWindow);
    obs_frontend_add_dock_by_id("BranchOutputStatusDock", obs_module_text("BranchOutputStatus"), dock);
    return dock;
}
