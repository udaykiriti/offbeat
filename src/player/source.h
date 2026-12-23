// A file as stereo at the rate the sound card runs at, with the resampling done here: miniaudio's resampler starts from silence, so two
// 44.1 kHz files that belong together would click at the join. This one continues the curve at both ends.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <numeric>
#include <string>
#include <vector>

#include "decode/decode.h"

namespace offbeat {

class Source {
public:
    // `out`: the rate to give; 0 = decide later with to(), once rate() is known.
    explicit Source(const std::string& path, int out = 0) : dec_(path, 0, 2) {
        if (out > 0) to(out);
    }

    int rate() const { return dec_.rate(); }  // the file's own

    // Before the first read().
    void to(int out) {
        rate_out_ = out;
        if (!dec_.ok() || dec_.rate() <= 0) return;
        const int rate = dec_.rate(), g = std::gcd(rate, out);
        up_ = out / g;
        down_ = rate / g;
        if (up_ == down_) return;
        // Flat to 20 kHz, and 115 dB down from the lower of the two Nyquist frequencies on, so nothing above it is
        // mirrored or folded into what is heard. A Kaiser window, sized by Kaiser's formula for that transition.
        const double stop = std::min(rate, out) / 2.0, pass = std::min(20000.0, 0.9 * stop), atten = 115;
        const double cut = (pass + stop) / rate, width = 2 * std::numbers::pi * (stop - pass) / rate;
        half_ = 2 * static_cast<std::int64_t>(std::ceil((atten - 7.95) / (2.285 * width) / 4));  // even, for read()
        taps_.resize(static_cast<std::size_t>(up_ * 2 * half_));
        const double beta = 0.1102 * (atten - 8.7), norm = std::cyl_bessel_i(0.0, beta);
        for (std::int64_t p = 0; p < up_; ++p) {
            float* t = &taps_[static_cast<std::size_t>(p * 2 * half_)];
            double sum = 0;
            for (std::int64_t i = 0; i < 2 * half_; ++i) {
                const double x = static_cast<double>(i - half_ + 1) - static_cast<double>(p) / static_cast<double>(up_);
                const double u = x / static_cast<double>(half_), a = std::numbers::pi * x * cut;
                const double w = std::abs(u) >= 1 ? 0 : std::cyl_bessel_i(0.0, beta * std::sqrt(1 - u * u)) / norm;
                const double v = (std::abs(a) < 1e-9 ? 1 : std::sin(a) / a) * w;
                t[i] = static_cast<float>(v);
                sum += v;
            }
            for (std::int64_t i = 0; i < 2 * half_; ++i) t[i] = static_cast<float>(t[i] / sum);
        }
    }

    bool ok() const { return dec_.ok(); }
    const std::string& error() const { return dec_.error(); }
    // as promised by the header; a damaged header's NaN, infinite or absurd length must not reach llround
    std::int64_t frames() const {
        const double d = dec_.duration();
        return std::isfinite(d) && d > 0 ? std::llround(std::min(d, 1e6) * rate_out_) : 0;
    }

    bool seek(double seconds) {
        in_.clear();
        out_ = first_ = 0;
        primed_ = ended_ = false;
        return dec_.seek(seconds);
    }

    std::size_t read(float* out, std::size_t n) {
        if (up_ == down_) return pull(out, n);
        std::size_t done = 0;
        while (done < n) {
            const std::int64_t at = out_ * down_ / up_, phase = out_ * down_ % up_;
            if (!primed_ || (!ended_ && at + half_ >= first_ + have())) {
                more();
                continue;
            }
            if (ended_ && at >= end_) break;
            const float* x = &in_[static_cast<std::size_t>(2 * (at - half_ + 1 - first_))];
            const float* t = &taps_[static_cast<std::size_t>(phase * 2 * half_)];
            // Four sums side by side (half_ is even): the compiler may not split one by itself.
            float l0 = 0, l1 = 0, l2 = 0, l3 = 0, r0 = 0, r1 = 0, r2 = 0, r3 = 0;
            for (std::int64_t i = 0; i < 2 * half_; i += 4, x += 8) {
                l0 += x[0] * t[i], r0 += x[1] * t[i];
                l1 += x[2] * t[i + 1], r1 += x[3] * t[i + 1];
                l2 += x[4] * t[i + 2], r2 += x[5] * t[i + 2];
                l3 += x[6] * t[i + 3], r3 += x[7] * t[i + 3];
            }
            out[2 * done] = l0 + l1 + l2 + l3;
            out[2 * done + 1] = r0 + r1 + r2 + r3;
            ++done;
            ++out_;
        }
        return done;
    }

private:
    std::int64_t have() const { return static_cast<std::int64_t>(in_.size() / 2); }

    std::size_t pull(float* out, std::size_t n) {
        const std::size_t got = dec_.read(out, n);
        for (std::size_t i = 0; i < 2 * got; ++i)
            if (!std::isfinite(out[i])) out[i] = 0;
        return got;
    }

    // Beyond an edge the wave is mirrored through the edge sample, which keeps its value and slope.
    float beyond(std::int64_t edge, std::int64_t dir, std::int64_t i, int ch, std::int64_t count) const {
        const std::int64_t inner = std::clamp<std::int64_t>(edge - dir * i, 0, count - 1);
        return 2 * in_[static_cast<std::size_t>(2 * edge + ch)] - in_[static_cast<std::size_t>(2 * inner + ch)];
    }

    void more() {
        const std::int64_t keep_from = out_ * down_ / up_ - half_ + 1;
        if (primed_ && keep_from - first_ > 4096) {
            in_.erase(in_.begin(), in_.begin() + static_cast<std::ptrdiff_t>(2 * (keep_from - first_)));
            first_ = keep_from;
        }
        const std::size_t old = in_.size(), want = static_cast<std::size_t>(std::max<std::int64_t>(4096, half_ + 1));
        in_.resize(old + 2 * want);
        const std::size_t got = pull(&in_[old], want);
        in_.resize(old + 2 * got);
        if (!primed_) {
            primed_ = true;
            std::vector<float> pre(static_cast<std::size_t>(2 * half_), 0.0F);
            if (got > 0)
                for (std::int64_t i = 1; i <= half_; ++i)
                    for (int c = 0; c < 2; ++c) pre[static_cast<std::size_t>(2 * (half_ - i) + c)] = beyond(0, -1, i, c, have());
            in_.insert(in_.begin(), pre.begin(), pre.end());
            first_ = -half_;
        }
        if (got < want) {
            ended_ = true;
            end_ = first_ + have();
            const std::int64_t count = have();
            std::vector<float> post;
            for (std::int64_t i = 1; i <= half_ + 1; ++i)
                for (int c = 0; c < 2; ++c) post.push_back(beyond(count - 1, 1, i, c, count));
            in_.insert(in_.end(), post.begin(), post.end());
        }
    }

    Decoder dec_;
    int rate_out_ = 0;
    std::int64_t up_ = 1, down_ = 1, half_ = 0;
    std::vector<float> taps_;             // up_ phases of 2 * half_ coefficients
    std::vector<float> in_;               // stereo input frames, the first one is frame first_ of the file
    std::int64_t first_ = 0, out_ = 0, end_ = 0;
    bool primed_ = false, ended_ = false;
};

}  // namespace offbeat
