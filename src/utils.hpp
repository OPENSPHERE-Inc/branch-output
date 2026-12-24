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
#include <obs-frontend-api.h>
#include <util/threading.h>
#include <util/config-file.h>
#include <util/dstr.h>

#include <algorithm>
#include <optional>

#include <QString>
#include <QStringList>
#include <QWidget>
#include <QVariant>

struct CropRect {
    uint32_t left;
    uint32_t top;
    uint32_t width;
    uint32_t height;
};

bool ensureOutputDirectory(const char *path);
QString getOutputFilename(const char *path, const char *container, bool noSpace, bool overwrite, const char *format);
QString getFormatExt(const char *container);
// "hybrid_mp4" -> "mp4_output", "hybrid_mov" -> "mov_output", others -> nullptr
const char *getNativeMuxerOutputId(const char *container);
bool isOutputTypeRegistered(const char *outputId);
// false only when the format has a codec allowlist and codec is not in it
bool formatAcceptsCodec(const char *container, const char *codec);

using OBSProperties = OBSPtr<obs_properties_t *, obs_properties_destroy>;
using OBSAudio = OBSPtr<audio_t *, audio_output_close>;

inline void strFree(char *ptr)
{
    bfree(ptr);
}
using OBSString = OBSPtr<char *, strFree>;

// Imitate UI/window-basic-stats.cpp
// themeID: until OBS 30
// themeClasses: since OBS 31
inline void setThemeID(QWidget *widget, const QString &themeID, const QString &themeClasses)
{
    bool changed = false;
    if (widget->property("themeID").toString() != themeID) {
        widget->setProperty("themeID", themeID);
        changed = true;
    }

    if (widget->property("class").toString() != themeClasses) {
        widget->setProperty("class", themeClasses);
        changed = true;
    }

    if (changed) {
        /* force style sheet recalculation */
        QString qss = widget->styleSheet();
        widget->setStyleSheet("/* */");
        widget->setStyleSheet(qss);
    }
}

inline QString QTStr(const char *lookupVal)
{
    return QString::fromUtf8(obs_module_text(lookupVal));
}

// Decide source/scene is displayed in frontend or not
inline bool sourceInFrontend(obs_source_t *source)
{
    if (!source) {
        return false;
    }

    auto found = false;

    obs_frontend_source_list lsit = {0};
    obs_frontend_get_scenes(&lsit);
    {
        for (size_t i = 0; i < lsit.sources.num && !found; i++) {
            if (lsit.sources.array[i] == source) {
                found = true;
                break;
            }
            obs_scene_t *scene = obs_scene_from_source(lsit.sources.array[i]);
            found = !!obs_scene_find_source_recursive(scene, obs_source_get_name(source));
        }
    }
    obs_frontend_source_list_free(&lsit);

    return found;
}

// Decide source/scene is private or not
inline bool sourceIsPrivate(obs_source_t *source)
{
    auto finder = source;
    auto callback = [](void *param, obs_source_t *_source) {
        auto _finder = (obs_source_t **)param;
        if (_source == *_finder) {
            *_finder = nullptr;
            return false;
        }
        return true;
    };

    obs_enum_scenes(callback, &finder);
    if (finder != nullptr) {
        obs_enum_sources(callback, &finder);
    }

    return finder != nullptr;
}

bool sourceVisibleInProgram(obs_source_t *source);

// Return value must be obs_data_release() after use
inline obs_data_t *loadHotkeyData(const char *name)
{
    auto config = obs_frontend_get_profile_config();
    auto info = config_get_string(config, "Hotkeys", name);
    if (!info) {
        return nullptr;
    }

    return obs_data_create_from_json(info);
}

inline void loadHotkey(obs_hotkey_id id, const char *name)
{
    OBSDataAutoRelease data = loadHotkeyData(name);
    OBSDataArrayAutoRelease array;
    if (data) {
        array = obs_data_get_array(data, "bindings");
    }

    if (!array || obs_data_array_count(array) == 0) {
        obs_hotkey_load_bindings(id, nullptr, 0);
        return;
    }

    obs_hotkey_load(id, array);
}

inline QString getIndexedPropNameFormat(size_t index, size_t base = 0)
{
    return index == base ? QString("%1") : QString("%%1_%1").arg(index);
}

