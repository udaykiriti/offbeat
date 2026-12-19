// Power spectrum of a real signal. The size must be a power of two, at least 4. One object per thread.
#pragma once
#include <cmath>
#include <cstddef>
#include <numbers>
#include <utility>
#include <vector>

namespace offbeat {

class Fft {
public:
    explicit Fft(std::size_t n) : n_(n), m_(n / 2), re_(m_), im_(m_), rev_(m_), cos_(m_), sin_(m_) {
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
    }

    std::size_t size() const { return n_; }

    // in: n samples, out: n/2 + 1 squared magnitudes
    void power(const float* in, float* out) {
        // The n real samples go through one complex transform of half the size.
        for (std::size_t i = 0; i < m_; ++i) {
            re_[rev_[i]] = in[2 * i];
            im_[rev_[i]] = in[2 * i + 1];
        }
        for (std::size_t half = 1; half < m_; half *= 2) {
            const std::size_t step = n_ / (2 * half);
            for (std::size_t k = 0; k < half; ++k) {
                const float c = cos_[k * step], s = sin_[k * step];
                for (std::size_t a = k; a < m_; a += 2 * half) {
                    const std::size_t b = a + half;
                    const float r = re_[b] * c - im_[b] * s, i = re_[b] * s + im_[b] * c;
                    re_[b] = re_[a] - r;
                    im_[b] = im_[a] - i;
                    re_[a] += r;
                    im_[a] += i;
                }
            }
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
    std::size_t n_, m_;
    std::vector<float> re_, im_;
    std::vector<std::size_t> rev_;
    std::vector<float> cos_, sin_;
};

}  // namespace offbeat
