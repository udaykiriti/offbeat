// All through Output::none and render(): no sound card is opened.
#include "player/player.h"

#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <numbers>
#include <random>
#include <thread>
#include <tuple>

#include "analysis/fft.h"
#include "decode/decode.h"
#include "miniaudio.h"
#include "player/dither.h"
#include "player/limiter.h"
#include "player/source.h"
#include "player/tap.h"

using namespace offbeat;

namespace {

constexpr int kRate = Player::kRate;
std::filesystem::path dir;

using Wave = std::function<std::pair<float, float>(int)>;  // left and right of frame i

// `promised`: frames the header claims, when the file is to look cut off.
std::string wav(const char* name, int frames, const Wave& wave, int rate = kRate, int promised = 0) {
    const std::string path = dir / name;
    std::FILE* f = std::fopen(path.c_str(), "wb");
    assert(f);
    const auto u4 = [&](std::uint32_t v) { std::fwrite(&v, 4, 1, f); };
    const auto u2 = [&](std::uint16_t v) { std::fwrite(&v, 2, 1, f); };
    const auto bytes = static_cast<std::uint32_t>((promised ? promised : frames) * 8);
    std::fwrite("RIFF", 1, 4, f);
    u4(36 + bytes);
    std::fwrite("WAVEfmt ", 1, 8, f);
    u4(16), u2(3), u2(2), u4(static_cast<std::uint32_t>(rate)), u4(static_cast<std::uint32_t>(rate * 8)), u2(8), u2(32);
    std::fwrite("data", 1, 4, f);
    u4(bytes);
    for (int i = 0; i < frames; ++i) {
        const auto [l, r] = wave(i);
        const float x[2] = {l, r};
        std::fwrite(x, 4, 2, f);
    }
    std::fclose(f);
    return path;
}

// Silent MPEG-1 layer III frames behind a Xing header that claims many more of them.
std::string mp3(const char* name, int frames, std::uint32_t promised) {
    const std::string path = dir / name;
    std::FILE* f = std::fopen(path.c_str(), "wb");
    assert(f);
    unsigned char frame[417] = {0xFF, 0xFB, 0x90, 0x00};
    unsigned char head[417] = {0xFF, 0xFB, 0x90, 0x00};
    const unsigned char xing[12] = {'X', 'i', 'n', 'g', 0, 0, 0, 1, static_cast<unsigned char>(promised >> 24),
                                    static_cast<unsigned char>(promised >> 16), static_cast<unsigned char>(promised >> 8),
                                    static_cast<unsigned char>(promised)};
    std::memcpy(head + 36, xing, sizeof xing);
    std::fwrite(head, 1, sizeof head, f);
    for (int i = 0; i < frames; ++i) std::fwrite(frame, 1, sizeof frame, f);
    std::fclose(f);
    return path;
}

Wave sine(double hz, double amp, int rate = kRate, int offset = 0) {
    return [=](int i) {
        const auto v = static_cast<float>(amp * std::sin(2 * std::numbers::pi * hz * (i + offset) / rate));
        return std::pair{v, v};
    };
}
Wave flat(float l, float r) {
    return [=](int) { return std::pair{l, r}; };
}

std::vector<float> pull(Player& p, double seconds) {
    const auto n = static_cast<std::size_t>(std::lround(seconds * kRate));
    std::vector<float> x(2 * n);
    p.render(x.data(), n);
    for (float v : x) assert(std::isfinite(v) && std::abs(v) <= 1);
    return x;
}

// The first `seconds` that come out of a player that has been silent until now, without the limiter's look-ahead.
std::vector<float> heard(Player& p, double seconds) {
    const auto late = static_cast<std::ptrdiff_t>(p.latency());
    auto x = pull(p, seconds + static_cast<double>(late) / kRate);
    assert(std::all_of(x.begin(), x.begin() + 2 * late, [](float v) { return v == 0; }));
    x.erase(x.begin(), x.begin() + 2 * late);
    return x;
}

std::string log(Player& p) {  // "s1 f1 s2 ..."
    std::string s;
    for (const auto& e : p.poll()) {
        if (!s.empty()) s += ' ';
        s += "sfxd"[e.kind] + std::to_string(e.token);
        if (e.kind == PlayerEvent::failed) assert(!e.message.empty());
    }
    return s;
}

float biggest_step(const std::vector<float>& x, float before = 0) {
    float top = std::abs(x[0] - before);
    for (std::size_t i = 2; i < x.size(); ++i) top = std::max(top, std::abs(x[i] - x[i - 2]));
    return top;
}

bool near(double a, double b, double tolerance) { return std::abs(a - b) <= tolerance; }

// Least squares fit of c + a sin + b cos at hz over x[from, to) of one channel; the amplitude and what is left over,
// as root mean squares.
struct Fit {
    double amp = 0, rest = 0;
};
Fit fit(const std::vector<float>& x, double hz, std::size_t from, std::size_t to) {
    double m[3][4] = {};
    const double w = 2 * std::numbers::pi * hz / kRate;
    for (std::size_t i = from; i < to; ++i) {
        const double f[3] = {1, std::sin(w * static_cast<double>(i)), std::cos(w * static_cast<double>(i))}, y = x[2 * i];
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 3; ++c) m[r][c] += f[r] * f[c];
            m[r][3] += f[r] * y;
        }
    }
    for (int k = 0; k < 3; ++k)  // Gauss-Jordan; the matrix is positive definite
        for (int r = 0; r < 3; ++r)
            if (r != k) {
                const double q = m[r][k] / m[k][k];
                for (int c = 0; c < 4; ++c) m[r][c] -= q * m[k][c];
            }
    const double c0 = m[0][3] / m[0][0], a = m[1][3] / m[1][1], b = m[2][3] / m[2][2];
    double rest = 0;
    for (std::size_t i = from; i < to; ++i) {
        const double e = x[2 * i] - (c0 + a * std::sin(w * static_cast<double>(i)) + b * std::cos(w * static_cast<double>(i)));
        rest += e * e;
    }
    return {std::hypot(a, b) / std::numbers::sqrt2, std::sqrt(rest / static_cast<double>(to - from))};
}

double db(double v) { return 20 * std::log10(std::max(v, 1e-12)); }

