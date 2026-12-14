// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <aaudio/AAudio.h>

#include "audio_core/common/common.h"
#include "audio_core/host.h"
#include "audio_core/sink/sink_stream.h"
#include "audio/aaudio_sink.h"
#include "common/logging.h"

namespace AudioCore::Sink {

namespace {

[[nodiscard]] const char* ResultText(aaudio_result_t result) {
    return AAudio_convertResultToText(result);
}

} // Anonymous namespace

/**
 * AAudio stream.  The AAudio callback writes directly into the buffer supplied by
 * the audio server, so output does not need an intermediate copy.
 */
class AAudioSinkStream final : public SinkStream {
public:
    AAudioSinkStream(u32 device_channels_, u32 system_channels_, const std::string& name_,
                     StreamType type_, Host& system_)
        : SinkStream{system_, type_} {
        system_channels = system_channels_;
        device_channels = device_channels_;
        name = name_;

        OpenStream();

        if (stream != nullptr) {
            const int32_t actual_channels = AAudioStream_getChannelCount(stream);
            if (actual_channels != static_cast<int32_t>(device_channels)) {
                LOG_WARNING(Audio_Sink,
                            "AAudio opened with {} channels instead of {}; disabling this stream",
                            actual_channels, device_channels);
                static_cast<void>(AAudioStream_close(stream));
                stream = nullptr;
                failed = true;
                return;
            }

            const int32_t actual_rate = AAudioStream_getSampleRate(stream);
            if (actual_rate != static_cast<int32_t>(TargetSampleRate)) {
                LOG_WARNING(Audio_Sink, "AAudio opened at {} Hz instead of {} Hz", actual_rate,
                            TargetSampleRate);
            }

            LOG_INFO(Service_Audio,
                     "Opened AAudio stream {}: direction {} rate {} channels {} "
                     "(system channels {})",
                     name, type == StreamType::In ? "input" : "output", actual_rate,
                     device_channels, system_channels);
        }
    }

    ~AAudioSinkStream() override {
        Finalize();
    }

    void Finalize() override {
        if (stream == nullptr) {
            return;
        }

        Stop();
        static_cast<void>(AAudioStream_close(stream));
        stream = nullptr;
    }

    void Start(bool resume = false) override {
        if (stream == nullptr || failed.load() || !paused) {
            return;
        }

        paused = false;
        const aaudio_result_t result = AAudioStream_requestStart(stream);
        if (result != AAUDIO_OK) {
            paused = true;
            failed = true;
            LOG_ERROR(Audio_Sink, "AAudio start failed: {}", ResultText(result));
        }
    }

    void Stop() override {
        if (stream == nullptr || paused) {
            return;
        }

        SignalPause();
        const aaudio_result_t result = AAudioStream_requestStop(stream);
        if (result != AAUDIO_OK) {
            LOG_WARNING(Audio_Sink, "AAudio stop failed: {}", ResultText(result));
        }
    }

private:
    void OpenStream() {
        AAudioStreamBuilder* builder{};
        aaudio_result_t result = AAudio_createStreamBuilder(&builder);
        if (result != AAUDIO_OK || builder == nullptr) {
            failed = true;
            LOG_ERROR(Audio_Sink, "AAudio_createStreamBuilder failed: {}", ResultText(result));
            return;
        }

        AAudioStreamBuilder_setDeviceId(builder, AAUDIO_UNSPECIFIED);
        AAudioStreamBuilder_setDirection(
            builder, type == StreamType::In ? AAUDIO_DIRECTION_INPUT : AAUDIO_DIRECTION_OUTPUT);
        AAudioStreamBuilder_setSampleRate(builder, static_cast<int32_t>(TargetSampleRate));
        AAudioStreamBuilder_setChannelCount(builder, static_cast<int32_t>(device_channels));
        AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
        AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
        AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
        AAudioStreamBuilder_setDataCallback(builder, &AAudioSinkStream::DataCallback, this);
        AAudioStreamBuilder_setErrorCallback(builder, &AAudioSinkStream::ErrorCallback, this);

        result = AAudioStreamBuilder_openStream(builder, &stream);
        static_cast<void>(AAudioStreamBuilder_delete(builder));

        if (result != AAUDIO_OK || stream == nullptr) {
            stream = nullptr;
            failed = true;
            LOG_ERROR(Audio_Sink, "AAudio open failed: {}", ResultText(result));
        }
    }

