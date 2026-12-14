// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "audio_core/host.h"
#include "audio_core/sink/sink.h"

namespace AudioCore::Sink {

/**
 * Android AAudio backend.  This lives outside audio_core so the generic SDL/Cubeb
 * sink selection remains untouched on other platforms.
 */
class AAudioSink final : public Sink {
public:
    explicit AAudioSink(std::string_view device_id);
    ~AAudioSink() override;

    /**
     * Whether the AAudio API could be initialized.  Individual streams may still
     * fail to open (for example when no output device is available); those
     * streams are turned into silent streams by AAudioSinkStream.
     */
    bool IsValid() const {
        return valid;
    }

    SinkStream* AcquireSinkStream(Host& system, u32 system_channels,
                                  const std::string& name, StreamType type) override;

    void CloseStream(SinkStream* stream) override;
    void CloseStreams() override;

    f32 GetDeviceVolume() const override;
    void SetDeviceVolume(f32 volume) override;
    void SetSystemVolume(f32 volume) override;

private:
    /// Streams owned by this sink.
    std::vector<SinkStreamPtr> sink_streams;
    /// AAudio global initialization succeeded.
    bool valid{};
};

} // namespace AudioCore::Sink