// A tone at `rate` through Source, 48 kHz out, measured away from both ends.
Fit through(int rate, double hz, double amp) {
    const auto path = wav("rs.wav", rate, sine(hz, amp, rate), rate);
    Source s(path, kRate);
    std::vector<float> x(2 * kRate);
    assert(s.read(x.data(), kRate) == static_cast<std::size_t>(kRate));
    // Above the output's Nyquist frequency the tone itself must be gone, so all of it counts as left over.
    return fit(x, hz < kRate / 2 ? hz : 1000, kRate / 4, 3 * kRate / 4);
}

// The resampler, in numbers: flat to 20 kHz, nothing folded back or mirrored into what is heard, a clean tone.
void resampler() {
    for (const int rate : {44100, 96000}) {
        double lo = 1e9, hi = -1e9;
        for (const double hz : {20.0, 100.0, 1000.0, 5000.0, 10000.0, 15000.0, 18000.0, 19000.0, 20000.0}) {
            const double g = db(through(rate, hz, 0.5).amp / (0.5 / std::numbers::sqrt2));
            lo = std::min(lo, g), hi = std::max(hi, g);
        }
        // Tones above 20 kHz: what comes out apart from the tone is an image or an alias.
        double worst = -1e9;
        const std::vector<double> high = rate == 44100 ? std::vector<double>{20500, 21000, 21500, 22000}
                                                       : std::vector<double>{24500, 26000, 30000, 40000, 47000};
        for (const double hz : high) worst = std::max(worst, db(through(rate, hz, 0.5).rest / (0.5 / std::numbers::sqrt2)));
        const double amp = std::pow(10, -1 / 20.0);
        const Fit t = through(rate, 1000, amp);
        const double thdn = db(t.rest / t.amp);
        std::printf("resampler %d -> 48000: passband %.4f .. %.4f dB to 20 kHz, images and aliases %.1f dB, THD+N %.1f dB\n", rate,
                    lo, hi, worst, thdn);
        assert((lo > -0.01 && hi < 0.01 && worst < -110 && thdn < -120));  // before: -6.6 and -12.7 dB of images, -102 dB THD+N
    }
}

// The largest value between the samples of the left channel too, by 8 times oversampling with a long windowed sinc.
double true_peak(const std::vector<float>& x) {
    constexpr int kHalf = 48, kOver = 8;
    const auto n = static_cast<int>(x.size() / 2);
    double top = 0;
    for (int i = kHalf; i < n - kHalf; ++i)
        for (int k = 0; k < kOver; ++k) {
            double v = 0;
            for (int j = -kHalf + 1; j <= kHalf; ++j) {
                const double t = j - static_cast<double>(k) / kOver, a = std::numbers::pi * t;
                const double w = 0.5 + 0.5 * std::cos(std::numbers::pi * t / kHalf);
                v += x[static_cast<std::size_t>(2 * (i + j))] * (std::abs(a) < 1e-9 ? 1 : std::sin(a) / a) * w;
            }
            top = std::max(top, std::abs(v));
        }
    return top;
}

// A full scale tone turned up by 6 dB: the limiter holds it under its ceiling, between the samples too, from the
// first sample on, and distorts it far less than cutting the peaks off did (THD+N -62 dB, peaks at 0 dBFS).
void limiter() {
    const double ceiling = db(Limiter::kCeiling);
    for (const double hz : {1000.0, 9000.0}) {
        const auto tone = wav("full.wav", 3 * kRate, sine(hz, 1, kRate, 3));  // off the sample points a little
        Player p(Player::Output::none);
        p.play({1, tone, 2});
        const auto x = pull(p, 2);
        double peak = 0;
        for (float v : x) peak = std::max(peak, static_cast<double>(std::abs(v)));
        const Fit f = fit(x, hz, kRate / 2, 2 * kRate - 1000);
        const double thd = db(f.rest / f.amp), top = db(true_peak(x));
        std::printf("limiter, +6 dB full scale %.0f Hz: peak %.2f dBFS, true peak %.3f dBTP, THD+N %.1f dB\n", hz, db(peak), top, thd);
        assert((db(peak) <= ceiling && top <= ceiling && thd < -100));
    }
    // Not turned up and the equaliser off: it lets everything by as it is, full scale too.
    const auto tone = wav("full.wav", kRate, sine(9000, 1, kRate, 3));
    Player p(Player::Output::none);
    p.play({1, tone});
    const auto x = heard(p, 0.5);
    for (int i = 0; i < kRate / 2; ++i) assert(x[static_cast<std::size_t>(2 * i)] == sine(9000, 1, kRate, 3)(i).first);
}

// A card that takes 16-bit integers: miniaudio's conversion cuts towards zero, which turns a quiet tone into a buzz of
// harmonics. Its own triangular dither hardly helps; the player's dither and rounding in front of it does.
void dither() {
    std::vector<float> x(2 * kRate), y(2 * kRate), back(2 * kRate);
    std::vector<std::int16_t> q(2 * kRate);
    for (int i = 0; i < kRate; ++i) x[2 * i] = x[2 * i + 1] = static_cast<float>(1.5 / 32768 * std::sin(2 * std::numbers::pi * 1000 * i / kRate));
    const auto worst = [&](const std::vector<float>& in, ma_dither_mode mode) {
        ma_pcm_f32_to_s16(q.data(), in.data(), q.size(), mode);
        for (std::size_t i = 0; i < q.size(); ++i) back[i] = static_cast<float>(q[i]) / 32767;
        const double one = fit(back, 1000, 0, kRate).amp;
        double w = -1e9;
        for (int h = 2; h <= 9; ++h) w = std::max(w, db(fit(back, 1000.0 * h, 0, kRate).amp / one));
        return w;
    };
    const double plain = worst(x, ma_dither_mode_none), theirs = worst(x, ma_dither_mode_triangle);
    y = x;
    Dither d;
    d.run(y.data(), y.size());
    const double ours = worst(y, ma_dither_mode_none);
    std::printf("dither, 1 kHz at -87 dBFS to 16 bits, largest harmonic: %.1f dB plain, %.1f dB with miniaudio's triangular "
                "dither, %.1f dB with the player's\n", plain, theirs, ours);
    assert(ours < plain - 30);
}

