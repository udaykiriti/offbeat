// A song's colours over time, for the seek bar: how loud its lows, mids and highs are, as red, green and blue.
// The format is docs/protocol-sync.md's: kSlices slices from the start to the end, 3 bytes each (R, G, B, 0..255),
// scaled for this song alone, so that its loudest part is bright whatever the song's loudness.
#pragma once
#include <atomic>
#include <cstddef>
#include <string>
#include <vector>

namespace offbeat {

class StripMaker {
public:
    static constexpr std::size_t kSlices = 512;
    // One power spectrum (Fft::power) of the song, in time order; bin_hz apart.
    void add(const float* power, std::size_t bins, double bin_hz);
    std::string finish() const;  // kSlices * 3 bytes; empty if nothing was added

private:
    std::vector<float> bands_;  // low, mid, high of each spectrum
};

// Only the strip, for songs analysed before strips existed: a decode at a low rate and one FFT per 46 ms.
// Empty if the file cannot be read or `cancel` became true.
std::string colour_strip(const std::string& path, const std::atomic<bool>* cancel = nullptr);

}  // namespace offbeat
