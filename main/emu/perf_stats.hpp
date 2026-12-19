#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace emu {

// Fixed-size histogram of frame times. No allocation, so it is safe to use in the frame loop.
// Percentiles are rounded up to the bucket size; times past the last bucket report the maximum.
class FrameTimeStats {
public:
    static constexpr uint32_t kBucketUs = 100;
    static constexpr size_t kBuckets = 400; // 0..40 ms

    void add(uint32_t us) {
        size_t bucket = us / kBucketUs;
        if (bucket > kBuckets) {
            bucket = kBuckets; // overflow bucket
        }
        ++counts_[bucket];
        ++total_;
        sum_us_ += us;
        if (us > max_us_) {
            max_us_ = us;
        }
    }

    uint32_t count() const { return total_; }
    uint32_t maxUs() const { return max_us_; }
    uint32_t averageUs() const { return total_ ? static_cast<uint32_t>(sum_us_ / total_) : 0; }

    // Smallest bucket limit that covers at least `percent` % of the samples (nearest rank).
    uint32_t percentileUs(uint32_t percent) const {
        if (total_ == 0) {
            return 0;
        }
        const uint64_t rank = (static_cast<uint64_t>(total_) * percent + 99) / 100;
        uint64_t seen = 0;
        for (size_t i = 0; i < kBuckets; ++i) {
            seen += counts_[i];
            if (seen >= rank && seen > 0) {
                const uint32_t limit = static_cast<uint32_t>(i + 1) * kBucketUs;
                return limit < max_us_ ? limit : max_us_;
            }
        }
        return max_us_;
    }

    void reset() { *this = FrameTimeStats{}; }

private:
    std::array<uint32_t, kBuckets + 1> counts_{};
    uint64_t sum_us_ = 0;
    uint32_t total_ = 0;
    uint32_t max_us_ = 0;
};

} // namespace emu