void gapless() {
    for (const int rate : {48000, 44100, 22050, 96000}) {
        const int cut = rate / 2;
        const auto a = wav("a.wav", cut, sine(441.3, 0.5, rate), rate), b = wav("b.wav", cut, sine(441.3, 0.5, rate, cut), rate);
        Player p(Player::Output::none);
        p.play({1, a});
        p.set_next({2, b});
        const auto x = pull(p, 1.2);
        const int late = p.latency();
        for (int i = 0; i < late; ++i) assert(x[static_cast<std::size_t>(2 * i)] == 0);
        double worst = 0;
        for (int i = 0; i < kRate; ++i)
            worst = std::max(worst, std::abs(x[static_cast<std::size_t>(2 * (i + late))] - 0.5 * std::sin(2 * std::numbers::pi * 441.3 * i / kRate)));
        std::printf("gapless at %d Hz: largest error %.6f\n", rate, worst);
        assert(worst < (rate == kRate ? 1e-6 : 0.004));
        for (std::size_t i = 2 * static_cast<std::size_t>(kRate + late); i < x.size(); ++i) assert(x[i] == 0);
        assert(log(p) == "s1 f1 s2 f2");
        assert(p.current() == 0 && !p.playing() && p.position() == 0);
    }
}

// One song only on the left, one only on the right: the sum of the squares is the power.
void crossfade() {
    const auto a = wav("l.wav", 4 * kRate, flat(0.5F, 0)), b = wav("r.wav", 4 * kRate, flat(0, 0.5F));
    Player p(Player::Output::none);
    p.set_crossfade(1);
    p.play({1, a, 1, 0, 3.5});
    p.set_next({2, b, 1, 0.5, 0});
    auto x = heard(p, 5);
    // faded in at 2.5 s from 0.5 s on; the mixer is ahead of what is heard by the limiter's look-ahead
    assert(near(p.position(), 3 + static_cast<double>(p.latency()) / kRate, 1e-6));
    const auto rest = pull(p, 1);
    x.insert(x.end(), rest.begin(), rest.end());
    for (std::size_t i = 0; i < 2 * 6 * kRate; i += 2) assert(near(x[i] * x[i] + x[i + 1] * x[i + 1], 0.25, 1e-4));
    const auto left = [&](double s) { return x[2 * static_cast<std::size_t>(s * kRate)]; };
    assert(left(2.49) == 0.5F && left(2.6) < 0.5F && near(left(3), 0.5 * std::sqrt(0.5), 1e-3) && near(left(3.5), 0, 1e-3));
    pull(p, 0.1);
    assert(log(p) == "s1 f1 s2 f2");

    // A song shorter than the fade still gets heard, and the fades do not overlap.
    const auto tiny = wav("tiny.wav", kRate / 2, flat(0.5F, 0.5F));
    Player q(Player::Output::none);
    q.set_crossfade(5);
    q.play({1, a});
    q.set_next({2, tiny});
    pull(q, 3.8);
    assert(q.current() == 2);
    q.set_next({3, b});
    pull(q, 4.3);
    assert(log(q) == "s1 f1 s2 f2 s3 f3");

    // Replacing the next song during a fade leaves the fade alone.
    Player r(Player::Output::none);
    r.set_crossfade(1);
    r.play({1, a});
    r.set_next({2, b});
    pull(r, 3.5);
    assert(r.current() == 2);
    r.set_next({3, tiny});
    r.set_next({4, tiny});
    pull(r, 4.5);
    assert(log(r) == "s1 f1 s2 f2 s4 f4");

    // Switching the crossfade on later moves the start of the next song to its audible part.
    Player s(Player::Output::none);
    s.play({1, a});
    s.set_next({2, b, 1, 2, 0});
    pull(s, 0.1);
    s.set_crossfade(1);
    pull(s, 3.4);
    assert(s.current() == 2 && near(s.position(), 2.5, 1e-4));
    s.clear_next();
    pull(s, 2);
    assert(log(s) == "s1 f1 s2 f2");
}

// A card that runs at 44.1 kHz plays a 44.1 kHz song untouched. A song that follows at another rate is resampled to the
// card's, so joins and crossfades work as before; play() moves the card to the next song's rate when it can.
void native_rate() {
    const auto take = [](Player& p, double seconds) {
        std::vector<float> x(2 * static_cast<std::size_t>(std::lround(seconds * p.rate())));
        p.render(x.data(), x.size() / 2);
        for (float v : x) assert(std::isfinite(v) && std::abs(v) <= 1);
        return x;
    };
    std::mt19937 rng(5);
    std::vector<float> noise(2 * 44100);
    for (float& v : noise) v = static_cast<float>(static_cast<int>(rng() % 65536) - 32768) / 32768;  // as from 16 bits
    const auto n44 = wav("n44.wav", 44100, [&](int i) { return std::pair{noise[2 * i], noise[2 * i + 1]}; }, 44100);
    const auto n48 = wav("n48.wav", 48000, [&](int i) { return std::pair{noise[i % 44100], noise[(i + 7) % 44100]}; });
    {
        Player p(Player::Output::none, {48000, 44100});
        assert(p.rate() == 48000);
        p.play({1, n44});
        const auto x = take(p, 1);  // p.rate() is read before the song has started, so this asks for 48000 frames
        assert(p.rate() == 44100 && std::equal(noise.begin(), noise.end() - 2 * p.latency(), x.begin() + 2 * p.latency()));
        p.play({2, n48});
        const std::size_t heard = take(p, 0.01).size() / 2;  // asked for at 44.1 kHz, given at 48
        assert(p.rate() == 48000);
        const auto y = take(p, 0.5);
        const auto late = static_cast<std::size_t>(p.latency());  // the card was opened again: the look-ahead starts empty
        for (std::size_t i = 0; i < y.size(); i += 2) assert(y[i] == noise[(i / 2 + heard - late) % 44100]);
        p.play({3, wav("n22.wav", 22050, sine(1000, 0.5, 22050), 22050)});  // the card cannot: it stays at 48 kHz
        take(p, 0.1);
        assert(p.rate() == 48000 && p.current() == 3);
    }
    {   // gapless from 44.1 into 48 kHz: one sine on, at 44.1 kHz
        const auto a = wav("a44.wav", 22050, sine(441.3, 0.5, 44100), 44100), b = wav("b48.wav", 24000, sine(441.3, 0.5, 48000, 24000));
        Player p(Player::Output::none, {48000, 44100});
        p.play({1, a});
        p.set_next({2, b});
        const int heard = static_cast<int>(take(p, 0.01).size() / 2) - p.latency();
        const auto x = take(p, 1.2);
        double worst = 0;
        for (int i = 0; i < 44100 - heard; ++i)
            worst = std::max(worst, std::abs(x[static_cast<std::size_t>(2 * i)] - 0.5 * std::sin(2 * std::numbers::pi * 441.3 * (i + heard) / 44100)));
        std::printf("gapless from 44100 into 48000 Hz on a 44.1 kHz card: largest error %.6f\n", worst);
        assert(p.rate() == 44100 && worst < 0.004);
        assert(log(p) == "s1 f1 s2 f2");
    }
    {   // crossfade from 44.1 into 48 kHz: the power stays even
        const auto a = wav("l44.wav", 4 * 44100, flat(0.5F, 0), 44100), b = wav("r48.wav", 4 * kRate, flat(0, 0.5F));
        Player p(Player::Output::none, {48000, 44100});
        p.set_crossfade(1);
        p.play({1, a, 1, 0, 3.5});
        p.set_next({2, b, 1, 0.5, 0});
        take(p, 0.01);
        const auto x = take(p, 5.98);  // with the first 480 frames, to just before the end at 6 s
        for (std::size_t i = 0; i < x.size(); i += 2) assert(near(x[i] * x[i] + x[i + 1] * x[i + 1], 0.25, 1e-4));
        assert(p.rate() == 44100 && near(p.position(), 4 + (480 / 44100.0 + 5.98 - 6), 1e-4));
        take(p, 0.1);
        assert(log(p) == "s1 f1 s2 f2");
    }
}

