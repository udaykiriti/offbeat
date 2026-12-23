// A look-ahead peak limiter for the audio callback. The sound comes out latency() frames late, so the gain is already
// down when a peak arrives: it falls along a straight line over 2 ms and comes back up over about 80 ms. Peaks are
// looked for between the samples too, at four times the rate, so that the converter after it does not clip either.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace offbeat {

class Limiter {
public:
    static constexpr float kCeiling = 0.8912509F;  // -1 dBTP, kept

    explicit Limiter(int rate) {
        for (int k = 1; k < kOver; ++k)
            for (int j = 0; j < 2 * kHalf; ++j) {  // windowed sinc through the point k / kOver after frame kHalf - 1
                const double t = j - (kHalf - 1) - static_cast<double>(k) / kOver, a = std::numbers::pi * t;
                const double u = t / (kHalf + 1), w = std::cyl_bessel_i(0.0, 6 * std::sqrt(std::max(0.0, 1 - u * u)));
                taps_[k - 1][j] = static_cast<float>((std::abs(a) < 1e-9 ? 1 : std::sin(a) / a) * w);
            }
        for (auto& phase : taps_) {
            float sum = 0;
            for (float v : phase) sum += v;
            for (float& v : phase) v /= sum;
        }
        set_rate(rate);
    }

    void set_rate(int rate) {
        look_ = look(rate);
        release_ = 1 - std::exp(-1.0 / (0.08 * rate));
        in_ = {};
        need_.fill(1);
        hold_.fill(1);
        sum_ = look_;
        gain_ = 1;
        n_ = 0;
        low_ = -kN;
    }

    static int latency(int rate) { return look(rate) + kHalf - 1; }

    // `on`: a gain or the equaliser can lift the sound over full scale. Otherwise the samples pass untouched, only late.
    void run(float& l, float& r, bool on) {
        in_[n_ % kN] = {l, r};
        const std::int64_t c = n_ - kHalf;  // the frame whose neighbourhood is complete
        double need = 1;
        if (on) {
            const std::array<float, 2>* x = &in_[0];
            const auto at = [&](std::int64_t i) -> const std::array<float, 2>& { return x[static_cast<std::size_t>(i) % kN]; };
            float top = std::max(std::abs(at(c)[0]), std::abs(at(c)[1]));
            for (const auto& phase : taps_) {  // between c and c + 1
                float a = 0, b = 0;
                for (int j = 0; j < 2 * kHalf; ++j) {
                    const auto& f = at(c - kHalf + 1 + j);
                    a += f[0] * phase[static_cast<std::size_t>(j)];
                    b += f[1] * phase[static_cast<std::size_t>(j)];
                }
                top = std::max({top, std::abs(a), std::abs(b)});
            }
            // Frame c also takes the peaks just before it, found one step ago.
            const float both = std::max(top, between_);
            between_ = top;
            if (both > kAim) need = kAim / both;
        } else {
            between_ = 0;
        }
        need_[n_ % kN] = need;
        if (need < 1) low_ = n_;
        // The lowest need of the last look_ + 1 frames, then its average over look_ frames: a ramp that is down in time.
        double hold = 1;
        if (n_ - low_ <= look_)
            for (std::int64_t i = 0; i <= look_; ++i) hold = std::min(hold, need_[static_cast<std::size_t>(n_ - i) % kN]);
        sum_ += hold - hold_[static_cast<std::size_t>(n_ - look_) % kN];
        hold_[n_ % kN] = hold;
        if (n_ % look_ == 0) {  // no drift over hours
            sum_ = 0;
            for (std::int64_t i = 0; i < look_; ++i) sum_ += hold_[static_cast<std::size_t>(n_ - i) % kN];
        }
        const double down = sum_ / look_;
        gain_ = down < gain_ ? down : gain_ + (down - gain_) * release_;
        if (gain_ > 1 - 1e-7) gain_ = 1;
        const auto& o = in_[static_cast<std::size_t>(n_ - look_ - kHalf + 1) % kN];
        ++n_;
        if (gain_ == 1) {
            l = o[0], r = o[1];
        } else {
            l = static_cast<float>(o[0] * gain_), r = static_cast<float>(o[1] * gain_);
        }
    }

private:
    static constexpr std::size_t kN = 1024;  // frames of history, a power of two
    static constexpr int kHalf = 8, kOver = 4;
    static constexpr float kAim = 0.8855F;  // -1.06 dB: four points per sample can miss the top of a sudden edge by a bit
    static int look(int rate) { return std::clamp(rate / 500, 1, static_cast<int>(kN) - 2 * kHalf - 2); }  // 2 ms

    std::array<std::array<float, 2 * kHalf>, kOver - 1> taps_{};
    std::array<std::array<float, 2>, kN> in_{};
    std::array<double, kN> need_{}, hold_{};
    double sum_ = 0, gain_ = 1, release_ = 0;
    float between_ = 0;
    std::int64_t n_ = 0, low_ = 0, look_ = 1;
};

}  // namespace offbeat
