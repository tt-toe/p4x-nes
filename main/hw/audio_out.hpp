#pragma once

#include <cstddef>
#include <cstdint>

namespace hw {

class AudioOut {
public:
    static constexpr uint32_t kSampleRate = 22050;
    static constexpr size_t kNumBuffers = 4;
    static constexpr size_t kMaxSamplesPerFrame = 512;

    void init(uint8_t volume_percent);
    void setVolume(uint8_t volume_percent);
    uint8_t volume() const { return volume_percent_; }

    // Submit 16-bit signed mono PCM samples for playback via M5.Speaker (ES8311).
    void submitSamples(const int16_t* samples, size_t count);

    void pause();
    void resume();

private:
    uint8_t volume_percent_ = 60;
    bool paused_ = false;
    size_t buf_index_ = 0;
    int16_t buffers_[kNumBuffers][kMaxSamplesPerFrame] = {};
};

} // namespace hw
