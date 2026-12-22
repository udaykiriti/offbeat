#include "analysis/analysis.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

#include "analysis/fft.h"
#include "analysis/strip.h"
#include "decode/decode.h"

// The file streams through once. Loudness, peak and audible range use every sample at the file's own rate; the rest
// uses a mono signal at 22 to 24 kHz. Only one number per 3 ms (onset strength) and per 10 ms (level) is kept.

namespace offbeat {
namespace {

constexpr std::size_t kFrame = 1024, kHop = 256;           // timbre and onsets: 46 ms windows every 12 ms
constexpr std::size_t kKeyFrame = 8192, kKeyHop = 4096;    // chroma needs fine frequency steps
constexpr std::size_t kBands = 40, kMfcc = Features::kTimbre / 2;
constexpr double kPi = std::numbers::pi;

struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    double run(double x, double& z1, double& z2) const {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

// The K-weighting of BS.1770, which is tabulated for 48 kHz only, rebuilt from its analogue prototype for any rate.
Biquad shelf(int rate) {
    const double k = std::tan(kPi * std::min(1681.974450955533 / rate, 0.45)), q = 0.7071752369554196;
    const double vh = std::pow(10, 3.999843853973347 / 20), vb = std::pow(vh, 0.4996667741545416), a0 = 1 + k / q + k * k;
    return {(vh + vb * k / q + k * k) / a0, 2 * (k * k - vh) / a0, (vh - vb * k / q + k * k) / a0, 2 * (k * k - 1) / a0,
            (1 - k / q + k * k) / a0};
}
Biquad high_pass(int rate) {
    const double k = std::tan(kPi * std::min(38.13547087602444 / rate, 0.45)), q = 0.5003270373238773, a0 = 1 + k / q + k * k;
    return {1, -2, 1, 2 * (k * k - 1) / a0, (1 - k / q + k * k) / a0};
}

double lufs(double power) { return power > 0 ? -0.691 + 10 * std::log10(power) : -1000; }
double mel(double hz) { return 2595 * std::log10(1 + hz / 700); }
double hertz(double m) { return 700 * (std::pow(10, m / 2595) - 1); }
float unit(double v) { return static_cast<float>(std::clamp(v, 0.0, 1.0)); }

double correlation(const std::array<double, 12>& a, const std::array<double, 12>& b, int shift) {
    double ma = 0, mb = 0, ab = 0, aa = 0, bb = 0;
    for (std::size_t i = 0; i < 12; ++i) ma += a[i] / 12, mb += b[i] / 12;
    for (std::size_t i = 0; i < 12; ++i) {
        const double x = a[(i + static_cast<std::size_t>(shift)) % 12] - ma, y = b[i] - mb;
        ab += x * y, aa += x * x, bb += y * y;
    }
    return aa > 0 ? ab / std::sqrt(aa * bb) : 0;
}

class Analyser {
public:
    Analyser(int channels, int rate)
        : channels_(static_cast<std::size_t>(channels)), rate_(rate), shelf_(shelf(rate)), high_(high_pass(rate)), state_(channels_),
          weight_(channels_, 1.0), tenth_(std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(rate / 10.0)))),
          hundredth_(std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(rate / 100.0)))),
          factor_(static_cast<std::size_t>(std::max(1, rate / 22050))), low_rate_(static_cast<double>(rate) / static_cast<double>(factor_)) {
        if (channels == 1) weight_ = {2};  // it plays on both speakers
        if (channels == 5) weight_ = {1, 1, 1, 1.41, 1.41};
        if (channels == 6) weight_ = {1, 1, 1, 0, 1.41, 1.41};  // without the bass channel, as the standard says
        if (factor_ > 1) {  // Hann-windowed sinc, -6 dB at 0.45 of the new rate
            const std::size_t half = 16 * factor_;
            double sum = 0;
            for (std::size_t i = 0; i <= 2 * half; ++i) {
                const double x = static_cast<double>(i) - static_cast<double>(half), c = 0.9 / static_cast<double>(factor_);
                const double v = (x == 0 ? 1 : std::sin(kPi * c * x) / (kPi * c * x)) * (0.5 + 0.5 * std::cos(kPi * x / static_cast<double>(half + 1)));
                fir_.push_back(static_cast<float>(v));
                sum += v;
            }
            for (float& v : fir_) v = static_cast<float>(v / sum);
            raw_.assign(half, 0.0F);
        }
        // Triangular mel filters between 30 Hz and 10 kHz.
        const double top = std::min(10000.0, low_rate_ / 2), bin = low_rate_ / kFrame;
        std::array<double, kBands + 2> edge{};
        for (std::size_t i = 0; i < edge.size(); ++i)
            edge[i] = hertz(mel(30) + (mel(top) - mel(30)) * static_cast<double>(i) / (kBands + 1)) / bin;
        for (std::size_t b = 0; b < kBands; ++b) {
            const double lo = std::min(edge[b], edge[b + 1] - 1), mid = edge[b + 1], hi = std::max(edge[b + 2], mid + 1);
            first_[b] = static_cast<std::size_t>(std::max(0.0, std::ceil(lo)));
            for (std::size_t k = first_[b]; k <= kFrame / 2 && static_cast<double>(k) < hi; ++k) {
                const double f = static_cast<double>(k);
                filter_[b].push_back(static_cast<float>(std::max(0.0, f < mid ? (f - lo) / (mid - lo) : (hi - f) / (hi - mid))));
            }
        }
        for (std::size_t c = 0; c < kMfcc; ++c)
            for (std::size_t b = 0; b < kBands; ++b)
                dct_[c][b] = std::sqrt((c ? 2.0 : 1.0) / kBands) * std::cos(kPi * static_cast<double>(c) * (static_cast<double>(b) + 0.5) / kBands);
    }

    void push(const float* x, std::size_t frames) {
        if (channels_ == 2) return push_stereo(x, frames);
        for (std::size_t i = 0; i < frames; ++i, x += channels_) {
            float mono = 0, top = 0;
            for (std::size_t c = 0; c < channels_; ++c) {
                const float s = std::isfinite(x[c]) ? std::clamp(x[c], -8.0F, 8.0F) : 0;  // float files may hold anything
                mono += s;
                top = std::max(top, std::abs(s));
                auto& z = state_[c];
                const double y = high_.run(shelf_.run(s, z[0], z[1]), z[2], z[3]);
                power_ += weight_[c] * y * y;
            }
            level_ = std::max(level_, top);
            raw_.push_back(mono / static_cast<float>(channels_));
            ++frames_;
            if (frames_ % hundredth_ == 0) close_level();
            if (frames_ % tenth_ == 0) {
                tenths_.push_back(static_cast<float>(power_ / static_cast<double>(tenth_)));
                power_ = 0;
            }
        }
        decimate();
        spectra();
    }

    // The same as push, with both channels' filters side by side so that they run as one vector of two doubles.
    void push_stereo(const float* x, std::size_t frames) {
        for (std::size_t i = 0; i < frames; ++i, x += 2) {
            double s[2], y[2];
            float mono = 0, top = 0;
            for (std::size_t c = 0; c < 2; ++c) {
                const float v = std::isfinite(x[c]) ? std::clamp(x[c], -8.0F, 8.0F) : 0;
                mono += v;
                top = std::max(top, std::abs(v));
                s[c] = v;
            }
            for (std::size_t c = 0; c < 2; ++c) {
                const double t = shelf_.b0 * s[c] + kz_[0][c];
                kz_[0][c] = shelf_.b1 * s[c] - shelf_.a1 * t + kz_[1][c];
                kz_[1][c] = shelf_.b2 * s[c] - shelf_.a2 * t;
                y[c] = high_.b0 * t + kz_[2][c];
                kz_[2][c] = high_.b1 * t - high_.a1 * y[c] + kz_[3][c];
                kz_[3][c] = high_.b2 * t - high_.a2 * y[c];
            }
            power_ += weight_[0] * y[0] * y[0];
            power_ += weight_[1] * y[1] * y[1];
            level_ = std::max(level_, top);
            raw_.push_back(mono / 2);
            ++frames_;
            if (frames_ % hundredth_ == 0) close_level();
            if (frames_ % tenth_ == 0) {
                tenths_.push_back(static_cast<float>(power_ / static_cast<double>(tenth_)));
                power_ = 0;
            }
        }
        decimate();
        spectra();
    }

    Features finish() {
        Features f;
        if (frames_ == 0) return f;
        if (frames_ % hundredth_) close_level();
        raw_.insert(raw_.end(), fir_.size() / 2, 0.0F);
        decimate();
        spectra();
        // Shorter than one window: measure it with silence behind.
        const std::size_t have = low_.size();
        if (seen_ == 0 && key_frames_ == 0) low_.resize(std::max(have, kFrame), 0.0F);
        spectra();
        if (key_frames_ == 0) {
            low_.insert(low_.end(), kKeyFrame, 0.0F);
            chroma(low_.data());
        }

        loudness(f);
        audible(f);
        if (f.peak <= 0 || loud_frames_ == 0) return f;
        const double n = static_cast<double>(loud_frames_);
        f.brightness = static_cast<float>(centroid_ / n);
        for (std::size_t c = 0; c < kMfcc; ++c) {
            const double mean = mfcc_sum_[c] / n;
            f.timbre[c] = static_cast<float>(mean);
            f.timbre[c + kMfcc] = static_cast<float>(std::sqrt(std::max(0.0, mfcc_square_[c] / n - mean * mean)));
        }
        rhythm(f);
        key(f);
        // Intense music is loud, busy and bright; loud counts most. The ranges cover lullaby to metal.
        const double loud = unit((f.loudness + 30) / 24), busy = unit(f.onset_rate / 7), bright = unit(std::log2(std::max(f.brightness, 1.0F) / 600) / 2.3);
        f.energy = unit(0.5 * loud + 0.25 * busy + 0.25 * bright);
        return f;
    }

    std::string strip() const { return strip_.finish(); }