void controls() {
    const auto low = wav("low.wav", 10 * kRate, sine(100, 0.5));
    const auto ramp = wav("ramp.wav", 10 * kRate, [](int i) { const float v = static_cast<float>(i) / (10 * kRate); return std::pair{v, v}; });
    Player p(Player::Output::none);
    const float limit = 0.015F;  // the sine itself moves by 0.0065 per sample
    float last = 0;
    const auto smooth = [&](double s) {
        const auto x = pull(p, s);
        assert(biggest_step(x, last) < limit);
        last = x[x.size() - 2];
        return x;
    };
    p.play({1, low});
    assert(p.current() == 1 && p.position() == 0 && p.playing());  // at once, before any sound
    smooth(1.2345);
    assert(near(p.position(), 1.2345, 1.0 / kRate) && near(p.duration(), 10, 1e-9));
    p.pause();
    assert(!p.playing() && p.current() == 1);
    smooth(0.1);
    const double held = p.position();
    const auto quiet = smooth(0.5);
    assert(std::all_of(quiet.begin(), quiet.end(), [](float v) { return v == 0; }) && p.position() == held && held < 1.25);
    p.resume();
    smooth(0.3);
    assert(near(p.position(), held + 0.3, 1e-4));
    p.seek(7);
    assert(p.position() == 7);
    smooth(0.25);
    assert(near(p.position(), 7.25, 1e-4));
    p.set_volume(0.5F);
    smooth(0.2);
    p.set_volume(1);
    smooth(0.2);
    p.pause();
    smooth(0.1);
    p.seek(2);
    smooth(0.1);
    assert(near(p.position(), 2, 1e-6) && !p.playing());
    p.resume();
    smooth(0.1);
    p.stop();
    assert(p.current() == 0 && !p.playing());
    smooth(0.2);
    assert(last == 0);
    p.seek(3);
    p.set_next({9, low});  // nothing to follow
    smooth(0.1);
    assert(log(p) == "s1");

    // After a seek the samples are the ones from there.
    Player q(Player::Output::none);
    q.play({1, ramp});
    for (const double to : {9.0, 0.0, 5.5, 3.25}) {
        q.seek(to);
        const auto x = pull(q, 0.1);
        assert(near(x[x.size() - 2], (to + 0.1 - static_cast<double>(q.latency()) / kRate) / 10, 1e-4));
    }
    // Near the end and past it.
    q.set_next({2, ramp});
    q.seek(9.999);
    pull(q, 0.1);
    assert(q.current() == 2 && near(q.position(), 0.099, 1e-4));
    q.seek(1e300);
    assert(near(q.position(), 10, 1e-9));
    pull(q, 0.1);
    assert(q.current() == 0);
    q.play({3, ramp});
    q.set_next({4, ramp});
    q.seek(-5);
    q.seek(50);
    pull(q, 0.1);
    assert(q.current() == 4 && log(q) == "s1 f1 s2 f2 s3 f3 s4");
    // While paused, another song starts without a piece of the old one.
    q.seek(9);
    pull(q, 0.1);
    q.pause();
    pull(q, 0.1);
    q.play({5, ramp});
    assert(q.playing());
    const auto x = pull(q, 0.1);
    assert(*std::max_element(x.begin(), x.end()) < 0.011F && q.current() == 5);
}

void unreadable() {
    const auto good = wav("good.wav", kRate, flat(0.5F, 0.5F)), empty = wav("empty.wav", 0, flat(0, 0));
    const std::string bad = dir / "bad.mp3";
    std::FILE* f = std::fopen(bad.c_str(), "wb");
    std::fputs("this is not music", f);
    std::fclose(f);
    for (const std::string& broken : {bad, empty, std::string(dir / "missing.flac"), dir.string()}) {
        Player p(Player::Output::none);
        p.play({1, broken});
        p.set_next({2, good});
        const auto x = pull(p, 0.5);
        assert(x[1000] == 0.5F && p.current() == 2 && log(p) == "x1 s2");
        p.set_next({3, broken});  // reported early, so that there is time for another
        pull(p, 0.1);
        assert(p.current() == 2 && log(p) == "x3");
        p.set_next({4, good});
        pull(p, 0.5);
        assert(p.current() == 4 && log(p) == "f2 s4");
        p.play({5, broken});
        pull(p, 0.1);
        assert(p.current() == 0 && log(p) == "x5");
    }
}

// Headers that promise more than the file holds.
void damaged() {
    const auto a = wav("cut_l.wav", 2 * kRate, flat(0.5F, 0), kRate, 20 * kRate), b = wav("r.wav", 4 * kRate, flat(0, 0.5F));
    const auto m = mp3("cut.mp3", 100, 5000);  // 2.6 s of 130 s
    assert(Decoder(m, 0, 0).duration() > 100 && Decoder(a, 0, 0).ok());
    for (const std::string& path : {a, m})
        for (const double fade : {0.0, 1.0, 6.0}) {
            Player p(Player::Output::none);
            p.set_crossfade(fade);
            p.play({1, path, 1, 0, path == a ? 20.0 : 130.0});
            p.set_next({2, b});
            const auto x = heard(p, 1);
            auto y = pull(p, 2);
            y.insert(y.begin(), x.begin(), x.end());
            assert(p.current() == 2 && log(p) == "s1 f1 s2");
            if (path == a)  // no hole, whether joined or faded
                for (std::size_t i = 0; i < y.size(); i += 2) assert(near(y[i] * y[i] + y[i + 1] * y[i + 1], 0.25, 2e-3));
        }
    for (const std::string& path : {a, m})
        for (const double to : {5.0, 19.99, 1e6}) {
            Player p(Player::Output::none);
            p.play({1, path});
            p.set_next({2, b});
            pull(p, 0.5);
            p.seek(to);
            pull(p, 0.5);
            assert(p.current() == 2 && log(p) == "s1 f1 s2");
            p.play({3, path});
            pull(p, 0.1);
            p.seek(to);
            pull(p, 0.1);
            assert(p.current() == 0 && log(p) == "s3 f3");
        }
}