// Set every user value of src as the default value of the same key in dest.
inline void applyDefaults(obs_data_t *dest, obs_data_t *src)
{
    for (auto item = obs_data_first(src); item; obs_data_item_next(&item)) {
        auto name = obs_data_item_get_name(item);
        auto type = obs_data_item_gettype(item);

        switch (type) {
        case OBS_DATA_STRING:
            obs_data_set_default_string(dest, name, obs_data_item_get_string(item));
            break;
        case OBS_DATA_NUMBER: {
            auto numtype = obs_data_item_numtype(item);
            if (numtype == OBS_DATA_NUM_DOUBLE) {
                obs_data_set_default_double(dest, name, obs_data_item_get_double(item));
            } else if (numtype == OBS_DATA_NUM_INT) {
                obs_data_set_default_int(dest, name, obs_data_item_get_int(item));
            }
            break;
        }
        case OBS_DATA_BOOLEAN:
            obs_data_set_default_bool(dest, name, obs_data_item_get_bool(item));
            break;
        case OBS_DATA_OBJECT: {
            OBSDataAutoRelease value = obs_data_item_get_obj(item);
            obs_data_set_default_obj(dest, name, value);
            break;
        }
        case OBS_DATA_ARRAY: {
            OBSDataArrayAutoRelease value = obs_data_item_get_array(item);
            obs_data_set_default_array(dest, name, value);
            break;
        }
        case OBS_DATA_NULL:
            break;
        }
    }
}

// Copy src into a new obs_data with user values and defaults kept apart, so obs_data_apply()
// from the copy carries user values only. Only top-level scalar defaults are preserved:
// object / array defaults are rebuilt from the defaults of their elements (usually zero-valued),
// nested defaults are dropped, and keys without a default gain a zero-value one.
inline OBSDataAutoRelease duplicateSettings(obs_data_t *src)
{
    OBSDataAutoRelease copy = obs_data_create();
    OBSDataAutoRelease defaults = obs_data_get_defaults(src);
    applyDefaults(copy, defaults);
    obs_data_apply(copy, src);
    return copy;
}

// Default SRT listener accept timeout in microseconds (matches the unit of the
// SRT URL "listen_timeout" query parameter consumed by OBS's ffmpeg mpegts muxer).
#define DEFAULT_SRT_LISTEN_TIMEOUT_US 5000000

// True when OBS's libsrt derives a strictly positive listen_timeout from this raw
// query value; only a positive value bounds the srt_accept() wait. Mirrors
// av_find_info_tag (which decodes '+' to space) followed by strtoll prefix
// parsing, which yields 0 for empty, non-numeric and leading-garbage values.
inline bool isPositiveSrtTimeoutValue(const QString &value)
{
    auto decoded = QString(value).replace('+', ' ');

    auto pos = 0;
    while (pos < decoded.size() && QString(" \t\n\v\f\r").contains(decoded.at(pos))) {
        pos++;
    }
    if (pos < decoded.size() && decoded.at(pos) == '-') {
        return false;
    }

    for (; pos < decoded.size(); pos++) {
        const auto digit = decoded.at(pos);
        if (digit < '0' || digit > '9') {
            break;
        }
        if (digit != '0') {
            // Digits beyond this point can only increase the magnitude, and strtoll
            // saturates at INT64_MAX instead of wrapping.
            return true;
        }
    }

    return false;
}

// An SRT listener URL that yields no positive "listen_timeout" makes OBS's libsrt
// block in srt_accept() until a peer connects; a peerless stop then deadlocks the
// caller in ffmpeg_mpegts_stop_internal()'s pthread_join(). Inject or repair the
// parameter so a stop can complete; an explicit positive value is left as-is.
//
// Matching is case-sensitive to mirror OBS's libsrt parsing (strncmp scheme,
// av_find_info_tag keys); a case-insensitive match could treat a key OBS ignores
// as present and wrongly skip injection.
inline QString applyDefaultSrtListenTimeout(const QString &url)
{
    if (!url.startsWith("srt://")) {
        return url;
    }

    auto queryPos = url.indexOf('?');
    if (queryPos < 0) {
        return url;
    }

    // av_find_info_tag returns the first occurrence of a key, so only the first
    // "mode" / "listen_timeout" in the query is the one OBS acts on.
    auto params = url.mid(queryPos + 1).split('&');
    auto modeIndex = -1;
    auto timeoutIndex = -1;
    for (auto i = 0; i < params.size(); i++) {
        const auto key = params.at(i).section('=', 0, 0);
        if (key == "mode" && modeIndex < 0) {
            modeIndex = i;
        } else if (key == "listen_timeout" && timeoutIndex < 0) {
            timeoutIndex = i;
        }
    }

    if (modeIndex < 0 || params.at(modeIndex).section('=', 1) != "listener") {
        return url;
    }

    const auto defaultParam = QString("listen_timeout=%1").arg(DEFAULT_SRT_LISTEN_TIMEOUT_US);

    if (timeoutIndex >= 0) {
        if (isPositiveSrtTimeoutValue(params.at(timeoutIndex).section('=', 1))) {
            return url;
        }

        // Appending would be ignored because the existing occurrence comes first.
        params[timeoutIndex] = defaultParam;
        return url.left(queryPos + 1) + params.join('&');
    }

    // Trim trailing '&' so a user query ending in '&' does not yield "&&".
    QString base = url;
    while (base.endsWith('&')) {
        base.chop(1);
    }

    return QString("%1&%2").arg(base).arg(defaultParam);
}

