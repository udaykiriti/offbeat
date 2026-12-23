// Times the numeric hot paths on made-up audio: `cmake --build build-rel --target bench && build-rel/bench [dir]`.
// Prints the median of several runs of each, in milliseconds. Not built by default.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

#include "analysis/analysis.h"
#include "analysis/fft.h"
#include "analysis/fingerprint.h"
#include "decode/decode.h"
#include "player/eq.h"
#include "player/limiter.h"
#include "player/source.h"

using namespace offbeat;

namespace {

template <class F>
double median_ms(int runs, F&& f) {
    std::vector<double> t;
    for (int i = 0; i < runs; ++i) {
        const auto a = std::chrono::steady_clock::now();
        f();
        t.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count());
    }
    std::sort(t.begin(), t.end());
    return t[t.size() / 2];
}

// The same as a build from before there was a choice.
template <class F>
double without_avx2(F& fft, const float* in, float* out, int runs) {
    if constexpr (requires { fft.power(in, out, false); })
        return median_ms(runs, [&] {
            for (int i = 0; i < 1000; ++i) fft.power(in, out, false);
        });
    return -1;
}

// Chords over noise, stereo.
std::vector<float> music(double seconds, int rate) {
    std::mt19937 rng(7);
    std::normal_distribution<float> noise(0, 0.05F);
    std::vector<float> x(static_cast<std::size_t>(seconds * rate) * 2);
    for (std::size_t i = 0; i < x.size() / 2; ++i) {
        const double t = static_cast<double>(i) / rate, root = 220 * std::pow(2, static_cast<int>(t / 2) % 5 / 12.0);
        const float s = static_cast<float>(0.2 * std::sin(2 * M_PI * root * t) + 0.15 * std::sin(2 * M_PI * root * 1.25 * t) + 0.1 * std::sin(2 * M_PI * root * 1.5 * t));
        x[2 * i] = s + noise(rng);
        x[2 * i + 1] = s + noise(rng);
    }
    return x;
}