void loudness_and_levels() {
    const auto loud = wav("loud.wav", 2 * kRate, sine(1000, 0.8));
    Player p(Player::Output::none);
    p.play({1, loud, 4});
    const auto x = pull(p, 1);
    assert(*std::max_element(x.begin(), x.end()) > 0.88F);  // up to the limiter's -1 dBTP; pull() checks that nothing goes over 1
    float bands[32];
    p.levels(bands, 32);
    const auto top = std::max_element(bands, bands + 32) - bands;
    const auto edge = log_bands(32, 40, 16000, kRate / 2048.0, 1025);
    const auto bin = static_cast<std::size_t>(std::lround(1000 / (kRate / 2048.0)));
    assert(edge[static_cast<std::size_t>(top)] <= bin && bin < edge[static_cast<std::size_t>(top) + 1] && bands[top] > 0.9F && bands[0] < 0.2F);
    p.play({2, loud, 1});
    const auto y = pull(p, 2);
    assert(near(*std::max_element(y.begin() + kRate, y.end()), 0.8, 1e-3));
    p.set_volume(0);
    p.play({3, loud, 1});
    pull(p, 0.1);
    const auto z = pull(p, 0.1);
    assert(std::all_of(z.begin(), z.end(), [](float v) { return v == 0; }));
    p.stop();
    pull(p, 0.2);
    p.levels(bands, 32);
    assert(*std::max_element(bands, bands + 32) == 0);
    p.levels(nullptr, 0);
}

// One writer as fast as it can go, three readers: a copy that says it is whole is a run of the writer's numbers,
// the newest at most a block behind; one that was overtaken says so.
void tap() {
    static Tap<4096> t;
    float first[8];
    assert(t.latest(first, 8) && std::all_of(first, first + 8, [](float v) { return v == 0; }));  // nothing yet: zeros
    constexpr int kBlocks = 20000, kBlock = 512;
    std::atomic<bool> done = false;
    std::atomic<int> whole = 0, torn = 0;
    std::thread writer([&] {
        float n = 1;  // exact in a float up to 2^24
        for (int b = 0; b < kBlocks; ++b) {
            t.begin(kBlock);
            for (int i = 0; i < kBlock; ++i) t.put(n++);
            t.publish();
        }
        done = true;
    });
    std::vector<std::thread> readers;
    for (int r = 0; r < 3; ++r)
        readers.emplace_back([&] {
            std::vector<float> x(2048);
            while (!done) {
                if (!t.latest(x.data(), x.size())) {
                    ++torn;
                    continue;
                }
                ++whole;
                for (std::size_t i = 1; i < x.size(); ++i) assert(x[i] == 0 || x[i] == x[i - 1] + 1);
                assert(std::fmod(x.back(), kBlock) == 0);  // ends at a block's end: nothing half written is shown
            }
        });
    writer.join();
    for (auto& r : readers) r.join();
    std::vector<float> x(4096);
    assert(t.latest(x.data(), x.size()) && x.back() == float(kBlocks) * kBlock && x.front() == x.back() - 4095);
    std::printf("tap: %d whole copies, %d overtaken\n", whole.load(), torn.load());
    assert(whole > 0);
}

