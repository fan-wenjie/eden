// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "audio/aaudio_sink.h"
#include "audio_core/sink/null_sink.h"
#include "audio_core/sink/sink_details.h"
#include "common/logging.h"

namespace AudioCore::Sink {

std::vector<Settings::AudioEngine> GetSinkIDs() {
    // Android always uses the AAudio backend; keep the settings value as Auto so
    // existing configuration files remain valid.
    return {Settings::AudioEngine::Auto};
}

std::vector<std::string> GetDeviceListForSink(Settings::AudioEngine, bool) {
    return {auto_device_name};
}

std::unique_ptr<Sink> CreateSinkFromID(Settings::AudioEngine sink_id, std::string_view device_id) {
    static_cast<void>(sink_id);
    auto sink = std::make_unique<AAudioSink>(device_id);
    if (!sink->IsValid()) {
        LOG_ERROR(Audio_Sink, "AAudio backend failed to initialize; using the null sink");
        return std::make_unique<NullSink>(device_id);
    }
    return sink;
}

} // namespace AudioCore::Sink
