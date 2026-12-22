// On synthesised sound, where the right answers are known.
#include "analysis/analysis.h"
#include "analysis/fft.h"
#include "analysis/fingerprint.h"
#include "analysis/strip.h"

#include <unistd.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <numbers>
#include <random>
#include <vector>

using namespace offbeat;

namespace {

constexpr double kPi = std::numbers::pi;
using Samples = std::vector<float>;

void check_sane(const Features& f, double seconds) {
    for (float v : f.timbre) assert(std::isfinite(v));
    for (float v : {f.loudness, f.peak, f.bpm, f.bpm_confidence, f.key_confidence, f.energy, f.brightness, f.onset_rate}) assert(std::isfinite(v));
    assert(f.loudness >= -70 && f.peak >= 0 && f.bpm >= 0 && f.brightness >= 0 && f.onset_rate >= 0);
    assert(f.bpm_confidence >= 0 && f.bpm_confidence <= 1 && f.key_confidence >= 0 && f.key_confidence <= 1 && f.energy >= 0 && f.energy <= 1);
    assert(f.key >= -1 && f.key < 24);
    assert(f.audible_from >= 0 && f.audible_from <= f.audible_to && f.audible_to <= seconds + 1e-9);
}

Features run(const Samples& x, int channels, int rate) {
    const std::size_t frames = x.size() / static_cast<std::size_t>(channels);
    const Features f = analyse_samples(x.data(), frames, channels, rate);
    check_sane(f, static_cast<double>(frames) / rate);
    return f;
}

Samples sine(double hz, double amp, double seconds, int channels, int rate) {
    Samples x;
    for (int i = 0; i < seconds * rate; ++i)
        x.insert(x.end(), static_cast<std::size_t>(channels), static_cast<float>(amp * std::sin(2 * kPi * hz * i / rate)));
    return x;
}

Samples silence(double seconds, int rate) { return Samples(static_cast<std::size_t>(seconds * rate), 0.0F); }

void add_note(Samples& x, double at, double length, double midi, double amp, int rate) {
    const double hz = 440 * std::pow(2, (midi - 69) / 12);
    const auto start = static_cast<std::size_t>(at * rate), n = static_cast<std::size_t>(length * rate);
    for (std::size_t i = 0; i < n && start + i < x.size(); ++i) {
        const double t = static_cast<double>(i) / rate, env = std::min(1.0, t * 100) * std::exp(-2 * t) * std::min(1.0, (length - t) * 50);
        double s = 0;
        for (int h = 1; h <= 5; ++h) s += std::sin(2 * kPi * hz * h * t) / (h * h);
        x[start + i] += static_cast<float>(amp * env * s);
    }
}

void loudness() {
    // BS.1770: a sine of 997 Hz at full scale in one channel reads -3.01 LKFS, in both channels 0.
    for (const int rate : {22050, 44100, 48000, 96000}) {
        assert(std::abs(run(sine(997, 1, 5, 1, rate), 1, rate).loudness) < 0.1);
        assert(std::abs(run(sine(997, 1, 5, 2, rate), 2, rate).loudness) < 0.1);
        assert(std::abs(run(sine(997, 0.1, 5, 2, rate), 2, rate).loudness + 20) < 0.1);
    }
    // The weighting: the high-pass takes off 1.1 dB at 100 Hz, the shelf adds 3.3 dB relative to 1 kHz at 10 kHz.
    assert(std::abs(run(sine(100, 1, 5, 2, 48000), 2, 48000).loudness + 1.8) < 0.3);
    assert(std::abs(run(sine(10000, 1, 5, 2, 48000), 2, 48000).loudness - 3.3) < 0.3);
    // The gate: long quiet and silent parts do not count.
    Samples x = sine(997, 0.5, 10, 1, 48000);
    const float alone = run(x, 1, 48000).loudness;
    const Samples soft = sine(997, 0.005, 20, 1, 48000), none = silence(20, 48000);
    x.insert(x.end(), soft.begin(), soft.end());
    x.insert(x.end(), none.begin(), none.end());
    assert(std::abs(run(x, 1, 48000).loudness - alone) < 0.15);
    assert(std::abs(run(x, 1, 48000).peak - 0.5) < 1e-3);
}

void tempo() {
    std::mt19937 rng(1);
    std::uniform_real_distribution<float> noise(-1, 1);
    for (const int rate : {44100, 48000})
        for (const double bpm : {60.0, 75.0, 92.5, 110.0, 120.0, 128.0, 140.0, 174.0}) {
            Samples x = silence(30, rate);
            for (double t = 0.1; t < 29.9; t += 60 / bpm)
                for (int i = 0; i < rate / 100; ++i) x[static_cast<std::size_t>(t * rate) + static_cast<std::size_t>(i)] = noise(rng) * 0.8F;
            const Features f = run(x, 1, rate);
            std::printf("clicks at %.1f: %.2f, confidence %.2f, %.2f onsets/s\n", bpm, f.bpm, f.bpm_confidence, f.onset_rate);
            assert(std::abs(f.bpm - bpm) < bpm * 0.01 && f.bpm_confidence > 0.6);
            assert(std::abs(f.onset_rate - bpm / 60) < 0.15);
        }
    // Kick, snare and eighth notes on the hat: the beat, not the hat and not the bar.
    for (const double bpm : {85.0, 100.0, 124.0, 150.0}) {
        Samples x = silence(30, 44100);
        const double beat = 60 / bpm;
        for (int k = 0; (k + 1) * beat / 2 < 29.5; ++k) {
            const auto at = static_cast<std::size_t>((0.05 + k * beat / 2) * 44100);
            for (std::size_t i = 0; i < 6000; ++i) {
                const double t = static_cast<double>(i) / 44100;
                x[at + i] += static_cast<float>(0.1 * noise(rng) * std::exp(-t * 120));
                if (k % 4 == 0) x[at + i] += static_cast<float>(0.7 * std::sin(2 * kPi * 60 * t) * std::exp(-t * 20));
                if (k % 4 == 2) x[at + i] += static_cast<float>(0.5 * noise(rng) * std::exp(-t * 30));
            }
        }
        const Features f = run(x, 1, 44100);
        std::printf("drums at %.0f: %.2f, confidence %.2f\n", bpm, f.bpm, f.bpm_confidence);
        assert(std::abs(f.bpm - bpm) < bpm * 0.01);
    }
    Samples hiss = silence(30, 44100);
    for (float& v : hiss) v = noise(rng) * 0.3F;
    const Features f = run(hiss, 1, 44100);
    assert(f.bpm == 0 && f.key == -1 && f.brightness > 3000);
    assert(run(sine(440, 0.5, 20, 1, 44100), 1, 44100).bpm == 0);
}

void keys() {
    int right = 0;
    for (int key = 0; key < 24; ++key) {
        const int root = 48 + key % 12;
        const bool minor = key >= 12;
        Samples x = silence(17, 44100);
        // I IV V I and i iv V i, the tune on top being the scale.
        const std::vector<std::vector<int>> chords = minor ? std::vector<std::vector<int>>{{0, 3, 7}, {5, 8, 12}, {7, 11, 14}, {0, 3, 7}}
                                                           : std::vector<std::vector<int>>{{0, 4, 7}, {5, 9, 12}, {7, 11, 14}, {0, 4, 7}};
        const double detune = key % 3 * 0.15 - 0.15;  // not every band tunes to 440
        for (int bar = 0; bar < 16; ++bar)
            for (int n : chords[static_cast<std::size_t>(bar % 4)]) add_note(x, bar, 1, root + n + detune, 0.2, 44100);
        const Features f = run(x, 1, 44100);
        if (f.key != key) std::printf("key %d read as %d, confidence %.2f\n", key, f.key, f.key_confidence);
        right += f.key == key;
    }
    std::printf("keys: %d of 24\n", right);
    assert(right == 24);
}

void edges() {
    for (const int channels : {1, 2, 6}) {
        const Samples none(static_cast<std::size_t>(44100 * 3 * channels), 0.0F);
        const Features f = run(none, channels, 44100);
        assert(f.loudness == -70 && f.peak == 0 && f.bpm == 0 && f.key == -1 && f.onset_rate == 0 && f.energy == 0 && f.audible_to == 0);
    }
    check_sane(analyse_samples(nullptr, 0, 2, 44100), 0);
    for (const std::size_t n : {1, 2, 10, 255, 1023, 1024, 1025, 5000, 17639, 17641, 44100}) {
        Samples x = sine(440, 0.5, 1.01, 1, 44100);
        x.resize(n);
        for (const int rate : {1, 100, 8000, 44100, 192000}) run(x, 1, rate);
        if (n >= 5000) assert(std::abs(run(x, 1, 44100).brightness - 440) < 250 && run(x, 1, 44100).loudness > -15);
    }
    // Broken float files.
    Samples odd = sine(440, 0.5, 2, 2, 44100);
    odd[100] = std::numeric_limits<float>::quiet_NaN();
    odd[2001] = std::numeric_limits<float>::infinity();
    odd[3000] = 1e30F;
    run(odd, 2, 44100);

    // Audible range, and the same answer in mono and stereo.
    Samples x = silence(1.5, 44100);
    const Samples tone = sine(440, 0.5, 3, 1, 44100), rest = silence(2, 44100);
    x.insert(x.end(), tone.begin(), tone.end());
    x.insert(x.end(), rest.begin(), rest.end());
    const Features mono = run(x, 1, 44100);
    assert(std::abs(mono.audible_from - 1.5) < 0.02 && std::abs(mono.audible_to - 4.5) < 0.02);
    Samples both;
    for (float v : x) both.push_back(v), both.push_back(v);
    const Features stereo = run(both, 2, 44100);
    assert(std::abs(stereo.loudness - mono.loudness) < 0.01 && std::abs(stereo.brightness - mono.brightness) < 1);
    assert(std::abs(stereo.timbre[1] - mono.timbre[1]) < 1e-3 && stereo.audible_to == mono.audible_to);

    // Bright and loud is more intense than dark and soft.
    assert(run(sine(4000, 0.9, 5, 2, 44100), 2, 44100).energy > run(sine(200, 0.05, 5, 2, 44100), 2, 44100).energy + 0.4F);
}

void files() {
    std::string dir = std::filesystem::temp_directory_path() / "offbeat_analysis_XXXXXX";
    assert(mkdtemp(dir.data()));
    const std::string path = dir + "/cut.wav";
    const Samples x = sine(997, 0.5, 2, 1, 44100);
    std::FILE* f = std::fopen(path.c_str(), "wb");
    const std::uint32_t claimed = 44100 * 60 * 4;  // a minute, of which two seconds are there
    const std::uint32_t riff = 36 + claimed, fmt[5] = {16, 0x00010003, 44100, 44100 * 4, 0x00200004};
    std::fwrite("RIFF", 1, 4, f), std::fwrite(&riff, 4, 1, f), std::fwrite("WAVEfmt ", 1, 8, f), std::fwrite(fmt, 4, 5, f);
    std::fwrite("data", 1, 4, f), std::fwrite(&claimed, 4, 1, f), std::fwrite(x.data(), 4, x.size(), f);
    std::fclose(f);
    std::string error = "old";
    const auto got = analyse(path, &error);
    assert(got && error.empty() && std::abs(got->audible_to - 2) < 0.02 && std::abs(got->loudness + 6.02) < 0.1);
    const std::atomic<bool> cancel{true};
    assert(!analyse(path, &error, &cancel) && error.empty());
    assert(!analyse(dir + "/missing.mp3", &error) && !error.empty());
    assert(!analyse(dir, nullptr));
    std::filesystem::remove_all(dir);
}

// Mean red, green and blue of a strip.
std::array<double, 3> colour_of(const std::string& strip) {
    assert(strip.size() == StripMaker::kSlices * 3);
    std::array<double, 3> c{};
    for (std::size_t i = 0; i < strip.size(); ++i) c[i % 3] += static_cast<unsigned char>(strip[i]) / double(StripMaker::kSlices);
    return c;
}

void strips() {
    std::string strip;
    analyse_samples(sine(80, 0.5, 6, 2, 44100).data(), 6 * 44100, 2, 44100, &strip);
    auto c = colour_of(strip);
    assert(c[0] > 240 && c[1] < 40 && c[2] < 40);  // a low tone is red
    analyse_samples(sine(800, 0.5, 6, 1, 48000).data(), 6 * 48000, 1, 48000, &strip);
    c = colour_of(strip);
    assert(c[1] > 240 && c[0] < 40 && c[2] < 40);  // a middle one green
    analyse_samples(sine(6000, 0.05, 6, 1, 44100).data(), 6 * 44100, 1, 44100, &strip);
    c = colour_of(strip);
    assert(c[2] > 240 && c[0] < 40 && c[1] < 40);  // a high one blue, however quiet: each song is scaled to itself

    // In time order: low, then high; a tone shorter than the slices still fills them.
    Samples x = sine(100, 0.5, 3, 1, 22050), high = sine(5000, 0.5, 3, 1, 22050);
    x.insert(x.end(), high.begin(), high.end());
    analyse_samples(x.data(), x.size(), 1, 22050, &strip);
    const auto at = [&](std::size_t slice, int c) { return static_cast<unsigned char>(strip[3 * slice + static_cast<std::size_t>(c)]); };
    // one scale for the whole song: the lows are weighted less, so the red half is the darker one
    assert(at(10, 0) > 50 && at(10, 1) < 10 && at(10, 2) < 10 && at(500, 2) > 240 && at(500, 0) < 10 && at(500, 1) < 10);
    analyse_samples(sine(100, 0.5, 0.1, 1, 22050).data(), 2205, 1, 22050, &strip);
    assert(colour_of(strip)[0] > 100);
    analyse_samples(silence(2, 22050).data(), 2 * 22050, 1, 22050, &strip);
    assert(strip == std::string(StripMaker::kSlices * 3, '\0'));
    analyse_samples(nullptr, 0, 1, 22050, &strip);
    assert(strip.empty());

    // From a file: the strip of its own, for songs analysed before strips, agrees with the one made on the way.
    std::string dir = std::filesystem::temp_directory_path() / "offbeat_strip_XXXXXX";
    assert(mkdtemp(dir.data()));
    const std::string path = dir + "/low.wav";
    const Samples y = sine(90, 0.5, 4, 1, 44100);
    std::FILE* f = std::fopen(path.c_str(), "wb");
    const std::uint32_t bytes = static_cast<std::uint32_t>(y.size() * 4), riff = 36 + bytes, fmt[5] = {16, 0x00010003, 44100, 44100 * 4, 0x00200004};
    std::fwrite("RIFF", 1, 4, f), std::fwrite(&riff, 4, 1, f), std::fwrite("WAVEfmt ", 1, 8, f), std::fwrite(fmt, 4, 5, f);
    std::fwrite("data", 1, 4, f), std::fwrite(&bytes, 4, 1, f), std::fwrite(y.data(), 4, y.size(), f);
    std::fclose(f);
    c = colour_of(colour_strip(path));
    assert(c[0] > 240 && c[1] < 40 && c[2] < 40);
    std::string made;
    assert(analyse(path, nullptr, nullptr, &made) && colour_of(made)[0] > 240);
    const std::atomic<bool> cancel{true};
    assert(colour_strip(path, &cancel).empty() && colour_strip(dir + "/missing.mp3").empty());
    std::filesystem::remove_all(dir);
}

// The spectrum's bands: in pitch order, none empty, none shared, within the FFT.
void bands() {
    for (const int count : {1, 24, 28, 32, 64}) {
        const auto edge = log_bands(count, 40, 16000, 48000.0 / 2048, 1025);
        assert(edge.size() == static_cast<std::size_t>(count) + 1);
        for (std::size_t b = 0; b + 1 < edge.size(); ++b) assert(edge[b] < edge[b + 1]);
        assert(edge[0] == 2 && edge.back() <= 1025);
        assert(std::abs(static_cast<double>(edge.back()) - 16000 / (48000.0 / 2048)) < 1);  // the top is where it should be
    }
    // 1 kHz falls in the band whose pitch range holds it
    const auto edge = log_bands(28, 40, 16000, 48000.0 / 2048, 1025);
    const std::size_t bin = std::lround(1000 / (48000.0 / 2048));
    int band = 0;
    while (edge[static_cast<std::size_t>(band) + 1] <= bin) ++band;
    assert(band == static_cast<int>(28 * std::log(1000.0 / 40) / std::log(400.0)));
    // more bands than bins: pushed down, still one bin each
    const auto tight = log_bands(10, 40, 16000, 1000, 12);
    for (std::size_t b = 0; b < 10; ++b) assert(tight[b] < tight[b + 1]);
    assert(tight.back() == 12);
}

// The butterflies as they were before they were rearranged to vectorise.
void textbook_power(std::size_t n, const float* in, float* out) {
    const std::size_t m = n / 2;
    std::vector<float> re(m), im(m), co(m), si(m);
    for (std::size_t i = 0; i < m; ++i) {
        const double a = -2 * kPi * static_cast<double>(i) / static_cast<double>(n);
        co[i] = static_cast<float>(std::cos(a));
        si[i] = static_cast<float>(std::sin(a));
    }
    for (std::size_t i = 1, j = 0; i < m; ++i) {
        std::size_t bit = m >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        re[j] = in[2 * i], im[j] = in[2 * i + 1];
    }
    re[0] = in[0], im[0] = in[1];
    for (std::size_t half = 1; half < m; half *= 2) {
        const std::size_t step = n / (2 * half);
        for (std::size_t k = 0; k < half; ++k) {
            const float c = co[k * step], s = si[k * step];
            for (std::size_t a = k; a < m; a += 2 * half) {
                const std::size_t b = a + half;
                const float r = re[b] * c - im[b] * s, i = re[b] * s + im[b] * c;
                re[b] = re[a] - r;
                im[b] = im[a] - i;
                re[a] += r;
                im[a] += i;
            }
        }
    }
    out[0] = (re[0] + im[0]) * (re[0] + im[0]);
    out[m] = (re[0] - im[0]) * (re[0] - im[0]);
    for (std::size_t k = 1; k < m; ++k) {
        const std::size_t j = m - k;
        const float er = (re[k] + re[j]) / 2, ei = (im[k] - im[j]) / 2;
        const float dr = (im[k] + im[j]) / 2, di = (re[j] - re[k]) / 2;
        const float r = er + dr * co[k] - di * si[k], i = ei + dr * si[k] + di * co[k];
        out[k] = r * r + i * i;
    }
}

void vectorised() {
    // The vectorised FFT gives the same bits as the scalar one, so fingerprints and features do not change.
    std::mt19937 rng(5);
    std::normal_distribution<float> noise;
    for (std::size_t n = 4; n <= 8192; n *= 2) {
        Fft fft(n);
        for (int round = 0; round < 3; ++round) {
            std::vector<float> in(n), want(n / 2 + 1), got(n / 2 + 1);
            for (float& v : in) v = noise(rng);
            textbook_power(n, in.data(), want.data());
            fft.power(in.data(), got.data());
            assert(std::memcmp(want.data(), got.data(), want.size() * sizeof(float)) == 0);
        }
    }
    // Stereo filters both channels at once. A third, silent channel takes the one-at-a-time way and adds nothing.
    Samples two, three;
    for (int i = 0; i < 5 * 44100; ++i) {
        const float l = static_cast<float>(0.3 * std::sin(i * 0.05)) + noise(rng) * 0.1F, r = noise(rng) * 0.2F;
        two.insert(two.end(), {l, r});
        three.insert(three.end(), {l, r, 0});
    }
    const Features a = run(two, 2, 44100), b = run(three, 3, 44100);
    assert((a.loudness == b.loudness && a.peak == b.peak && a.audible_from == b.audible_from && a.audible_to == b.audible_to));

    // And the fingerprint of a known file has not changed.
    std::string dir = std::filesystem::temp_directory_path() / "offbeat_fingerprint_XXXXXX";
    assert(mkdtemp(dir.data()));
    const std::string path = dir + "/noise.wav";
    Samples x(30 * 22050);
    for (std::size_t i = 0; i < x.size(); ++i) x[i] = static_cast<float>(0.3 * std::sin(static_cast<double>(i) * (0.02 + 0.01 * static_cast<double>(i / 22050)))) + noise(rng) * 0.1F;
    std::FILE* f = std::fopen(path.c_str(), "wb");
    const auto bytes = static_cast<std::uint32_t>(x.size() * 4), riff = 36 + bytes;
    const std::uint32_t fmt[5] = {16, 0x00010003, 22050, 22050 * 4, 0x00200004};
    std::fwrite("RIFF", 1, 4, f), std::fwrite(&riff, 4, 1, f), std::fwrite("WAVEfmt ", 1, 8, f), std::fwrite(fmt, 4, 5, f);
    std::fwrite("data", 1, 4, f), std::fwrite(&bytes, 4, 1, f), std::fwrite(x.data(), 4, x.size(), f);
    std::fclose(f);
    std::uint64_t hash = 14695981039346656037ULL;
    for (const std::uint32_t v : fingerprint(path)) hash = (hash ^ v) * 1099511628211ULL;
    assert(hash == 0xf3c700877c3cde60ULL);  // from the build before the FFT was vectorised
    std::filesystem::remove_all(dir);
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);  // keep the numbers when an assert fails
    loudness();
    tempo();
    keys();
    edges();
    files();
    vectorised();
    strips();
    bands();
    std::puts("analysis: ok");
}
