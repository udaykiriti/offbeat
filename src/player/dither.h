// Triangular dither and rounding for a card that takes 16-bit integers, put in front of miniaudio's conversion. That
// conversion cuts towards zero, so a quiet passage would come out with a buzz of odd harmonics, and miniaudio's own
// dither does not undo that (see dither() in tests/player_test.cpp). Audio callback only.
#pragma once
#include <cstddef>
#include <cstdint>

namespace offbeat {

class Dither {
public:
    void run(float* x, std::size_t n) {
        constexpr float lsb = 1.0F / 32767;  // miniaudio's step from f32 to s16
        for (std::size_t i = 0; i < n; ++i) {
            const float v = x[i] + (next() - next()) * lsb;  // two uniform steps: triangular, +-1 step
            x[i] = v + (v < 0 ? -0.5F : 0.5F) * lsb;         // what is then cut towards zero comes out rounded
        }
    }

private:
    float next() {  // 0..1
        s_ ^= s_ << 13, s_ ^= s_ >> 17, s_ ^= s_ << 5;
        return static_cast<float>(s_ >> 8) * (1.0F / 16777216);
    }
    std::uint32_t s_ = 2463534242U;
};

}  // namespace offbeat
