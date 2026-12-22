// Power spectrum of a real signal. The size must be a power of two, at least 4. One object per thread.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <utility>
#include <vector>

namespace offbeat {

class Fft {
public:
    explicit Fft(std::size_t n) : n_(n), m_(n / 2), re_(m_), im_(m_), rev_(m_), cos_(m_), sin_(m_), stage_cos_(m_), stage_sin_(m_) {
        for (std::size_t i = 1, j = 0; i < m_; ++i) {
            std::size_t bit = m_ >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            rev_[i] = j;
        }
        for (std::size_t i = 0; i < m_; ++i) {
            const double a = -2 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(n);
            cos_[i] = static_cast<float>(std::cos(a));
            sin_[i] = static_cast<float>(std::sin(a));
        }
        // The twiddles of the stage with butterflies `half` apart, side by side at [half, 2 * half).
        for (std::size_t half = 1; half < m_; half *= 2)
            for (std::size_t k = 0; k < half; ++k) {
                stage_cos_[half + k] = cos_[k * (n_ / (2 * half))];
                stage_sin_[half + k] = sin_[k * (n_ / (2 * half))];
            }
    }

    std::size_t size() const { return n_; }

    // in: n samples, out: n/2 + 1 squared magnitudes
    void power(const float* in, float* out) {
        // The n real samples go through one complex transform of half the size.
        for (std::size_t i = 0; i < m_; ++i) {
            re_[rev_[i]] = in[2 * i];
            im_[rev_[i]] = in[2 * i + 1];
        }
        // Butterfly by butterfly the same sums as the textbook loop, so the result does not change with the vector
        // width; the inner loop runs over neighbouring values so that it vectorises. The first stages have too few
        // neighbours, so there the compiler knows how many and vectorises across blocks instead.
        for (std::size_t half = 1; half < m_; half *= 2) {
            if (half == 1) stage<1>(half);
            else if (half == 2) stage<2>(half);
            else if (half == 4) stage<4>(half);
            else stage<0>(half);
        }
        out[0] = (re_[0] + im_[0]) * (re_[0] + im_[0]);
        out[m_] = (re_[0] - im_[0]) * (re_[0] - im_[0]);
        for (std::size_t k = 1; k < m_; ++k) {
            const std::size_t j = m_ - k;
            const float er = (re_[k] + re_[j]) / 2, ei = (im_[k] - im_[j]) / 2;
            const float dr = (im_[k] + im_[j]) / 2, di = (re_[j] - re_[k]) / 2;
            const float r = er + dr * cos_[k] - di * sin_[k], i = ei + dr * sin_[k] + di * cos_[k];
            out[k] = r * r + i * i;
        }
    }

    // Scaled so that a sine of amplitude 1 on a bin gives a power of 1.
    static std::vector<float> hann(std::size_t n) {
        std::vector<float> w(n);
        for (std::size_t i = 0; i < n; ++i)
            w[i] = static_cast<float>((1 - std::cos(2 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(n))) * 2 / static_cast<double>(n));
        return w;
    }

private:
    template <std::size_t H>
    void stage(std::size_t half_) {
        const std::size_t half = H ? H : half_;
        const float* __restrict c = &stage_cos_[half];
        const float* __restrict s = &stage_sin_[half];
        float* __restrict re = re_.data();
        float* __restrict im = im_.data();
        for (std::size_t a = 0; a < m_; a += 2 * half)
#pragma GCC ivdep
            for (std::size_t k = a; k < a + half; ++k) {
                const float cc = c[k - a], ss = s[k - a];
                const float r = re[k + half] * cc - im[k + half] * ss, i = re[k + half] * ss + im[k + half] * cc;
                re[k + half] = re[k] - r;
                im[k + half] = im[k] - i;
                re[k] += r;
                im[k] += i;
            }
    }

    std::size_t n_, m_;
    std::vector<float> re_, im_;
    std::vector<std::size_t> rev_;
    std::vector<float> cos_, sin_, stage_cos_, stage_sin_;
};

// `count` bands spaced evenly in pitch from lo to hi Hz, as bins of an FFT whose bins are bin_hz apart: band b is
// [edge[b], edge[b + 1]). Each band has at least one bin of its own, so the low bands, narrower than a bin, do not
// repeat each other; the edges never pass `bins`, which must be more than count.
inline std::vector<std::size_t> log_bands(int count, double lo, double hi, double bin_hz, std::size_t bins) {
    std::vector<std::size_t> edge(static_cast<std::size_t>(std::max(count, 0)) + 1);
    for (std::size_t b = 0; b < edge.size(); ++b) {
        const double f = lo * std::pow(hi / lo, static_cast<double>(b) / count) / bin_hz;
        edge[b] = static_cast<std::size_t>(std::lround(f));
        if (b > 0) edge[b] = std::max(edge[b], edge[b - 1] + 1);
    }
    for (std::size_t b = edge.size(); b-- > 0;)  // too many for the room at the top: push them down
        edge[b] = std::min(edge[b], b + 1 < edge.size() ? edge[b + 1] - 1 : bins);
    return edge;
}

}  // namespace offbeat