private:
    void close_level() {
        levels_.push_back(level_);
        level_ = 0;
    }

    void decimate() {
        if (factor_ == 1) {
            low_.insert(low_.end(), raw_.begin(), raw_.end());
            raw_.clear();
            return;
        }
        std::size_t at = 0;
        const std::size_t n = fir_.size(), half = n / 2;
        for (; at + n <= raw_.size(); at += factor_) {
            const float* x = &raw_[at];
            // The filter is symmetric. Four sums side by side, because the compiler may not reorder one.
            float s0 = 0, s1 = 0, s2 = 0, s3 = 0;
            for (std::size_t i = 0; i < half; i += 4) {
                s0 += fir_[i] * (x[i] + x[n - 1 - i]);
                s1 += fir_[i + 1] * (x[i + 1] + x[n - 2 - i]);
                s2 += fir_[i + 2] * (x[i + 2] + x[n - 3 - i]);
                s3 += fir_[i + 3] * (x[i + 3] + x[n - 4 - i]);
            }
            low_.push_back(s0 + s1 + s2 + s3 + fir_[half] * x[half]);
        }
        raw_.erase(raw_.begin(), raw_.begin() + static_cast<std::ptrdiff_t>(at));
    }

    void spectra() {
        for (; at_ + kFrame <= low_.size(); at_ += kHop) frame(&low_[at_]);
        for (; key_at_ + kKeyFrame <= low_.size(); key_at_ += kKeyHop) chroma(&low_[key_at_]);
        const std::size_t used = std::min(at_, key_at_);
        if (used > 65536) {
            low_.erase(low_.begin(), low_.begin() + static_cast<std::ptrdiff_t>(used));
            at_ -= used;
            key_at_ -= used;
        }
    }

    void frame(const float* x) {
        std::array<float, kFrame> w;
        std::array<float, kFrame / 2 + 1> p;
        for (std::size_t i = 0; i < kFrame; ++i) w[i] = x[i] * window_[i];
        fft_.power(w.data(), p.data());
        strip_.add(p.data(), p.size(), low_rate_ / kFrame);

        auto& now = bands_[seen_ % 3];
        for (std::size_t b = 0; b < kBands; ++b) {
            float s = 0;
            for (std::size_t k = 0; k < filter_[b].size(); ++k) s += filter_[b][k] * p[first_[b] + k];
            now[b] = std::log(s + 1e-7F);
        }
        // Compared with two frames back, because neighbouring windows overlap too much to differ.
        float rise = 0;
        if (seen_ >= 2) {
            const auto& before = bands_[(seen_ - 2) % 3];
            for (std::size_t b = 0; b < kBands; ++b) rise += std::max(0.0F, now[b] - before[b]);
        }
        rise_.push_back(rise / kBands);
        ++seen_;

        double sum = 0, weighted = 0, power = 0;
        for (std::size_t k = 1; k < p.size(); ++k) {
            const double m = std::sqrt(p[k]);
            sum += m;
            weighted += m * static_cast<double>(k);
            power += p[k];
        }
        if (power < 1e-7) return;  // silence has no timbre
        ++loud_frames_;
        centroid_ += weighted / sum * low_rate_ / kFrame;
        for (std::size_t c = 0; c < kMfcc; ++c) {
            double v = 0;
            for (std::size_t b = 0; b < kBands; ++b) v += dct_[c][b] * now[b];
            mfcc_sum_[c] += v;
            mfcc_square_[c] += v * v;
        }
    }

    // Spectral peaks between 65 Hz and 2 kHz, in third-semitone steps so that the tuning can be found at the end.
    void chroma(const float* x) {
        ++key_frames_;
        for (std::size_t i = 0; i < kKeyFrame; ++i) key_in_[i] = x[i] * key_window_[i];
        key_fft_.power(key_in_.data(), key_power_.data());
        const double bin = low_rate_ / kKeyFrame;
        std::array<double, 36> c{};
        double sum = 0;
        const auto last = std::min(key_power_.size() - 2, static_cast<std::size_t>(2000 / bin));
        for (std::size_t k = std::max<std::size_t>(2, static_cast<std::size_t>(65 / bin)); k <= last; ++k) {
            const float a = key_power_[k - 1], b = key_power_[k], d = key_power_[k + 1];
            if (b < 1e-9F || b <= a || b < d) continue;
            const double la = std::log(a + 1e-20), lb = std::log(b), ld = std::log(d + 1e-20);
            const double f = (static_cast<double>(k) + std::clamp((la - ld) / (2 * (la - 2 * lb + ld) - 1e-12), -0.5, 0.5)) * bin;
            const double pitch = 12 * std::log2(f / 261.6255653);
            const double part = pitch - std::floor(pitch / 12) * 12, m = std::sqrt(std::sqrt(b));  // compressed, so that the bass does not decide alone
            c[static_cast<std::size_t>(std::lround(part * 3)) % 36] += m;
            sum += m;
            const double angle = 2 * kPi * pitch;
            tune_re_ += m * std::cos(angle);
            tune_im_ += m * std::sin(angle);
        }
        if (sum > 0)
            for (std::size_t i = 0; i < 36; ++i) chroma_[i] += c[i] / sum;
    }

    void loudness(Features& f) const {
        std::vector<double> blocks;  // 400 ms, a new one every 100 ms
        for (std::size_t i = 3; i < tenths_.size(); ++i)
            blocks.push_back((static_cast<double>(tenths_[i - 3]) + tenths_[i - 2] + tenths_[i - 1] + tenths_[i]) / 4);
        if (blocks.empty()) {  // too short for the standard: plain average
            double s = power_;
            for (float t : tenths_) s += static_cast<double>(t) * static_cast<double>(tenth_);
            blocks.push_back(s / static_cast<double>(frames_));
        }
        const auto mean_above = [&](double gate) {
            double s = 0;
            std::size_t n = 0;
            for (double b : blocks)
                if (lufs(b) > gate) s += b, ++n;
            return n ? s / static_cast<double>(n) : 0;
        };
        const double gated = mean_above(std::max(-70.0, lufs(mean_above(-70)) - 10));
        f.loudness = static_cast<float>(std::max(-70.0, lufs(gated)));
    }

    void audible(Features& f) const {
        f.peak = *std::max_element(levels_.begin(), levels_.end());
        const float quiet = std::max(1e-3F, f.peak * 0.006F);  // -60 dB, or 44 dB below the peak
        const auto loud = [quiet](float v) { return v > quiet; };
        const auto a = std::find_if(levels_.begin(), levels_.end(), loud);
        if (a == levels_.end()) return;
        const auto b = std::find_if(levels_.rbegin(), levels_.rend(), loud).base();
        const double step = static_cast<double>(hundredth_) / rate_;
        f.audible_from = static_cast<double>(a - levels_.begin()) * step;
        f.audible_to = std::min(static_cast<double>(b - levels_.begin()) * step, static_cast<double>(frames_) / rate_);
    }

    void rhythm(Features& f) const {
        const double fps = low_rate_ / kHop;
        const std::size_t n = rise_.size(), reach = static_cast<std::size_t>(fps * 0.5);
        // Onset strength above its surroundings.
        std::vector<double> before(n + 1, 0.0);
        for (std::size_t i = 0; i < n; ++i) before[i + 1] = before[i] + rise_[i];
        std::vector<float> o(n);
        std::size_t onsets = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const std::size_t a = i > reach ? i - reach : 0, b = std::min(n, i + reach + 1);
            o[i] = std::max(0.0F, rise_[i] - static_cast<float>((before[b] - before[a]) / static_cast<double>(b - a)));
        }
        for (std::size_t i = 0; i < n; ++i) {
            if (o[i] < 0.12F) continue;
            const std::size_t a = i > 4 ? i - 4 : 0, b = std::min(n, i + 5);
            const auto top = std::max_element(o.begin() + static_cast<std::ptrdiff_t>(a), o.begin() + static_cast<std::ptrdiff_t>(b));
            if (static_cast<std::size_t>(top - o.begin()) == i) ++onsets;
        }
        const double seconds = static_cast<double>(frames_) / rate_;
        f.onset_rate = static_cast<float>(static_cast<double>(onsets) / std::max(seconds, 1.0));
        if (seconds < 4 || onsets < 6) return;

        // Beats repeat: autocorrelation of the smoothed strength.
        std::vector<float> s(n);
        double mean = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const auto at = [&](std::ptrdiff_t k) {
                const auto j = static_cast<std::ptrdiff_t>(i) + k;
                return j >= 0 && j < static_cast<std::ptrdiff_t>(n) ? o[static_cast<std::size_t>(j)] : 0.0F;
            };
            s[i] = (at(-2) + 2 * at(-1) + 3 * at(0) + 2 * at(1) + at(2)) / 9;
            mean += s[i];
        }
        mean /= static_cast<double>(n);
        for (float& v : s) v -= static_cast<float>(mean);
        const std::size_t lags = std::min(n / 2, static_cast<std::size_t>(fps * 60 / 45 * 4) + 4);
        std::vector<double> ac(lags);
        for (std::size_t lag = 0; lag < lags; ++lag) {
            float sum = 0;
            double all = 0;
            for (std::size_t i = 0; i + lag < n; ++i) {
                sum += s[i] * s[i + lag];
                if (i % 4096 == 4095) all += sum, sum = 0;
            }
            ac[lag] = (all + sum) / static_cast<double>(n - lag);
        }
        if (ac[0] <= 1e-9) return;
        const auto at = [&](double lag) {
            const auto i = static_cast<std::size_t>(lag);
            if (i + 1 >= lags) return 0.0;
            const double t = lag - static_cast<double>(i);
            return (ac[i] * (1 - t) + ac[i + 1] * t) / ac[0];
        };
        const auto comb = [&](double lag) {  // a beat also repeats after 2, 3 and 4 beats
            double sum = 0, weight = 0;
            for (int k = 1; k <= 4 && lag * k + 1 < static_cast<double>(lags); ++k) {
                sum += at(lag * k) / k;
                weight += 1.0 / k;
            }
            return weight > 0 ? sum / weight : 0.0;
        };
        // Half and double tempo fit nearly as well. People tap near 120, and if the half beats are as strong as the
        // beats, those half beats are the beat.
        double best = 0, bpm = 0;
        for (double t = 45; t <= 220; t *= 1.0025) {
            const double lag = fps * 60 / t, here = at(lag), away = std::log2(t / 120) / 0.8;
            if (here <= 0) continue;
            const double even = std::clamp((at(lag / 2) / here - 0.9) / 0.1, 0.0, 1.0);
            const double score = comb(lag) * std::exp(-0.5 * away * away) * (1 - 0.35 * even);
            if (score > best) best = score, bpm = t;
        }
        if (bpm == 0) return;
        // Four and then more beats apart, the same error in the lag is a smaller error in the tempo.
        double lag = fps * 60 / bpm;
        const double strength = std::max(at(lag), comb(lag));
        for (const int k : {1, 2, 4}) {
            const auto mid = static_cast<std::size_t>(std::lround(lag * k));
            if (mid + 4 >= lags || mid < 4) break;
            std::size_t top = mid;
            for (std::size_t i = mid - 2; i <= mid + 2; ++i)
                if (ac[i] > ac[top]) top = i;
            const double l = ac[top - 1], c = ac[top], r = ac[top + 1], bend = l - 2 * c + r;
            if (bend >= 0 || c < l || c < r) break;
            lag = (static_cast<double>(top) + 0.5 * (l - r) / bend) / k;
        }
        const double chance = 4 / std::sqrt(static_cast<double>(n) / 5);  // what noise of this length reaches
        if (strength < std::max(0.08, chance)) return;
        f.bpm = static_cast<float>(fps * 60 / lag);
        f.bpm_confidence = unit(strength / 0.6);
    }

    void key(Features& f) const {
        // How far this recording is tuned away from A = 440 Hz, in semitones.
        const double off = std::atan2(tune_im_, tune_re_) / (2 * kPi);
        std::array<double, 12> c{};
        double sum = 0, square = 0;
        for (std::size_t i = 0; i < 36; ++i) {
            const double pitch = static_cast<double>(i) / 3 - off;
            c[static_cast<std::size_t>(std::lround(pitch) + 12) % 12] += chroma_[i];
        }
        for (double v : c) sum += v, square += v * v;
        if (sum <= 0) return;
        const double spread = std::sqrt(std::max(0.0, square / 12 - sum * sum / 144)) / (sum / 12);
        if (spread < 0.12) return;  // all notes alike: noise or drums
        // Note frequencies in major and minor pieces, Albrecht and Shanahan 2013.
        static constexpr std::array<double, 12> major{.238, .006, .111, .006, .137, .094, .016, .214, .009, .080, .008, .081};
        static constexpr std::array<double, 12> minor{.220, .006, .104, .123, .019, .103, .012, .214, .062, .022, .061, .052};
        double best = -1, second = -1;
        int key = -1;
        for (int k = 0; k < 24; ++k) {
            const double r = correlation(c, k < 12 ? major : minor, k % 12);
            if (r > best) second = best, best = r, key = k;
            else second = std::max(second, r);
        }
        if (best < 0.5) return;
        f.key = key;
        f.key_confidence = unit((best - 0.4) / 0.6 * 0.6 + (best - second) / 0.15 * 0.4);
    }

    const std::size_t channels_;
    const int rate_;
    const Biquad shelf_, high_;
    std::vector<std::array<double, 4>> state_;
    std::array<std::array<double, 2>, 4> kz_{};  // the same for stereo, one filter state for both channels
    std::vector<double> weight_;
    const std::size_t tenth_, hundredth_, factor_;
    const double low_rate_;
    std::size_t frames_ = 0;
    double power_ = 0;
    float level_ = 0;
    std::vector<float> tenths_, levels_;

    std::vector<float> fir_, raw_, low_;
    std::size_t at_ = 0, key_at_ = 0;

    Fft fft_{kFrame}, key_fft_{kKeyFrame};
    const std::vector<float> window_ = Fft::hann(kFrame), key_window_ = Fft::hann(kKeyFrame);
    std::array<std::size_t, kBands> first_{};
    std::array<std::vector<float>, kBands> filter_;
    std::array<std::array<double, kBands>, kMfcc> dct_{};
    std::array<std::array<float, kBands>, 3> bands_{};
    std::vector<float> rise_;
    std::size_t seen_ = 0, loud_frames_ = 0, key_frames_ = 0;
    double centroid_ = 0;
    StripMaker strip_;
    std::array<double, kMfcc> mfcc_sum_{}, mfcc_square_{};

    std::vector<float> key_in_ = std::vector<float>(kKeyFrame), key_power_ = std::vector<float>(kKeyFrame / 2 + 1);
    std::array<double, 36> chroma_{};
    double tune_re_ = 0, tune_im_ = 0;
};

}  // namespace

