#include "audio_out.hpp"

#include <M5Unified.h>
#include <cstring>

namespace hw {

void AudioOut::init(uint8_t volume_percent) {
    auto spk_cfg = M5.Speaker.config();
    spk_cfg.sample_rate = kSampleRate;
    spk_cfg.stereo = false;
    spk_cfg.dma_buf_count = 8;
    spk_cfg.dma_buf_len = 256;
    spk_cfg.task_priority = 8;
    spk_cfg.task_pinned_core = 1;
    M5.Speaker.config(spk_cfg);
    M5.Speaker.begin();

    setVolume(volume_percent);
    paused_ = false;
    buf_index_ = 0;
}

void AudioOut::setVolume(uint8_t volume_percent) {
    if (volume_percent > 100) {
        volume_percent = 100;
    }
    volume_percent_ = volume_percent;
    uint8_t raw = static_cast<uint8_t>((volume_percent_ * 255u) / 100u);
    M5.Speaker.setVolume(raw);
}

void AudioOut::submitSamples(const int16_t* samples, size_t count) {
    if (paused_ || volume_percent_ == 0 || samples == nullptr || count == 0) {
        return;
    }
    if (count > kMaxSamplesPerFrame) {
        count = kMaxSamplesPerFrame;
    }

    int16_t* dst = buffers_[buf_index_];
    buf_index_ = (buf_index_ + 1) % kNumBuffers;
    std::memcpy(dst, samples, count * sizeof(int16_t));

    // Queue onto channel 0 without interrupting currently playing buffer
    M5.Speaker.playRaw(dst, count, kSampleRate, false, 1, 0, false);
}

void AudioOut::pause() {
    paused_ = true;
    M5.Speaker.stop(0);
}

void AudioOut::resume() {
    paused_ = false;
}

} // namespace hw
