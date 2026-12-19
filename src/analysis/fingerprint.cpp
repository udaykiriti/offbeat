#include "analysis/fingerprint.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <unordered_map>

#include "analysis/fft.h"
#include "decode/decode.h"

namespace offbeat {
namespace {

constexpr int kRate = 11025;
constexpr std::size_t kWindow = 4096, kHop = 512, kBands = 33;
// Measured: re-encoded, trimmed, shortened and quieter copies differ in up to 16 % of the bits, other songs in 49 %.
constexpr double kSame = 0.3;

}  // namespace

std::vector<std::uint32_t> fingerprint(const std::string& path, const std::atomic<bool>* cancel) {
    Decoder dec(path, kRate, 1);
    if (!dec.ok()) return {};
    std::array<std::size_t, kBands + 1> edge{};
    for (std::size_t i = 0; i <= kBands; ++i)
        edge[i] = static_cast<std::size_t>(std::lround(300 * std::pow(2000.0 / 300, static_cast<double>(i) / kBands) * kWindow / kRate));
    const std::vector<float> window = Fft::hann(kWindow);
    Fft fft(kWindow);
    std::vector<float> x(kWindow), shaped(kWindow), power(kWindow / 2 + 1);
    std::array<float, kBands> now{}, before{};
    std::vector<std::uint32_t> out;
    std::size_t have = 0;
    while (!(cancel && cancel->load(std::memory_order_relaxed))) {
        const std::size_t got = dec.read(x.data() + have, kWindow - have);
        if ((have += got) < kWindow) return out;
        for (std::size_t i = 0; i < kWindow; ++i) shaped[i] = x[i] * window[i];
        fft.power(shaped.data(), power.data());
        float all = 0;
        for (std::size_t b = 0; b < kBands; ++b) {
            now[b] = 0;
            for (std::size_t i = edge[b]; i < edge[b + 1]; ++i) now[b] += power[i];
            all += now[b];
        }
        std::uint32_t bits = 0;
        if (all > 1e-9F)
            for (std::size_t b = 0; b + 1 < kBands; ++b) bits = bits << 1 | (now[b] - now[b + 1] > before[b] - before[b + 1]);
        out.push_back(bits);
        before = now;
        std::copy(x.begin() + kHop, x.end(), x.begin());
        have = kWindow - kHop;
    }
    return {};
}

Likeness compare(const std::vector<std::uint32_t>& a, const std::vector<std::uint32_t>& b) {
    // Each pair of equal values votes for a shift.
    std::unordered_multimap<std::uint32_t, int> where;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (a[i] && (i == 0 || a[i] != a[i - 1])) where.emplace(a[i], static_cast<int>(i));
    std::unordered_map<int, int> votes;
    for (std::size_t i = 0; i < b.size(); ++i)
        if (b[i])
            for (auto [it, end] = where.equal_range(b[i]); it != end; ++it) ++votes[it->second - static_cast<int>(i)];
    std::vector<std::pair<int, int>> best;
    for (const auto& [shift, n] : votes) best.emplace_back(n, shift);
    const auto few = std::min<std::size_t>(best.size(), 8);
    std::partial_sort(best.begin(), best.begin() + static_cast<std::ptrdiff_t>(few), best.end(), std::greater<>());
    Likeness found;
    for (std::size_t k = 0; k < few; ++k)
        for (int shift = best[k].second - 1; shift <= best[k].second + 1; ++shift) {
            std::size_t bits = 0, n = 0;
            for (std::size_t i = static_cast<std::size_t>(std::max(0, -shift)); i < b.size(); ++i) {
                const std::size_t j = i + static_cast<std::size_t>(shift);
                if (j >= a.size()) break;
                if (!a[j] || !b[i]) continue;
                bits += static_cast<std::size_t>(std::popcount(a[j] ^ b[i]));
                ++n;
            }
            const double differing = n ? static_cast<double>(bits) / static_cast<double>(32 * n) : 0.5, seconds = static_cast<double>(n * kHop) / kRate;
            // A few seconds may agree by chance.
            if (seconds >= 5 && differing < found.differing) found = {differing, seconds};
        }
    return found;
}

double fingerprint_seconds(const std::vector<std::uint32_t>& f) {
    return f.empty() ? 0 : static_cast<double>((f.size() - 1) * kHop + kWindow) / kRate;
}

std::vector<std::pair<std::size_t, std::size_t>> same_recordings(const std::vector<std::vector<std::uint32_t>>& all, const std::atomic<bool>* cancel) {
    // Comparing every pair takes too long in a large library. Copies have a few values exactly in common, at one
    // shift, so an index of every fourth value (by its hash, so the same ones everywhere) finds who to compare.
    // shortcut: the index takes about 12 KB per song, split it by value when libraries above 50,000 songs matter
    struct Place {
        std::uint32_t value, song;
        std::int32_t at;
    };
    std::vector<Place> index;
    const auto chosen = [](const std::vector<std::uint32_t>& f, std::size_t i) {
        return f[i] && (i == 0 || f[i] != f[i - 1]) && (f[i] * 2654435761U) >> 30 == 0;
    };
    for (std::size_t s = 0; s < all.size(); ++s)
        for (std::size_t i = 0; i < all[s].size(); ++i)
            if (chosen(all[s], i)) index.push_back({all[s][i], static_cast<std::uint32_t>(s), static_cast<std::int32_t>(i)});
    std::sort(index.begin(), index.end(), [](const Place& a, const Place& b) { return a.value < b.value; });

    std::vector<std::pair<std::size_t, std::size_t>> found;
    std::vector<std::pair<std::uint32_t, std::int32_t>> hits;  // song, shift
    for (std::size_t s = 0; s < all.size(); ++s) {
        if (cancel && cancel->load(std::memory_order_relaxed)) return {};
        hits.clear();
        for (std::size_t i = 0; i < all[s].size(); ++i) {
            if (!chosen(all[s], i)) continue;
            const auto from = std::lower_bound(index.begin(), index.end(), all[s][i], [](const Place& p, std::uint32_t v) { return p.value < v; });
            for (auto it = from; it != index.end() && it->value == all[s][i]; ++it)
                if (it->song > s) hits.emplace_back(it->song, it->at - static_cast<std::int32_t>(i));
        }
        std::sort(hits.begin(), hits.end());
        std::uint32_t last = 0;  // no song after s is song 0
        for (std::size_t i = 0; i + 1 < hits.size(); ++i) {
            const auto& [song, shift] = hits[i];
            if (song == last || hits[i + 1].first != song || hits[i + 1].second - shift > 1) continue;
            last = song;
            if (compare(all[s], all[song]).differing < kSame) found.emplace_back(s, song);
        }
    }
    return found;
}

}  // namespace offbeat