void write_wav(const std::string& path, const std::vector<float>& x, int rate) {
    const auto le = [](std::uint32_t v, int n) {
        std::string s;
        for (int i = 0; i < n; ++i) s += static_cast<char>(v >> (8 * i));
        return s;
    };
    std::string data;
    for (float v : x) data += le(static_cast<std::uint32_t>(static_cast<std::int16_t>(std::clamp(v, -1.0F, 1.0F) * 32000)), 2);
    const std::string body = "WAVEfmt " + le(16, 4) + le(1, 2) + le(2, 2) + le(static_cast<std::uint32_t>(rate), 4) +
                             le(static_cast<std::uint32_t>(rate * 4), 4) + le(4, 2) + le(16, 2) + "data" + le(static_cast<std::uint32_t>(data.size()), 4) + data;
    std::ofstream(path, std::ios::binary) << "RIFF" << le(static_cast<std::uint32_t>(body.size()), 4) << body;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string dir = argc > 1 ? argv[1] : std::filesystem::temp_directory_path().string();
    constexpr int kRate = 44100;
    const int kRuns = argc > 2 ? std::atoi(argv[2]) : 7;
    const auto song = music(180, kRate);
    const std::string wav = dir + "/offbeat-bench.wav";
    write_wav(wav, song, kRate);

    std::printf("3 minutes of 44.1 kHz stereo, median of %d runs, ms\n", kRuns);
    std::size_t sink = 0;
    std::printf("fingerprint (decode + resample + FFT)  %8.2f\n", median_ms(kRuns, [&] { sink += fingerprint(wav).size(); }));
    std::printf("  of which decoding to 11 kHz mono     %8.2f\n", median_ms(kRuns, [&] {
                    Decoder dec(wav, 11025, 1);
                    std::vector<float> x(4096);
                    while (dec.read(x.data(), x.size()) == x.size()) {
                    }
                    sink += static_cast<std::size_t>(x[0]);
                }));
    for (const std::size_t n : {1024, 4096, 8192}) {
        Fft fft(n);
        std::vector<float> in(song.begin(), song.begin() + static_cast<std::ptrdiff_t>(n)), out(n / 2 + 1);
        std::printf("  FFT %4zu, x1000                      %8.2f\n", n, median_ms(kRuns, [&] {
                        for (int i = 0; i < 1000; ++i) fft.power(in.data(), out.data());
                    }));
        if (const double ms = without_avx2(fft, in.data(), out.data(), kRuns); ms >= 0)
            std::printf("  FFT %4zu, x1000, without AVX2        %8.2f\n", n, ms);
        sink += static_cast<std::size_t>(out[5]);
    }
    std::printf("analyse_samples                        %8.2f\n",
                median_ms(kRuns, [&] { sink += static_cast<std::size_t>(analyse_samples(song.data(), song.size() / 2, 2, kRate).bpm); }));
    {
        std::vector<float> mono(song.size() / 4);
        for (std::size_t i = 0; i < mono.size(); ++i) mono[i] = song[4 * i];
        std::printf("analyse_samples, mono 22.05 kHz        %8.2f\n",
                    median_ms(kRuns, [&] { sink += static_cast<std::size_t>(analyse_samples(mono.data(), mono.size(), 1, 22050).bpm); }));
    }
    std::printf("analyse (decode + all)                 %8.2f\n", median_ms(kRuns, [&] { sink += analyse(wav).has_value(); }));

    // A library of fingerprints: unrelated songs plus some shifted, noisy copies.
    {
        const auto base = fingerprint(wav);
        std::mt19937 rng(3);
        std::vector<std::vector<std::uint32_t>> all;
        for (int s = 0; s < 2000; ++s) {
            std::vector<std::uint32_t> f(base.size());
            for (auto& v : f) v = rng();
            all.push_back(f);
            if (s % 50 == 0) {  // a copy: shifted by a few values, 10 % of bits flipped
                std::vector<std::uint32_t> c(f.begin() + 3, f.end());
                for (auto& v : c)
                    for (int b = 0; b < 32; ++b)
                        if (rng() % 10 == 0) v ^= 1U << b;
                all.push_back(c);
            }
        }
        std::size_t pairs = 0;
        const double ms = median_ms(kRuns, [&] { pairs = same_recordings(all).size(); });
        std::printf("same_recordings, %zu songs              %8.2f  (%zu pairs)\n", all.size(), ms, pairs);
        std::printf("compare, copy pair, x100               %8.2f\n", median_ms(kRuns, [&] {
                        for (int i = 0; i < 100; ++i) sink += static_cast<std::size_t>(compare(all[0], all[1]).seconds);
                    }));
    }

    {
        Equaliser eq(48000);
        eq.set({6, 3, 0, -2, -4, 0, 2, 4, 6, 3});
        std::vector<float> x(song.begin(), song.begin() + 48000 * 2 * 10);
        std::printf("EQ, 10 s at 48 kHz                     %8.2f\n", median_ms(kRuns, [&] {
                        for (std::size_t i = 0; i < x.size(); i += 2) eq.run(x[i], x[i + 1]);
                    }));
        sink += static_cast<std::size_t>(x[100] * 1000);
    }
    for (const bool on : {false, true}) {
        Limiter lim(48000);
        std::vector<float> x(song.begin(), song.begin() + 48000 * 2 * 10);
        for (float& v : x) v *= 4;
        std::printf("limiter, 10 s at 48 kHz, %s          %8.2f\n", on ? "engaged" : "idle   ", median_ms(kRuns, [&] {
                        for (std::size_t i = 0; i < x.size(); i += 2) lim.run(x[i], x[i + 1], on);
                    }));
        sink += static_cast<std::size_t>(x[100] * 1000);
    }
    std::printf("Source 44.1 -> 48 kHz (decode + resample) %5.2f\n", median_ms(kRuns, [&] {
                    Source s(wav, 48000);
                    std::vector<float> out(4096 * 2);
                    while (s.read(out.data(), 4096) == 4096) {
                    }
                    sink += static_cast<std::size_t>(out[0]);
                }));
    {
        const std::string hi = dir + "/offbeat-bench-96.wav";
        write_wav(hi, music(60, 96000), 96000);
        std::printf("Source 96 -> 48 kHz, 1 minute           %8.2f\n", median_ms(kRuns, [&] {
                        Source s(hi, 48000);
                        std::vector<float> out(4096 * 2);
                        while (s.read(out.data(), 4096) == 4096) {
                        }
                        sink += static_cast<std::size_t>(out[0]);
                    }));
        std::filesystem::remove(hi);
    }
    {  // equal before and after a change that must not alter results
        const Features f = analyse_samples(song.data(), song.size() / 2, 2, kRate);
        std::uint64_t h = 14695981039346656037ULL;
        const auto mix = [&](const void* p, std::size_t n) {
            for (std::size_t i = 0; i < n; ++i) h = (h ^ static_cast<const unsigned char*>(p)[i]) * 1099511628211ULL;
        };
        for (const float v : {f.loudness, f.peak, f.bpm, f.bpm_confidence, f.key_confidence, f.energy, f.brightness, f.onset_rate}) mix(&v, sizeof v);
        mix(&f.key, sizeof f.key);
        mix(f.timbre.data(), sizeof f.timbre);
        mix(&f.audible_from, sizeof(double));
        mix(&f.audible_to, sizeof(double));
        const auto print = fingerprint(wav);
        mix(print.data(), print.size() * 4);
        std::printf("features and fingerprint hash %016llx\n", static_cast<unsigned long long>(h));
    }
    std::filesystem::remove(wav);
    std::printf("(%zu)\n", sink % 10);
}