inline bool encoderAvailable(const char *encoder)
{
    const char *val;
    int i = 0;

    while (obs_enum_encoder_types(i++, &val)) {
        if (strcmp(val, encoder) == 0) {
            return true;
        }
    }

    return false;
}

// Hardcoded in obs-studio/UI/window-basic-main.hpp
#define SIMPLE_ENCODER_X264 "x264"
#define SIMPLE_ENCODER_X264_LOWCPU "x264_lowcpu"
#define SIMPLE_ENCODER_QSV "qsv"
#define SIMPLE_ENCODER_QSV_AV1 "qsv_av1"
#define SIMPLE_ENCODER_NVENC "nvenc"
#define SIMPLE_ENCODER_NVENC_AV1 "nvenc_av1"
#define SIMPLE_ENCODER_NVENC_HEVC "nvenc_hevc"
#define SIMPLE_ENCODER_AMD "amd"
#define SIMPLE_ENCODER_AMD_HEVC "amd_hevc"
#define SIMPLE_ENCODER_AMD_AV1 "amd_av1"
#define SIMPLE_ENCODER_APPLE_H264 "apple_h264"
#define SIMPLE_ENCODER_APPLE_HEVC "apple_hevc"

// Hardcoded in obs-studio/UI/window-basic-main-outputs.cpp
inline const char *getSimpleVideoEncoder(const char *encoder)
{
    if (!strcmp(encoder, SIMPLE_ENCODER_X264)) {
        return "obs_x264";
    } else if (!strcmp(encoder, SIMPLE_ENCODER_X264_LOWCPU)) {
        return "obs_x264";
    } else if (!strcmp(encoder, SIMPLE_ENCODER_QSV)) {
        return "obs_qsv11_v2";
    } else if (!strcmp(encoder, SIMPLE_ENCODER_QSV_AV1)) {
        return "obs_qsv11_av1";
    } else if (!strcmp(encoder, SIMPLE_ENCODER_AMD)) {
        return "h264_texture_amf";
    } else if (!strcmp(encoder, SIMPLE_ENCODER_AMD_HEVC)) {
        return "h265_texture_amf";
    } else if (!strcmp(encoder, SIMPLE_ENCODER_AMD_AV1)) {
        return "av1_texture_amf";
    } else if (!strcmp(encoder, SIMPLE_ENCODER_NVENC)) {
        return encoderAvailable("obs_nvenc_h264_tex") ? "obs_nvenc_h264_tex" // Since OBS 31
               : encoderAvailable("jim_nvenc")        ? "jim_nvenc"          // Until OBS 30
                                                      : "ffmpeg_nvenc";
    } else if (!strcmp(encoder, SIMPLE_ENCODER_NVENC_HEVC)) {
        return encoderAvailable("obs_nvenc_hevc_tex") ? "obs_nvenc_hevc_tex" // Since OBS 31
               : encoderAvailable("jim_hevc_nvenc")   ? "jim_hevc_nvenc"     // Until OBS 30
                                                      : "ffmpeg_hevc_nvenc";
    } else if (!strcmp(encoder, SIMPLE_ENCODER_NVENC_AV1)) {
        return encoderAvailable("obs_nvenc_av1_tex") ? "obs_nvenc_av1_tex" // Since OBS 31
                                                     : "jim_av1_nvenc";    // Until OBS 30
    } else if (!strcmp(encoder, SIMPLE_ENCODER_APPLE_H264)) {
        return "com.apple.videotoolbox.videoencoder.ave.avc";
    } else if (!strcmp(encoder, SIMPLE_ENCODER_APPLE_HEVC)) {
        return "com.apple.videotoolbox.videoencoder.ave.hevc";
    }

    return "obs_x264";
}

// Hardcoded in obs-studio/UI/window-basic-main-outputs.cpp
inline const char *getSimpleAudioEncoder(const char *encoder)
{
    if (!strcmp(encoder, "opus")) {
        return "ffmpeg_opus";
    } else {
        return "ffmpeg_aac";
    }
}

inline bool isAdvancedMode(config_t *config = obs_frontend_get_profile_config())
{
    auto mode = config_get_string(config, "Output", "Mode");
    return !strcmp(mode, "Advanced") || !strcmp(mode, "advanced");
}

