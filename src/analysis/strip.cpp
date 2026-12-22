#include "analysis/strip.h"

#include <algorithm>
#include <cmath>

#include "analysis/fft.h"
#include "decode/decode.h"

namespace offbeat {

void StripMaker::add(const float* power, std::size_t bins, double bin_hz) {
    float e[3] = {};
    for (std::size_t k = 1; k < bins; ++k) {
        const double f = static_cast<double>(k) * bin_hz;
        if (f > 11000) break;
        e[f < 250 ? 0 : f < 2500 ? 1 : 2] += power[k];
    }
    bands_.insert(bands_.end(), e, e + 3);
}

std::string StripMaker::finish() const {
    const std::size_t n = bands_.size() / 3;
    if (n == 0) return {};
    // Music has far more power low down than high up; these weights let an ordinary mix show all three colours.
    constexpr float weight[3] = {1, 2.5F, 6};
    std::vector<float> v(kSlices * 3);
    for (std::size_t s = 0; s < kSlices; ++s) {
        const std::size_t a = s * n / kSlices, b = std::max(a + 1, (s + 1) * n / kSlices);
        for (std::size_t c = 0; c < 3; ++c) {
            double sum = 0;
            for (std::size_t i = a; i < b; ++i) sum += bands_[3 * i + c];
            v[3 * s + c] = weight[c] * static_cast<float>(std::sqrt(sum / static_cast<double>(b - a)));
        }
    }
    // Scaled to a loud moment rather than the loudest, so that one peak does not darken the rest.
    std::vector<float> tops(kSlices);
    for (std::size_t s = 0; s < kSlices; ++s) tops[s] = std::max({v[3 * s], v[3 * s + 1], v[3 * s + 2]});
    std::nth_element(tops.begin(), tops.begin() + kSlices * 98 / 100, tops.end());
    const float top = tops[kSlices * 98 / 100];
    std::string out(kSlices * 3, '\0');
    if (top <= 1e-9F) return out;  // silence: black
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i] = static_cast<char>(std::lround(255 * std::pow(std::min(1.0F, v[i] / top), 0.7F)));
    return out;
}

std::string colour_strip(const std::string& path, const std::atomic<bool>* cancel) {
    constexpr int kRate = 22050;
    constexpr std::size_t kWindow = 1024;
    Decoder dec(path, kRate, 1);
    if (!dec.ok()) return {};
    const std::vector<float> window = Fft::hann(kWindow);
    Fft fft(kWindow);
    std::vector<float> x(kWindow), power(kWindow / 2 + 1);
    StripMaker strip;
    for (std::size_t got = kWindow; got == kWindow;) {
        if (cancel && cancel->load(std::memory_order_relaxed)) return {};
        got = dec.read(x.data(), kWindow);
        if (got == 0) break;
        std::fill(x.begin() + static_cast<std::ptrdiff_t>(got), x.end(), 0.0F);
        for (std::size_t i = 0; i < kWindow; ++i) x[i] *= window[i];
        fft.power(x.data(), power.data());
        strip.add(power.data(), power.size(), static_cast<double>(kRate) / kWindow);
    }
    return strip.finish();
}

}  // namespace offbeat
