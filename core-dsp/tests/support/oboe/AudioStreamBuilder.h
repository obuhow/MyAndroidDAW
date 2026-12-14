#pragma once

#include "Oboe.h"

namespace oboe {
class AudioStreamBuilder {
  public:
    static inline std::shared_ptr<AudioStream> input;
    static inline std::shared_ptr<AudioStream> output;
    static inline int actualInputRate = 0;
    static inline int actualOutputRate = 0;
    static inline bool failOutputStart = false;
    static inline bool failOutputOpen = false;
    static inline unsigned outputOpenAttempts = 0;

    auto *setDirection(Direction value) {
        stream_.direction = value;
        return this;
    }
    auto *setAudioApi(AudioApi value) {
        stream_.api = value;
        return this;
    }
    auto *setFormat(AudioFormat value) {
        stream_.format = value;
        return this;
    }
    auto *setSharingMode(SharingMode value) {
        stream_.sharing = value;
        return this;
    }
    auto *setPerformanceMode(PerformanceMode value) {
        stream_.performance = value;
        return this;
    }
    auto *setChannelMask(ChannelMask value) {
        stream_.mask = value;
        return this;
    }
    auto *setInputPreset(InputPreset value) {
        stream_.preset = value;
        return this;
    }
    auto *setSampleRate(int value) {
        stream_.rate = value;
        return this;
    }
    auto *setChannelCount(int value) {
        stream_.channels = value;
        return this;
    }
    auto *setDeviceId(int value) {
        stream_.device = value;
        return this;
    }
    auto *setChannelConversionAllowed(bool value) {
        stream_.channelConversion = value;
        return this;
    }
    auto *setFormatConversionAllowed(bool value) {
        stream_.formatConversion = value;
        return this;
    }
    auto *setDataCallback(AudioStreamDataCallback *value) {
        stream_.callback = value;
        return this;
    }
    auto *setDataCallback(std::shared_ptr<AudioStreamDataCallback> value) {
        stream_.callback = value.get();
        stream_.dataCallbackOwner = std::move(value);
        return this;
    }
    auto *setErrorCallback(AudioStreamErrorCallback *) { return this; }
    auto *setErrorCallback(std::shared_ptr<AudioStreamErrorCallback> value) {
        stream_.errorCallbackOwner = std::move(value);
        return this;
    }
    Result openStream(std::shared_ptr<AudioStream> &stream) {
        const bool isInput = stream_.direction == Direction::Input;
        if (!isInput) {
            ++outputOpenAttempts;
            if (failOutputOpen)
                return Result::ErrorDisconnected;
        }
        const int actual = isInput ? actualInputRate : actualOutputRate;
        if (actual > 0)
            stream_.rate = actual;
        stream_.failStart = !isInput && failOutputStart;
        stream = std::make_shared<AudioStream>(stream_);
        (isInput ? input : output) = stream;
        return Result::OK;
    }

  private:
    AudioStream stream_;
};
} // namespace oboe