void equaliser() {
    const auto level = [](const std::vector<float>& x) {  // of a sine, over the last half second
        double sum = 0;
        for (std::size_t i = x.size() - kRate; i < x.size(); ++i) sum += x[i] * x[i];
        return 10 * std::log10(2 * sum / kRate);
    };
    const double quiet = 20 * std::log10(0.1);
    for (std::size_t b = 0; b < Equaliser::kBands; ++b) {
        const auto tone = wav("tone.wav", 3 * kRate, sine(Equaliser::hz(b), 0.1));
        Player p(Player::Output::none);
        Equaliser::Curve c{};
        c[b] = -12;  // down: the band alone changes, the rest stays
        p.set_equaliser(c);
        p.play({1, tone});
        assert(near(level(pull(p, 1.5)), quiet - 12, 0.1));
        c[b] = 12;   // up: the loudest point comes out as it was, so nothing can clip
        p.set_equaliser(c);
        assert(near(level(pull(p, 1.5)), quiet, 0.1));
    }
    // A boost turns down what lies far away from it.
    const auto high = wav("high.wav", 3 * kRate, sine(8000, 0.1));
    Player p(Player::Output::none);
    p.set_equaliser({6, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    p.play({1, high});
    assert(near(level(pull(p, 1)), quiet - 6, 0.1));
    // Changing the curve does not click: no step is larger than the tone's own.
    const auto low = wav("low.wav", 4 * kRate, sine(100, 0.5));
    p.play({2, low});
    pull(p, 0.5);
    float step = 0, last = 0;
    bool first = true;
    for (int i = 0; i < 40; ++i) {
        Equaliser::Curve c{};
        if (i % 2) c.fill(i % 4 == 1 ? 12.F : -12.F);
        p.set_equaliser(c);
        const auto x = pull(p, 0.05);
        for (std::size_t k = 0; k < x.size(); k += 2) {
            if (!first) step = std::max(step, std::abs(x[k] - last));
            last = x[k], first = false;
        }
    }
    std::printf("equaliser: largest step %f\n", static_cast<double>(step));
    assert(step < 0.02F);
    // Flat again, the samples are exactly those of the file.
    p.set_equaliser({});
    pull(p, 1);
    const auto x = pull(p, 0.1);
    Player plain(Player::Output::none);
    plain.play({1, low});
    plain.render(std::vector<float>(2 * 168000).data(), 168000);  // 0.5 + 40 * 0.05 + 1 s
    assert(x == pull(plain, 0.1));
    p.set_equaliser({1e9F, std::nanf(""), -1e9F, 0, 0, 0, 0, 0, 0, 0});  // pull() checks the result
    pull(p, 0.2);
}

// BS.1770 integrated loudness of interleaved stereo at 48 kHz: the tabulated K-weighting, 400 ms blocks with 75 %
// overlap, gated at -70 LUFS and 10 LU under the ungated mean.
double integrated(const std::vector<float>& x) {
    struct Bq {
        double b0, b1, b2, a1, a2, z1 = 0, z2 = 0;
        double run(double v) {
            const double y = b0 * v + z1;
            z1 = b1 * v - a1 * y + z2;
            z2 = b2 * v - a2 * y;
            return y;
        }
    };
    const std::size_t n = x.size() / 2, block = kRate * 4 / 10, hop = block / 4;
    std::vector<double> w(n);
    for (int c = 0; c < 2; ++c) {
        Bq shelf{1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241, 0.73248077421585};
        Bq high{1.0, -2.0, 1.0, -1.99004745483398, 0.99007225036621};
        for (std::size_t i = 0; i < n; ++i) {
            const double v = high.run(shelf.run(x[2 * i + static_cast<std::size_t>(c)]));
            w[i] += v * v;
        }
    }
    std::vector<double> z;
    for (std::size_t at = 0; at + block <= n; at += hop) {
        double sum = 0;
        for (std::size_t i = at; i < at + block; ++i) sum += w[i];
        z.push_back(sum / static_cast<double>(block));
    }
    const auto lufs = [](double p) { return -0.691 + 10 * std::log10(std::max(p, 1e-20)); };
    const auto mean = [&](double gate) {
        double sum = 0;
        int count = 0;
        for (const double p : z)
            if (lufs(p) > gate) sum += p, ++count;
        return count ? sum / count : 0;
    };
    return lufs(mean(lufs(mean(-70)) - 10));
}

// Made-up songs for the sound modes, at 48 kHz, interleaved. A "voice": harmonics shaped by formants at 700 Hz,
// 1.2 kHz and 2.6 kHz, its pitch gliding with vibrato, in syllables, centred. "Instruments": a bright plucked tone
// hard left, keys and noise hard right, quieter noise on both sides apart, and a centred bass at 60 Hz.
struct Song {
    std::vector<float> voice, band;
};
Song song(double seconds) {
    const auto n = static_cast<std::size_t>(seconds * kRate);
    Song s{std::vector<float>(2 * n), std::vector<float>(2 * n)};
    std::mt19937 rng(7);
    std::normal_distribution<double> noise(0, 1);
    const auto formants = [](double f) {
        double a = 0.004;
        for (const auto [hz, width, g] : {std::tuple{700.0, 110.0, 1.0}, {1200.0, 120.0, 0.6}, {2600.0, 160.0, 0.35}})
            a += g / (1 + (f - hz) * (f - hz) / (width * width));
        return a;
    };
    std::array<double, 40> phase{};
    double guitar = 0, keys = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / kRate, tau = 2 * std::numbers::pi;
        const double f0 = (190 + 50 * std::sin(tau * 0.13 * t) + 30 * std::floor(std::fmod(t * 1.5, 3))) * (1 + 0.012 * std::sin(tau * 5.5 * t));
        const double syllable = 0.35 + 0.65 * std::pow(std::sin(std::numbers::pi * std::fmod(t * 3.3, 1)), 2);
        double v = 0;
        for (std::size_t h = 0; h < phase.size(); ++h) {
            const double f = f0 * static_cast<double>(h + 1);
            if (f > 9000) break;
            phase[h] += tau * f / kRate;
            v += formants(f) * std::sin(phase[h]);
        }
        v *= 0.09 * syllable;
        s.voice[2 * i] = s.voice[2 * i + 1] = static_cast<float>(v);
        const double note = std::fmod(t, 0.5), gf = std::fmod(t, 2) < 1 ? 196 : 247, kf = std::fmod(t, 4) < 2 ? 330 : 392;
        guitar += tau * gf / kRate, keys += tau * kf / kRate;
        double g = 0, k = 0;
        for (int h = 1; h <= 24; ++h) g += std::sin(h * guitar) / h;
        for (int h = 1; h <= 8; ++h) k += std::sin(h * keys) / (h * h);
        g *= 0.07 * std::exp(-3 * note);
        k *= 0.06;
        const double hat = 0.015 * noise(rng) * std::exp(-30 * std::fmod(t, 0.25)), air = 0.004 * noise(rng);
        const double bass = 0.10 * std::sin(tau * 60 * t) + 0.03 * std::sin(tau * 120 * t);
        s.band[2 * i] = static_cast<float>(g + air + bass);
        s.band[2 * i + 1] = static_cast<float>(k + hat + 0.004 * noise(rng) + bass);
    }
    return s;
}

double energy(const std::vector<float>& x, std::size_t from) {
    double e = 0;
    for (std::size_t i = 2 * from; i < x.size(); ++i) e += static_cast<double>(x[i]) * x[i];
    return e;
}

double band_energy(const std::vector<float>& x, std::size_t from, double lo, double hi) {  // of (L+R)/2
    constexpr std::size_t kN = 4096;
    Fft fft(kN);
    const auto window = Fft::hann(kN);
    std::vector<float> a(kN), p(kN / 2 + 1);
    double e = 0;
    for (std::size_t at = from; at + kN <= x.size() / 2; at += kN / 2) {
        for (std::size_t i = 0; i < kN; ++i) a[i] = (x[2 * (at + i)] + x[2 * (at + i) + 1]) / 2 * window[i];
        fft.power(a.data(), p.data());
        for (std::size_t b = 0; b < p.size(); ++b)
            if (const double hz = static_cast<double>(b) * kRate / kN; hz >= lo && hz < hi) e += p[b];
    }
    return e;
}

std::vector<float> left_of(const std::vector<float>& x, int c) {  // one channel, put where true_peak() looks
    std::vector<float> y(x.size());
    for (std::size_t i = 0; i < x.size() / 2; ++i) y[2 * i] = x[2 * i + static_cast<std::size_t>(c)];
    return y;
}

std::vector<float> through_player(const std::vector<float>& x, SoundMode::Mode mode, float strength) {
    const int frames = static_cast<int>(x.size() / 2);
    const auto path = wav("mode.wav", frames, [&](int i) { return std::pair{x[2 * static_cast<std::size_t>(i)], x[2 * static_cast<std::size_t>(i) + 1]}; });
    Player p(Player::Output::none);
    p.set_mode(mode, strength);
    p.play({1, path});
    return heard(p, static_cast<double>(frames) / kRate);
}

// Vocal mode on the made-up song: the voice against the instruments, its presence, true peak, loudness and cost.
// The voice and the instruments go through copies that borrow the whole mix's compressor and level gains, so that
// each part is measured as it sounds inside the mix.
void vocal_mode() {
    const double seconds = 12;
    Song s = song(seconds);
    std::vector<float> mix(s.voice.size());
    for (std::size_t i = 0; i < mix.size(); ++i) mix[i] = s.voice[i] + s.band[i];
    double top = 0;
    for (float v : mix) top = std::max(top, static_cast<double>(std::abs(v)));
    const auto scale = static_cast<float>(std::pow(10, -2 / 20.0) / top);  // the song peaks at -2 dBFS
    for (auto* x : {&mix, &s.voice, &s.band})
        for (float& v : *x) v *= scale;
    const std::size_t from = 3 * kRate;  // the mode has glided in and the level match has settled
    double gained[2] = {};
    for (const float strength : {0.5F, 1.0F}) {
        SoundMode lead(kRate), voice(kRate), band(kRate);
        for (auto* m : {&lead, &voice, &band}) m->set(SoundMode::vocal, strength);
        std::vector<float> out = mix, vo = s.voice, bo = s.band;
        for (std::size_t i = 0; i < out.size(); i += 2) {
            lead.run(out[i], out[i + 1]);
            voice.run(vo[i], vo[i + 1], &lead);
            band.run(bo[i], bo[i + 1], &lead);
        }
        double apart = 0;
        for (std::size_t i = 2 * from; i < out.size(); ++i) apart = std::max(apart, static_cast<double>(std::abs(out[i] - vo[i] - bo[i])));
        assert(apart < 1e-4);  // the parts add up to the mix
        const double before = 10 * std::log10(energy(s.voice, from) / energy(s.band, from));
        const double after = 10 * std::log10(energy(vo, from) / energy(bo, from));
        // Where the voice is, 150 Hz to 8 kHz: the bass under it does not cover it up. Both channels count.
        const auto in_band = [&](const std::vector<float>& y) {
            return band_energy(left_of(y, 0), from, 150, 8000) + band_energy(left_of(y, 1), from, 150, 8000);
        };
        const double before_band = 10 * std::log10(in_band(s.voice) / in_band(s.band)), after_band = 10 * std::log10(in_band(vo) / in_band(bo));
        const double presence = 10 * std::log10(band_energy(vo, from, 2000, 5000) / band_energy(s.voice, from, 2000, 5000));
        std::printf("vocal mode %3.0f %%: voice to instruments %.2f -> %.2f dB (%+.2f), from 150 Hz to 8 kHz %.2f -> %.2f dB (%+.2f), "
                    "voice 2-5 kHz %+.2f dB\n", 100 * static_cast<double>(strength), before, after, after - before, before_band, after_band,
                    after_band - before_band, presence);
        gained[strength == 1.0F] = after_band - before_band;
        if (strength == 1.0F) assert(presence > 2);
    }
    assert((gained[1] >= 4 && gained[0] >= 1.5));
    // Through the player, with the limiter.
    const auto plain = through_player(mix, SoundMode::off, 1), vocal = through_player(mix, SoundMode::vocal, 1);
    const std::vector<float> tail0(plain.begin() + 2 * from, plain.end()), tail1(vocal.begin() + 2 * from, vocal.end());
    const double tp0 = db(std::max(true_peak(left_of(plain, 0)), true_peak(left_of(plain, 1))));
    const double tp1 = db(std::max(true_peak(left_of(vocal, 0)), true_peak(left_of(vocal, 1))));
    const double lu0 = integrated(tail0), lu1 = integrated(tail1);
    std::printf("vocal mode: true peak %.2f -> %.2f dBTP, integrated %.2f -> %.2f LUFS (%+.2f LU)\n", tp0, tp1, lu0, lu1, lu1 - lu0);
    assert((tp1 <= db(Limiter::kCeiling) + 0.01 && std::abs(lu1 - lu0) <= 1));
    // Cost: one minute through the mode alone.
    SoundMode m(kRate);
    m.set(SoundMode::vocal, 1);
    std::vector<float> x = mix;
    const auto t0 = std::chrono::steady_clock::now();
    for (int k = 0; k < 5; ++k)
        for (std::size_t i = 0; i < x.size(); i += 2) m.run(x[i], x[i + 1]);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / (5 * seconds);
    std::printf("vocal mode: %.3f ms of one core per second of audio\n", ms);
}

// The other modes, the edges and the joins: night evens out loud and quiet passages, wide widens, a mono song stays
// mono and untouched in its side, switching does not click, and off is bit for bit once it has rung out.
void sound_modes() {
    // Night: a song loud for a second, then 20 dB quieter.
    const auto steps = [](double hz) {
        std::vector<float> x(2 * 8 * kRate);
        for (std::size_t i = 0; i < x.size() / 2; ++i) {
            const double t = static_cast<double>(i) / kRate, a = std::fmod(t, 2) < 1 ? 0.5 : 0.05;
            x[2 * i] = x[2 * i + 1] = static_cast<float>(a * std::sin(2 * std::numbers::pi * hz * t));
        }
        return x;
    };
    const auto spread = [](const std::vector<float>& x) {  // dB between the loud and the quiet second, at the end
        double loud = 0, quiet = 0;
        for (std::size_t i = 6 * kRate; i < 8 * static_cast<std::size_t>(kRate); ++i)
            (i < 7 * static_cast<std::size_t>(kRate) ? loud : quiet) += static_cast<double>(x[2 * i]) * x[2 * i];
        return 10 * std::log10(loud / quiet);
    };
    const auto x = steps(440);
    const double s0 = spread(x), s1 = spread(through_player(x, SoundMode::night, 1));
    std::printf("night mode: loud against quiet %.1f -> %.1f dB\n", s0, s1);
    assert(s1 < s0 - 5);
    // Wide: a song with its sides; the side grows by 1.4 (2.9 dB) above 150 Hz.
    const auto stereo = wav("wide.wav", 3 * kRate, [](int i) {
        const double t = static_cast<double>(i) / kRate;
        return std::pair{static_cast<float>(0.2 * std::sin(2 * std::numbers::pi * 1000 * t)), static_cast<float>(0.2 * std::sin(2 * std::numbers::pi * 1000 * t + 1))};
    });
    const auto side = [](const std::vector<float>& y) {
        double m = 0, s = 0;
        for (std::size_t i = y.size() / 2; i < y.size(); i += 2) m += std::pow(y[i] + y[i + 1], 2), s += std::pow(y[i] - y[i + 1], 2);
        return 10 * std::log10(s / m);
    };
    Player w(Player::Output::none), w0(Player::Output::none);
    w.set_mode(SoundMode::wide, 1);
    w.play({1, stereo});
    w0.play({1, stereo});
    const double d = side(pull(w, 2.5)) - side(pull(w0, 2.5));
    std::printf("wide mode: side against mid %+.2f dB\n", d);
    assert(near(d, 20 * std::log10(1.4), 0.3));
    // Mono stays mono in every mode.
    const auto mono = wav("mono.wav", 2 * kRate, sine(440, 0.3));
    for (const auto mode : {SoundMode::vocal, SoundMode::night, SoundMode::wide}) {
        Player p(Player::Output::none);
        p.set_mode(mode, 1);
        p.play({1, mono});
        const auto y = pull(p, 1.5);
        for (std::size_t i = 0; i < y.size(); i += 2) assert(y[i] == y[i + 1]);
    }
    // Switching on, off and between modes does not click: no step larger than the tone's own.
    const auto low = wav("low.wav", 5 * kRate, sine(100, 0.5));
    Player p(Player::Output::none);
    p.play({1, low});
    pull(p, 0.5);
    float step = 0, last = 0;
    bool first = true;
    for (int i = 0; i < 30; ++i) {
        p.set_mode(static_cast<SoundMode::Mode>(i % 4), i % 3 ? 1.F : 0.3F);
        const auto y = pull(p, 0.07);
        for (std::size_t k = 0; k < y.size(); k += 2) {
            if (!first) step = std::max(step, std::abs(y[k] - last));
            last = y[k], first = false;
        }
    }
    std::printf("sound modes: largest step %f while switching\n", static_cast<double>(step));
    assert(step < 0.02F);
    // Off again: after the ring-out the samples are those of the file.
    p.set_mode(SoundMode::off, 1);
    pull(p, 1);
    const auto y = pull(p, 0.1);
    Player plain(Player::Output::none);
    plain.play({1, low});
    plain.render(std::vector<float>(2 * 172800).data(), 172800);  // 0.5 + 30 * 0.07 + 1 s
    assert(y == pull(plain, 0.1));
    p.set_mode(SoundMode::vocal, std::nanf(""));  // pull() checks the result
    pull(p, 0.2);
}

// One thread gives quick random orders while another pulls sound; the player goes away in whatever state it is in.
void storm() {
    std::vector<std::string> files;
    for (int i = 0; i < 4; ++i)
        files.push_back(wav(("s" + std::to_string(i) + ".wav").c_str(), 3000 + i * 30000, sine(200 + 100 * i, 0.5, 44100), 44100));
    files.push_back(dir / "missing.ogg");
    files.push_back(mp3("storm.mp3", 20, 900));
    std::size_t heard = 0;
    for (unsigned seed = 0; seed < 8; ++seed) {
        std::mt19937 rng(seed);
        Player p(Player::Output::none);
        std::atomic<bool> quit{false};
        std::thread audio([&] {
            std::vector<float> x(2 * 700);
            while (!quit) {
                p.render(x.data(), 700);
                for (float v : x) assert(std::isfinite(v) && std::abs(v) <= 1);
            }
        });
        std::uint64_t token = 0;
        std::vector<std::uint64_t> started;
        for (int i = 0; i < 400; ++i) {
            const auto item = [&] { return PlayItem{++token, files[rng() % files.size()], 1.5F, 0.01 * (rng() % 5), rng() % 2 ? 0.3 : 0.0}; };
            switch (rng() % 12) {
                case 0: case 1: p.play(item()); break;
                case 2: case 3: case 4: p.set_next(item()); break;
                case 5: p.clear_next(); break;
                case 6: p.pause(); break;
                case 7: p.resume(); break;
                case 8: p.stop(); break;
                case 9: p.seek((rng() % 120) / 100.0); break;
                case 10: p.set_crossfade((rng() % 3) / 10.0); break;
                default: p.set_volume((rng() % 10) / 9.0F);
            }
            float bands[16];
            p.levels(bands, 16);
            assert(p.position() >= 0 && p.duration() >= 0 && p.current() <= token);
            const auto note = [&] {
                for (const auto& e : p.poll())
                    if (e.kind == PlayerEvent::started) started.push_back(e.token);
            };
            note();
            // Bursts of orders, and now and then a song that must get through, however slow the machine is.
            if (i % 5 == 0) std::this_thread::sleep_for(std::chrono::microseconds(rng() % 500));
            if (i % 40 == 39) {
                p.play({++token, files[3]});
                while (started.empty() || started.back() != token) {
                    std::this_thread::sleep_for(std::chrono::microseconds(200));
                    note();
                }
            }
        }
        assert(std::is_sorted(started.begin(), started.end()));
        heard += started.size();
        assert(std::adjacent_find(started.begin(), started.end()) == started.end());  // each song starts once
        quit = true;
        audio.join();
        // It still works after all that.
        p.poll();
        p.set_crossfade(0);
        p.set_volume(1);
        p.play({++token, files[3]});
        std::vector<float> x(2 * 4800);
        p.render(x.data(), 4800);
        assert(p.current() == token && near(p.position(), 0.1, 1e-4));
    }
    std::printf("storm: %zu songs started\n", heard);
    assert(heard >= 80);
    for (int i = 0; i < 20; ++i) {  // gone at once
        Player p(Player::Output::none);
        if (i % 4 > 0) p.play({1, files[3]});
        if (i % 4 > 1) p.set_next({2, files[2]});
        if (i % 4 > 2) p.seek(0.5);
    }
    Player unused;  // must not touch the sound card before play()
    assert(unused.current() == 0 && unused.poll().empty());
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);  // keep the numbers when an assert fails
    std::string pattern = std::filesystem::temp_directory_path() / "offbeat_player_XXXXXX";
    assert(mkdtemp(pattern.data()));
    dir = pattern;
    resampler();
    limiter();
    dither();
    gapless();
    crossfade();
    native_rate();
    controls();
    unreadable();
    damaged();
    loudness_and_levels();
    tap();
    equaliser();
    vocal_mode();
    sound_modes();
    storm();
    std::filesystem::remove_all(dir);
    std::puts("player: ok");
}
