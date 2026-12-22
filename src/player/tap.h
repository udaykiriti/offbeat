// The last few thousand samples that were played, for a visualiser. One writer (the audio callback), any number
// of readers. Nobody blocks, waits or allocates: a reader that was overtaken while copying is told so.
#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace offbeat {

template <std::size_t N>
class Tap {
public:
    // Writer: announce a block of n, put its samples, then publish it.
    void begin(std::size_t n) {
        w_ = written_.load(std::memory_order_relaxed);
        claimed_.store(w_ + n, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);  // a reader that sees one new sample also sees the claim
    }
    void put(float v) { buf_[w_++ % N].store(v, std::memory_order_relaxed); }
    void publish() { written_.store(w_, std::memory_order_release); }

    // Reader: the latest n <= N samples, oldest first, zeros before the first one. False if the writer overwrote
    // some of them while they were copied; then try again or show the last picture.
    bool latest(float* out, std::size_t n) const {
        const std::uint64_t w = written_.load(std::memory_order_acquire);
        for (std::size_t i = 0; i < n; ++i) {
            const std::uint64_t at = w - n + i;  // wraps below 0 for the samples before the first
            out[i] = at < w ? buf_[at % N].load(std::memory_order_relaxed) : 0.0F;
        }
        std::atomic_thread_fence(std::memory_order_acquire);
        return claimed_.load(std::memory_order_relaxed) <= w + N - n;
    }

private:
    std::array<std::atomic<float>, N> buf_{};
    std::atomic<std::uint64_t> written_{0}, claimed_{0};
    std::uint64_t w_ = 0;  // writer only
};

}  // namespace offbeat