inline const char *getProfileRecordingPath(config_t *config = obs_frontend_get_profile_config())
{
    if (isAdvancedMode(config)) {
        const char *recType = config_get_string(config, "AdvOut", "RecType");
        bool ffmpegRecording = !astrcmpi(recType, "ffmpeg") && config_get_bool(config, "AdvOut", "FFOutputToFile");
        return config_get_string(config, "AdvOut", ffmpegRecording ? "FFFilePath" : "RecFilePath");
    } else {
        return config_get_string(config, "SimpleOutput", "FilePath");
    }
}

#define STREAMING_SERVICE_CUSTOM "rtmp_custom"
#define STREAMING_SERVICE_WHIP "whip_custom"
#define WHIP_OUTPUT_ID "whip_output"
#define OPUS_AUDIO_ENCODER_ID "ffmpeg_opus"
#define OPUS_MAX_KBPS_PER_CHANNEL 256
#define WHIP_KEYINT_SEC 1

// True when obs-webrtc has registered both the WHIP service and the WHIP output.
// Some builds of OBS Studio (for example some Linux packages) do not include obs-webrtc.
inline bool isWhipAvailable()
{
    const char *id = nullptr;

    bool serviceFound = false;
    for (size_t i = 0; obs_enum_service_types(i, &id); i++) {
        if (!strcmp(id, STREAMING_SERVICE_WHIP)) {
            serviceFound = true;
            break;
        }
    }
    if (!serviceFound) {
        return false;
    }

    for (size_t i = 0; obs_enum_output_types(i, &id); i++) {
        if (!strcmp(id, WHIP_OUTPUT_ID)) {
            return true;
        }
    }
    return false;
}

// True when the output type lists the codec in its encoded video codecs (such as "h264;av1").
inline bool outputSupportsVideoCodec(const char *outputId, const char *codec)
{
    const char *codecs = obs_get_output_supported_video_codecs(outputId);
    if (!codecs || !codec) {
        return false;
    }
    return QString(codecs).split(';', Qt::SkipEmptyParts).contains(QString(codec));
}

inline bool isOpusEncoder(const char *encoderId)
{
    const char *codec = obs_get_encoder_codec(encoderId);
    return codec && !strcmp(codec, "opus");
}

// libopus does not open above this bit rate, while the encoders of OBS offer higher ones.
inline long long limitOpusBitrate(long long kbps, size_t channels)
{
    return std::min(kbps, (long long)channels * OPUS_MAX_KBPS_PER_CHANNEL);
}

// obs-nvenc raises "bf" to 4 for the Ultra High Quality tuning. Returns true when it was replaced.
inline bool replaceUhqTune(obs_data_t *encoderSettings)
{
    if (strcmp(obs_data_get_string(encoderSettings, "tune"), "uhq")) {
        return false;
    }
    obs_data_set_string(encoderSettings, "tune", "hq");
    return true;
}

// Turns off B-frames in the settings of the video encoder, for the encoders that do not read "bf".
// The type of "bframes" differs: Apple VideoToolbox uses a bool, QSV uses an int.
inline void disableEncoderBFrames(const char *encoderId, obs_data_t *encoderSettings)
{
    obs_properties_t *props = obs_get_encoder_properties(encoderId);
    if (!props) {
        return;
    }

    auto bframes = obs_properties_get(props, "bframes");
    if (bframes) {
        switch (obs_property_get_type(bframes)) {
        case OBS_PROPERTY_BOOL:
            obs_data_set_bool(encoderSettings, "bframes", false);
            break;
        case OBS_PROPERTY_INT:
            obs_data_set_int(encoderSettings, "bframes", 0);
            break;
        default:
            break;
        }
    }

    obs_properties_destroy(props);
}

// Replace a keyframe interval that is automatic (keyint_sec 0), or that the user did not set and is longer
// than seconds by the encoder's default, with seconds. Returns true when it was replaced.
inline bool limitAutoKeyframeInterval(const char *encoderId, obs_data_t *encoderSettings, long long seconds)
{
    obs_properties_t *props = obs_get_encoder_properties(encoderId);
    if (!props) {
        return false;
    }

    bool replaced = false;
    auto keyint = obs_properties_get(props, "keyint_sec");
    if (keyint && obs_property_get_type(keyint) == OBS_PROPERTY_INT) {
        bool replace;
        if (obs_data_has_user_value(encoderSettings, "keyint_sec")) {
            replace = obs_data_get_int(encoderSettings, "keyint_sec") == 0;
        } else {
            OBSDataAutoRelease defaults = obs_encoder_defaults(encoderId);
            long long value = obs_data_get_int(defaults, "keyint_sec");
            replace = value == 0 || value > seconds;
        }
        if (replace) {
            obs_data_set_int(encoderSettings, "keyint_sec", seconds);
            replaced = true;
        }
    }

    obs_properties_destroy(props);
    return replaced;
}
