// Sound modes for the audio callback, apart from set(). Each works on mid (L+R)/2 and side (L-R)/2:
//   vocal: side down to 0.5, mid with less mud at 300 Hz (-4 dB), more presence at 3.2 kHz (+5 dB) and a little air
//          above 8 kHz (+2 dB), and a gentle compressor (2.5:1 from -20 dBFS, soft knee, 10 ms / 150 ms): a centred
//          singer comes forward.
//   night: a firmer compressor (3:1 from -30 dBFS) for listening quietly: loud bits down, quiet ones up.
//   wide:  side up to 1.4: a wider stage.
// The side loses what lies under 150 Hz in all three, so that the bass stays centred. The compressor gives back on
// mid what it takes away on average (at most 6 dB), and a slow level match on K-weighted power (-6 .. +4 dB) keeps
// the loudness where it was, so that switching compares fairly. Strength 0..1 scales every part, and changes glide,
// so nothing clicks. Turned off, the music passes through untouched once the filters have rung out.
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace offbeat {

class SoundMode {
public:
    enum Mode { off, vocal, night, wide };

    explicit SoundMode(int rate) { set_rate(rate); }

    // While the callback is stopped.
    void set_rate(int rate) {
        rate_ = rate;
        side_hp_ = rate > 400 ? Biquad::highpass(150, rate) : Biquad{};
        k1_ = Biquad::shelf(1681.97, 3.99984, rate);  // BS.1770's K-weighting, rebuilt for any rate
        k2_ = Biquad::highpass(38.13, rate, 0.5);
        attack_ = 1 - std::exp(-1.0 / (0.010 * rate));
        release_ = 1 - std::exp(-1.0 / (0.150 * rate));
        match_rate_ = 1 - std::exp(-1.0 / (1.0 * rate));
        glide_ = static_cast<double>(kStep) / (0.3 * rate);  // 0 to full in 300 ms
        ring_out_ = rate / 2 / static_cast<int>(kStep);
        reset();
        k_ = 0;
        mode_ = off;
        active_ = false;
        idle_for_ = ring_out_;
    }

    // Any thread.
    void set(Mode m, float strength) {
        mode_want_.store(m, std::memory_order_relaxed);
        strength_.store(std::isfinite(strength) ? std::clamp(strength, 0.0F, 1.0F) : 0.0F, std::memory_order_relaxed);
    }

    bool active() const { return active_; }  // callback only

    void run(float& l, float& r) { run(l, r, nullptr); }

    // `lead`, for measuring: another SoundMode that has just run on the whole mix lends its gains, so that parts of a
    // mix can be followed through the same processing one by one.
    void run(float& l, float& r, const SoundMode* lead) {
        if (tick_++ % kStep == 0) update();
        if (!active_) return;
        const Profile& p = kProfiles[mode_];
        const double m_in = (static_cast<double>(l) + r) / 2, s_in = (static_cast<double>(l) - r) / 2;
        double m = m_in;
        for (auto& f : mid_) m = f.run(m);
        double s = 0;
        if (s_in != 0 || !side_.quiet()) {  // a mono song has no side to work on
            const double h = side_.run(s_in);
            s = (s_in + (h - s_in) * k_) * (1 + (p.side - 1) * k_);
        }
        if (p.ratio > 1) {
            const double e = m * m;
            env_ += (e > env_ ? attack_ : release_) * (e - env_);
            const double over = 10 * std::log10(env_ + 1e-20) - p.threshold, slope = 1 - 1 / p.ratio;
            const double reduce = over <= -kKnee / 2 ? 0 : over >= kKnee / 2 ? over * slope : slope * (over + kKnee / 2) * (over + kKnee / 2) / (2 * kKnee);
            if (lead) {
                gr_ = lead->gr_, up_ = lead->up_;
            } else {
                gr_ = reduce * k_;
                up_ += match_rate_ * (std::min(gr_, 6.0) - up_);  // make-up: what it takes away on average, at most 6 dB
            }
            if (gr_ > 0 || up_ > 0) m *= std::pow(10, (up_ - gr_) / 20);
        }
        // Level match: K-weighted power of mid and side, before and after.
        const auto weigh = [this](std::array<double, 4>& st, double x) { return k2_.run(k1_.run(x, &st[0]), &st[2]); };
        const double mi = weigh(kw_[0], m_in), si = weigh(kw_[1], s_in), mo = weigh(kw_[2], m), so = weigh(kw_[3], s);
        p_in_ += match_rate_ * (mi * mi + si * si - p_in_);
        p_out_ += match_rate_ * (mo * mo + so * so - p_out_);
        if (lead) {
            gain_ = lead->gain_;
        } else if (p_in_ > 1e-12 && p_out_ > 1e-12) {
            gain_ = 1 + (std::clamp(std::sqrt(p_in_ / p_out_), 0.5, 1.585) - 1) * k_;  // -6 .. +4 dB
        }
        l = static_cast<float>((m + s) * gain_);
        r = static_cast<float>((m - s) * gain_);
    }

private:
    struct Biquad {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        double z[2] = {0, 0};
        bool quiet() const { return z[0] == 0 && z[1] == 0; }
        double run(double x) { return run(x, z); }
        double run(double x, double* s) const {  // transposed direct form II
            const double y = b0 * x + s[0];
            s[0] = b1 * x - a1 * y + s[1];
            s[1] = b2 * x - a2 * y;
            return y;
        }
        static Biquad make(double b0, double b1, double b2, double a0, double a1, double a2) {
            return {b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0, {0, 0}};
        }
        // The cookbook's (R. Bristow-Johnson). Above 0.45 of the rate there is no room: then they pass everything.
        static Biquad peak(double hz, double q, double db, double rate) {
            if (hz > 0.45 * rate || db == 0) return {};
            const double w = 2 * std::numbers::pi * hz / rate, al = std::sin(w) / (2 * q), a = std::pow(10, db / 40);
            return make(1 + al * a, -2 * std::cos(w), 1 - al * a, 1 + al / a, -2 * std::cos(w), 1 - al / a);
        }
        static Biquad shelf(double hz, double db, double rate) {  // high shelf, Q 0.707
            if (hz > 0.45 * rate || db == 0) return {};
            const double w = 2 * std::numbers::pi * hz / rate, a = std::pow(10, db / 40), c = std::cos(w);
            const double al = std::sin(w) / std::numbers::sqrt2, t = 2 * std::sqrt(a) * al;
            return make(a * ((a + 1) + (a - 1) * c + t), -2 * a * ((a - 1) + (a + 1) * c), a * ((a + 1) + (a - 1) * c - t),
                        (a + 1) - (a - 1) * c + t, 2 * ((a - 1) - (a + 1) * c), (a + 1) - (a - 1) * c - t);
        }
        static Biquad highpass(double hz, double rate, double q = std::numbers::sqrt2 / 2) {
            const double w = 2 * std::numbers::pi * hz / rate, al = std::sin(w) / (2 * q), c = std::cos(w);
            return make((1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + al, -2 * c, 1 - al);
        }
    };

    struct Profile {
        double side, mud, presence, air;  // side gain; dB at 300 Hz, 3.2 kHz and above 8 kHz
        double ratio, threshold;          // compressor on mid; ratio 1: none
    };
    static constexpr Profile kProfiles[] = {
        {1, 0, 0, 0, 1, 0},             // off
        {0.5, -4, 5, 2, 2.5, -20},      // vocal
        {1, 0, 1, 0, 3, -30},           // night
        {1.4, 0, 0, 1, 1, 0},           // wide
    };
    static constexpr std::size_t kStep = 8;  // frames between looks at the target
    static constexpr double kKnee = 6;      // dB

    void design() {
        const Profile& p = kProfiles[mode_];
        const double k = k_;
        Biquad f[3] = {Biquad::peak(300, 1, p.mud * k, rate_), Biquad::peak(3200, 0.8, p.presence * k, rate_), Biquad::shelf(8000, p.air * k, rate_)};
        for (std::size_t i = 0; i < 3; ++i) {
            f[i].z[0] = mid_[i].z[0], f[i].z[1] = mid_[i].z[1];
            mid_[i] = f[i];
        }
    }

    void reset() {
        for (auto& f : mid_) f = {};
        side_ = side_hp_;
        kw_ = {};
        env_ = p_in_ = p_out_ = gr_ = up_ = 0;
        gain_ = 1;
    }

    // A change of mode first glides the old one out, then the new one in.
    void update() {
        const auto want = static_cast<Mode>(mode_want_.load(std::memory_order_relaxed));
        if (want != mode_ && k_ == 0) mode_ = want;
        const double target = want == mode_ && mode_ != off ? strength_.load(std::memory_order_relaxed) : 0;
        if (k_ != target) {
            k_ = k_ < target ? std::min(target, k_ + glide_) : std::max(target, k_ - glide_);
            design();
        }
        if (k_ > 0 || target > 0) idle_for_ = 0;
        else if (idle_for_ < ring_out_) ++idle_for_;
        if (!active_ && idle_for_ >= ring_out_) return;
        const auto flush = [](double& v) { if (std::abs(v) < 1e-15) v = 0; };  // numbers too small to hear are slow
        for (auto& f : mid_) flush(f.z[0]), flush(f.z[1]);
        flush(side_.z[0]), flush(side_.z[1]);
        active_ = idle_for_ < ring_out_;
        if (!active_) reset();
    }

    double rate_ = 48000;
    std::atomic<int> mode_want_{off};
    std::atomic<float> strength_{0};
    Mode mode_ = off;
    double k_ = 0, glide_ = 0;  // strength now, and its step
    std::array<Biquad, 3> mid_{};
    Biquad side_hp_, side_, k1_, k2_;
    std::array<std::array<double, 4>, 4> kw_{};  // K-weighting state: mid and side, in and out
    double attack_ = 0, release_ = 0, match_rate_ = 0;
    double env_ = 0, gr_ = 0, up_ = 0, p_in_ = 0, p_out_ = 0, gain_ = 1;
    std::size_t tick_ = 0;
    int idle_for_ = 0, ring_out_ = 0;
    bool active_ = false;
};

}  // namespace offbeat