    /**
     * The AAudio realtime callback.  Output buffers are filled in place; input
     * buffers are handed to the existing SinkStream producer path.
     */
    static aaudio_data_callback_result_t DataCallback(AAudioStream*, void* user_data,
                                                       void* audio_data, int32_t num_frames) {
        auto* impl = static_cast<AAudioSinkStream*>(user_data);
        if (impl == nullptr || audio_data == nullptr || num_frames <= 0) {
            return AAUDIO_CALLBACK_RESULT_CONTINUE;
        }

        const auto sample_count =
            static_cast<std::size_t>(num_frames) * static_cast<std::size_t>(impl->device_channels);

        if (impl->type == StreamType::In) {
            std::span<const s16> input(static_cast<const s16*>(audio_data), sample_count);
            impl->ProcessAudioIn(input, static_cast<std::size_t>(num_frames));
        } else {
            std::span<s16> output(static_cast<s16*>(audio_data), sample_count);
            impl->ProcessAudioOutAndRender(output, static_cast<std::size_t>(num_frames));
        }

        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }

    static void ErrorCallback(AAudioStream*, void* user_data, aaudio_result_t error) {
        auto* impl = static_cast<AAudioSinkStream*>(user_data);
        if (impl == nullptr) {
            return;
        }

        if (!impl->failed.exchange(true)) {
            LOG_ERROR(Audio_Sink, "AAudio stream error: {}", ResultText(error));
        }
    }

    /**
     * Do not enqueue into the base class when the AAudio stream could not be
     * opened or has failed: no callback would ever drain the queue, and the
     * audio renderer would block in SinkStream::AppendBuffer().
     */
    void AppendBuffer(SinkBuffer& buffer, std::span<s16> samples) override {
        if (stream == nullptr || failed.load()) {
            buffer.consumed = true;
            return;
        }
        SinkStream::AppendBuffer(buffer, samples);
    }

    /// AAudio stream, null when opening failed.
    AAudioStream* stream{};
    /// Set when opening or starting the stream failed; buffers are dropped.
    std::atomic<bool> failed{};
};

AAudioSink::AAudioSink(std::string_view device_id) {
    static_cast<void>(device_id);
    device_channels = 2;

    AAudioStreamBuilder* builder{};
    const aaudio_result_t result = AAudio_createStreamBuilder(&builder);
    if (result == AAUDIO_OK && builder != nullptr) {
        valid = true;
        static_cast<void>(AAudioStreamBuilder_delete(builder));
    } else {
        LOG_CRITICAL(Audio_Sink, "AAudio is unavailable: {}", ResultText(result));
    }
}

AAudioSink::~AAudioSink() = default;

SinkStream* AAudioSink::AcquireSinkStream(Host& system, u32 system_channels_,
                                          const std::string& name, StreamType type) {
    system_channels = system_channels_;
    auto stream = std::make_unique<AAudioSinkStream>(device_channels, system_channels, name, type,
                                                     system);
    stream->SetDeviceVolume(device_volume);
    AAudioSinkStream* stream_ptr = stream.get();
    sink_streams.push_back(std::move(stream));
    return stream_ptr;
}

void AAudioSink::CloseStream(SinkStream* stream) {
    for (auto it = sink_streams.begin(); it != sink_streams.end(); ++it) {
        if (it->get() == stream) {
            sink_streams.erase(it);
            return;
        }
    }
}

void AAudioSink::CloseStreams() {
    sink_streams.clear();
}

f32 AAudioSink::GetDeviceVolume() const {
    return device_volume;
}

void AAudioSink::SetDeviceVolume(f32 volume) {
    device_volume = volume;
    for (auto& stream : sink_streams) {
        stream->SetDeviceVolume(volume);
    }
}

void AAudioSink::SetSystemVolume(f32 volume) {
    for (auto& stream : sink_streams) {
        stream->SetSystemVolume(volume);
    }
}

} // namespace AudioCore::Sink
