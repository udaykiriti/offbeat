// Ten peaking filters, an octave apart. Belongs to the audio callback, apart from set().
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>

namespace offbeat {

class Equaliser {
public:
    static constexpr std::size_t kBands = 10;
    static constexpr double kMax = 12;  // dB, up and down
    using Curve = std::array<float, kBands>;

    static constexpr double hz(std::size_t band) { return 31.25 * static_cast<double>(1 << band); }

    explicit Equaliser(int rate) { design(rate); }

    // While the callback is stopped, and never at the same time as set(): the same curve, for another rate.
    void set_rate(int rate) {
        design(rate);
        Curve c;
        for (std::size_t b = 0; b < kBands; ++b) c[b] = target_[b].load(std::memory_order_relaxed);
        set(c);
        for (std::size_t i = 0; i <= kBands; ++i) {
            from_[i] = now_[i] = to_[i] = target_[i].load(std::memory_order_relaxed);
            if (i < kBands) filter_[i] = filter(i, now_[i]);
        }
        gain_ = std::pow(10, now_[kBands] / 20);
        glide_ = kGlide;
        state_ = {};
    }

    // Any thread, one at a time. Everything is turned down by as much as the curve lifts its loudest point, so that nothing clips.
    void set(Curve curve) {
        for (float& db : curve) db = std::isfinite(db) ? std::clamp(db, static_cast<float>(-kMax), static_cast<float>(kMax)) : 0;
        double top = 0;
        for (int i = 0; i <= 1000; ++i) {
            const auto z = std::polar(1.0, -2 * std::numbers::pi * 20 * std::pow(1000, i / 1000.0) / rate_);
            std::complex<double> h = 1;
            for (std::size_t b = 0; b < kBands; ++b) {
                const Filter f = filter(b, curve[b]);
                h *= (f.b0 + z * (f.b1 + z * f.b2)) / (1.0 + z * (f.b1 + z * f.a2));
            }
            top = std::max(top, 20 * std::log10(std::abs(h)));
        }
        for (std::size_t b = 0; b < kBands; ++b) target_[b].store(curve[b], std::memory_order_relaxed);
        target_[kBands].store(static_cast<float>(-top), std::memory_order_relaxed);
    }

    bool active() const { return active_; }  // callback only

    void run(float& l, float& r) {
        if (tick_++ % kStep == 0) update();
        if (!active_) return;
        double x[2] = {l * gain_, r * gain_};
        for (std::size_t b = 0; b < kBands; ++b) {
            const Filter& f = filter_[b];
            for (int c = 0; c < 2; ++c) {
                double* s = state_[b][c];
                const double y = f.b0 * x[c] + s[0];
                s[0] = f.b1 * (x[c] - y) + s[1];  // a1 = b1 in a peaking filter
                s[1] = f.b2 * x[c] - f.a2 * y;
                x[c] = y;
            }
        }
        l = static_cast<float>(x[0]);
        r = static_cast<float>(x[1]);
    }

private:
    struct Filter {
        double b0 = 1, b1 = 0, b2 = 0, a2 = 0;
    };
    static constexpr std::size_t kStep = 8;  // frames between looks at the target
    static constexpr int kGlide = 240;         // steps from one curve to the next, 40 ms

    void design(int rate) {
        rate_ = rate;
        for (std::size_t b = 0; b < kBands; ++b) {
            const double w = 2 * std::numbers::pi * hz(b) / rate;
            cos_[b] = std::cos(w);
            alpha_[b] = std::sin(w) / (2 * std::numbers::sqrt2);  // Q = 1.41, one octave wide
        }
    }

    Filter filter(std::size_t b, double db) const {
        if (hz(b) > 0.45 * rate_) return {};  // a slow card (a headset's 16 kHz) has no room for the top bands
        const double a = std::pow(10, db / 40), n = 1 / (1 + alpha_[b] / a);
        return {(1 + alpha_[b] * a) * n, -2 * cos_[b] * n, (1 - alpha_[b] * a) * n, (1 - alpha_[b] / a) * n};
    }

    // All bands and the gain for all glide together, so that a moved slider does not crackle and nothing gets too
    // loud on the way.
    void update() {
        for (std::size_t i = 0; i <= kBands; ++i)
            if (const float to = target_[i].load(std::memory_order_relaxed); to != to_[i]) {
                from_ = now_;
                to_[i] = to;
                glide_ = 0;
            }
        if (glide_ < kGlide) {
            ++glide_;
            for (std::size_t i = 0; i <= kBands; ++i) {
                if (now_[i] == to_[i] && from_[i] == to_[i]) continue;
                now_[i] = glide_ == kGlide ? to_[i] : from_[i] + (to_[i] - from_[i]) * static_cast<float>(glide_) / kGlide;
                if (i < kBands) filter_[i] = filter(i, now_[i]);
                else gain_ = std::pow(10, now_[i] / 20);
            }
        }
        const bool flat = glide_ == kGlide && std::all_of(to_.begin(), to_.end(), [](float db) { return db == 0; });
        if (!flat) flat_for_ = 0;
        else if (flat_for_ < kRingOut) ++flat_for_;  // the lowest filter rings for a moment, then the music passes through untouched
        if (!active_ && flat) return;
        for (auto& band : state_)  // numbers too small to hear are slow to calculate with
            for (auto& channel : band)
                for (double& s : channel)
                    if (std::abs(s) < 1e-15) s = 0;
        active_ = flat_for_ < kRingOut;
        if (!active_) state_ = {};
    }
    static constexpr int kRingOut = 48000 / 2 / static_cast<int>(kStep);

    double rate_ = 48000;
    std::array<double, kBands> cos_{}, alpha_{};
    std::array<std::atomic<float>, kBands + 1> target_{};  // dB; the last is the gain for all
    std::array<float, kBands + 1> from_{}, now_{}, to_{};
    std::array<Filter, kBands> filter_{};
    std::array<std::array<double[2], 2>, kBands> state_{};
    double gain_ = 1;
    std::size_t tick_ = 0;
    int flat_for_ = kRingOut, glide_ = kGlide;
    bool active_ = false;
};

}  // namespace offbeat