std::optional<Features> analyse(const std::string& path, std::string* error, const std::atomic<bool>* cancel, std::string* strip) {
    if (error) error->clear();
    Decoder dec(path, 0, 0);
    if (!dec.ok() || dec.rate() <= 0 || dec.channels() <= 0) {
        if (error) *error = dec.error().empty() ? "unknown sound format" : dec.error();
        return std::nullopt;
    }
    constexpr std::size_t block = 16384;
    const auto channels = static_cast<std::size_t>(dec.channels());
    std::vector<float> x(block * channels);
    Analyser a(dec.channels(), dec.rate());
    bool any = false;
    for (std::size_t got = block; got == block;) {
        if (cancel && cancel->load(std::memory_order_relaxed)) return std::nullopt;
        got = dec.read(x.data(), block);
        any |= got > 0;
        a.push(x.data(), got);
    }
    if (!any) {
        if (error) *error = "there is no sound in this file";
        return std::nullopt;
    }
    const Features f = a.finish();  // first: it measures what is left
    if (strip) *strip = a.strip();
    return f;
}

Features analyse_samples(const float* samples, std::size_t frames, int channels, int rate, std::string* strip) {
    if (strip) strip->clear();
    if (!samples || frames == 0 || channels <= 0 || rate <= 0) return {};
    Analyser a(channels, rate);
    for (std::size_t at = 0; at < frames; at += 16384) a.push(samples + at * static_cast<std::size_t>(channels), std::min<std::size_t>(16384, frames - at));
    const Features f = a.finish();  // first: it measures what is left
    if (strip) *strip = a.strip();
    return f;
}

}  // namespace offbeat
