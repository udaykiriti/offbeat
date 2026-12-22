#include "recommend/recommend.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <random>
#include <utility>

// Every song becomes a point in "sound space": standardised features, scaled so that the squared distance between two
// average songs is 2. Taste is a smoothed share of good plays. Lists are built greedily from a pool of good
// candidates, so a library of 20,000 songs is scanned once per 50 songs and not once per song.

namespace offbeat {
namespace {

constexpr std::size_t kDim = 32;  // 30 used; 32 makes simple loops
constexpr double kDay = 86400;
using Point = std::array<float, kDim>;

float square_distance(const Point& a, const Point& b) {
    float s0 = 0, s1 = 0, s2 = 0, s3 = 0;  // side by side: the compiler may not split one sum
    for (std::size_t i = 0; i < kDim; i += 4) {
        const float d0 = a[i] - b[i], d1 = a[i + 1] - b[i + 1], d2 = a[i + 2] - b[i + 2], d3 = a[i + 3] - b[i + 3];
        s0 += d0 * d0, s1 += d1 * d1, s2 += d2 * d2, s3 += d3 * d3;
    }
    return s0 + s1 + s2 + s3;
}

std::uint64_t scramble(std::uint64_t x) {  // splitmix64
    x += 0x9E3779B97F4A7C15U;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9U;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBU;
    return x ^ (x >> 31);
}
float chance(std::uint64_t seed, std::uint64_t a, std::uint64_t b = 0) {  // 0..1, the same for the same arguments
    return static_cast<float>(scramble(scramble(seed ^ scramble(a)) + b) >> 40) / static_cast<float>(1 << 24);
}

std::string fold(const std::string& s) {  // ASCII only: tags of one library rarely differ in the case of other letters
    std::string r = s;
    for (char& c : r)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return r;
}

// Half and double time count as nearly the same tempo.
float tempo_match(float a, float b) {
    if (a <= 0 || b <= 0) return 0.5F;
    const float octaves = std::log2(a / b), off = (octaves - std::round(octaves)) / 0.08F;
    return std::exp(-off * off) * (std::abs(octaves) < 0.5F ? 1 : 0.85F);
}

// Steps on the circle of fifths; a minor key sits with its relative major.
float key_match(int a, int b) {
    if (a < 0 || b < 0) return 0.5F;
    const auto place = [](int k) { return (k < 12 ? k : k + 3) * 7 % 12; };
    const int d = std::abs(place(a) - place(b)), steps = std::min(d, 12 - d);
    const bool same_mode = (a < 12) == (b < 12);
    if (steps == 0) return same_mode ? 1 : 0.9F;
    if (steps == 1) return same_mode ? 0.8F : 0.6F;
    return steps == 2 ? 0.4F : 0.15F;
}

double uniform(std::uint64_t& state) { return static_cast<double>(scramble(state++) >> 11) * 0x1p-53; }  // 0..1

struct Song {
    Track tag;
    Features sound;
    Point at{};
    bool analysed = false, liked = false;
    int artist = -1, album = -1, genre = -1;  // -1: no tag, matches nothing
    // From the plays. `good` and `bad` fade with time, the other numbers do not.
    float good = 0, bad = 0, taste = 0.5F, expected = 0.5F;
    float all_good = 0, all_bad = 0;
    int plays = 0, finishes = 0, month = 0;
    double last = -1e18;                      // unix seconds
};

}  // namespace

struct Recommender::Impl {
    std::vector<Song> songs;
    std::unordered_map<TrackId, int> index;
    std::vector<int> loved;  // the songs whose taste colours others, strongest first
    double now = 0, energy_mean = 0, energy_sd = 0;
    int artists = 0;
    // Songs played near each other in a session, strongest first, at most kTogether each; strength 0..1.
    std::vector<std::vector<std::pair<int, float>>> together;
    std::array<std::pair<float, float>, 3> arms{};  // familiar, rare, new: faded completions and quick skips

    // Favourites: heard three times or more and liked more than not; rare: the rest of what was heard; new.
    static std::size_t arm(const Song& s) { return s.plays >= 3 && s.good > s.bad ? 0 : s.plays > 0 ? 1 : 2; }

    const Song& song(int i) const { return songs[static_cast<std::size_t>(i)]; }
    Song& song(int i) { return songs[static_cast<std::size_t>(i)]; }
    int find(TrackId id) const {
        const auto it = index.find(id);
        return it == index.end() ? -1 : it->second;
    }

    void place() {
        constexpr std::size_t means = Features::kTimbre / 2;
        const auto raw = [](const Features& f) {
            std::array<float, 30> r{};
            std::copy(f.timbre.begin(), f.timbre.end(), r.begin());
            r[26] = f.energy;
            r[27] = std::log2(std::max(f.brightness, 50.0F));
            r[28] = f.onset_rate;
            r[29] = f.loudness;
            return r;
        };
        std::array<double, 30> sum{}, square{};
        double n = 0;
        for (Song& s : songs) {
            const auto r = raw(s.sound);
            s.analysed = s.analysed && std::all_of(r.begin(), r.end(), [](float v) { return std::isfinite(v); });
            if (!s.analysed) continue;
            ++n;
            for (std::size_t i = 0; i < 30; ++i) sum[i] += r[i], square[i] += static_cast<double>(r[i]) * r[i];
        }
        if (n == 0) return;
        for (Song& s : songs) {
            if (!s.analysed) continue;
            const auto r = raw(s.sound);
            for (std::size_t i = 0; i < 30; ++i) {
                const double mean = sum[i] / n, sd = std::sqrt(std::max(0.0, square[i] / n - mean * mean));
                // Timbre 60 %, of which a quarter for how much it varies; the weights add up to 1.
                const double w = i < means ? 0.45 / means : i < 2 * means ? 0.15 / means : i == 26 ? 0.15 : i == 27 ? 0.08 : i == 28 ? 0.12 : 0.05;
                if (sd > 1e-4 * (1 + std::abs(mean)))
                    s.at[i] = static_cast<float>(std::clamp((r[i] - mean) / sd, -3.0, 3.0) * std::sqrt(w));
            }
        }
        energy_mean = sum[26] / n;
        energy_sd = std::sqrt(std::max(0.0, square[26] / n - energy_mean * energy_mean));
    }

    void learn(const std::vector<Play>& plays) {
        std::vector<double> finished_at(songs.size(), -1e18);
        for (const Play& p : plays) {
            const int i = find(p.track);
            if (i < 0) continue;
            Song& s = song(i);
            const double age = std::max(0.0, now - static_cast<double>(p.started_at)), heard = std::isfinite(p.seconds) && p.seconds > 0 ? p.seconds : 0;
            const double share = p.end == PlayEnd::finished ? 1 : s.tag.duration > 0 ? std::min(1.0, heard / s.tag.duration) : heard < 30 ? 0 : 0.5;
            float good = 0, bad = 0;
            if (p.end == PlayEnd::finished) good = 1;
            else if (p.end == PlayEnd::skipped) {
                if (heard < 30 || share < 0.3) bad = 1;  // gone within 30 s: a clear no
                else if (share < 0.7) bad = 0.3F;
                else good = 0.3F;
            }
            if (p.chosen && bad < 1) good += 0.5F;
            // Played again by choice within a day of finishing it: the strongest yes there is.
            if (p.chosen && p.end == PlayEnd::finished && static_cast<double>(p.started_at) - finished_at[static_cast<std::size_t>(i)] < kDay) good += 0.5F;
            if (p.end == PlayEnd::finished) finished_at[static_cast<std::size_t>(i)] = static_cast<double>(p.started_at);
            // Half-life 30 days, so that taste can change, with a tenth that lasts, so that old favourites are not unknown.
            const auto fade = static_cast<float>(0.1 + 0.9 * std::exp2(-age / (30 * kDay)));
            // Bandit arms: how autoplay's and the mixes' picks of familiar, rare and new songs went.
            if (!p.chosen && (good >= 1 || bad >= 1)) (good >= 1 ? arms[arm(s)].first : arms[arm(s)].second) += fade;
            s.good += good * fade, s.bad += bad * fade;
            s.all_good += good, s.all_bad += bad;
            ++s.plays;
            s.finishes += p.end == PlayEnd::finished;
            if (good > 0 && age <= 30 * kDay) ++s.month;
            if (heard > 5 || p.end == PlayEnd::finished) s.last = std::max(s.last, now - age);
        }
        // A heart is a lasting statement, worth four finished plays.
        for (Song& s : songs)
            if (s.liked) s.good += 4, s.all_good += 4;

        std::vector<std::pair<float, float>> by_artist(static_cast<std::size_t>(artists));
        for (const Song& s : songs)
            if (s.artist >= 0) {
                auto& a = by_artist[static_cast<std::size_t>(s.artist)];
                a.first += std::min(s.good, 4.0F), a.second += std::min(s.bad, 4.0F);
            }
        for (std::size_t i = 0; i < songs.size(); ++i)
            if (songs[i].good + songs[i].bad > 0.1F) loved.push_back(static_cast<int>(i));
        const auto own = [](const Song& s) { return (s.good - s.bad) / (s.good + s.bad + 2); };  // -1..1
        std::sort(loved.begin(), loved.end(), [&](int a, int b) {
            const float x = std::abs(own(song(a))), y = std::abs(own(song(b)));
            return x != y ? x > y : a < b;
        });
        // shortcut: only the 200 clearest songs colour others, raise it if taste seems blind in very mixed libraries
        if (loved.size() > 200) loved.resize(200);

        for (std::size_t i = 0; i < songs.size(); ++i) {
            Song& s = songs[i];
            float artist = 0, sound = 0, weight = 0.5F;
            if (s.artist >= 0) {
                const auto& a = by_artist[static_cast<std::size_t>(s.artist)];
                const float g = std::max(0.0F, a.first - std::min(s.good, 4.0F)), b = std::max(0.0F, a.second - std::min(s.bad, 4.0F));
                artist = (g - b) / (g + b + 4);
            }
            if (s.analysed)
                for (const int k : loved) {
                    const Song& o = song(k);
                    if (!o.analysed || &o == &s) continue;
                    const float near = std::exp(-2 * square_distance(s.at, o.at));
                    sound += near * own(o);
                    weight += near;
                }
            s.expected = 0.5F + 0.25F * (artist + sound / weight);
            s.taste = std::clamp((s.good + 2 * s.expected) / (s.good + s.bad + 2), 0.0F, 1.0F);
        }
    }

    // Item-to-item co-occurrence from the user's own sessions (a gap of 30 minutes or more ends one): each kept play
    // pairs with the next three, the nearer the more. Strength is positive PMI, shrunk while the pair is rare.
    // O(plays) time; memory: the pair counts, then at most kTogether per song.
    void sessions(const std::vector<Play>& plays) {
        constexpr std::size_t kTogether = 20, kAhead = 3;
        together.assign(songs.size(), {});
        std::unordered_map<std::uint64_t, float> pairs;
        std::vector<float> single(songs.size());
        double total = 0;
        std::vector<int> session;
        double end = -1e18;
        const auto close = [&] {
            for (std::size_t a = 0; a < session.size(); ++a)
                for (std::size_t b = a + 1; b < std::min(session.size(), a + 1 + kAhead); ++b) {
                    const int x = std::min(session[a], session[b]), y = std::max(session[a], session[b]);
                    if (x == y) continue;
                    const float w = 1 / static_cast<float>(b - a);
                    pairs[static_cast<std::uint64_t>(x) << 32 | static_cast<std::uint32_t>(y)] += w;
                    single[static_cast<std::size_t>(x)] += w, single[static_cast<std::size_t>(y)] += w, total += w;
                }
            session.clear();
        };
        std::vector<const Play*> by_time;  // the library gives them oldest first, but nothing here depends on it
        for (const Play& p : plays) by_time.push_back(&p);
        std::stable_sort(by_time.begin(), by_time.end(), [](const Play* a, const Play* b) { return a->started_at < b->started_at; });
        // shortcut: only the last 100,000 plays count, plenty for one person; raise it if history is kept for decades
        for (std::size_t k = by_time.size() > 100000 ? by_time.size() - 100000 : 0; k < by_time.size(); ++k) {
            const Play& p = *by_time[k];
            const double start = static_cast<double>(p.started_at), heard = std::isfinite(p.seconds) && p.seconds > 0 ? p.seconds : 0;
            if (start - end >= 1800) close();
            end = std::max(end, start + heard);
            const int i = find(p.track);
            // A skip within 30 s says the two do not go together; stopped plays say nothing either way.
            if (i >= 0 && (p.end == PlayEnd::finished || (p.end == PlayEnd::skipped && heard >= 30))) session.push_back(i);
        }
        close();
        for (const auto& [key, w] : pairs) {
            const auto x = static_cast<int>(key >> 32), y = static_cast<int>(key & 0xFFFFFFFFU);
            const double pmi = std::log(4 * w * total / (static_cast<double>(single[static_cast<std::size_t>(x)]) * single[static_cast<std::size_t>(y)]));
            if (pmi <= 0) continue;
            const auto strength = static_cast<float>((1 - std::exp(-pmi)) * w / (w + 1));
            together[static_cast<std::size_t>(x)].emplace_back(y, strength);
            together[static_cast<std::size_t>(y)].emplace_back(x, strength);
        }
        for (auto& t : together) {
            std::sort(t.begin(), t.end(), [](const auto& a, const auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
            if (t.size() > kTogether) t.resize(kTogether), t.shrink_to_fit();
        }
    }

    float with(int a, int b) const {  // 0..1, how often the user plays these two together
        for (const auto& [o, w] : together[static_cast<std::size_t>(a)])
            if (o == b) return w;
        return 0;
    }
    float with(const Song& a, const Song& b) const { return with(static_cast<int>(&a - songs.data()), static_cast<int>(&b - songs.data())); }

    static float sound_match(const Song& a, const Song& b) { return std::exp(-square_distance(a.at, b.at)); }

    // 0..1
    float match(const Song& a, const Song& b) const {
        float tags = 0.1F;
        if (a.artist >= 0 && a.artist == b.artist) tags += 0.45F;
        if (a.genre >= 0 && a.genre == b.genre) tags += 0.35F;
        if (a.tag.year > 0 && b.tag.year > 0 && std::abs(a.tag.year - b.tag.year) <= 5) tags += 0.1F;
        if (!a.analysed || !b.analysed) return 0.6F * tags;  // less certain than a measured likeness
        return 0.7F * sound_match(a, b) + 0.1F * tempo_match(a.sound.bpm, b.sound.bpm) + 0.08F * key_match(a.sound.key, b.sound.key) + 0.12F * tags;
    }

    // Only says what holds for this song; `to` may be null.
    std::string reason(const Song& s, const Song* to) const {
        if (to == &s) to = nullptr;
        if (to && with(s, *to) >= 0.3F) return "you often play it with " + to->tag.title;
        if (to && s.analysed && to->analysed && sound_match(s, *to) >= 0.5F) return "similar sound to " + to->tag.title;
        if (s.finishes >= 3 && s.finishes >= 0.7 * s.plays) return "you finish this one often";
        if (s.liked) return "you like this song";
        if (to && s.artist >= 0 && s.artist == to->artist) return "also by " + s.tag.artist;
        if (to && s.analysed && to->analysed && s.sound.bpm > 0 && std::abs(s.sound.bpm - to->sound.bpm) < 0.03F * s.sound.bpm)
            return "same tempo as " + to->tag.title;
        if (to && s.analysed && to->analysed && s.sound.key >= 0 && to->sound.key >= 0 && key_match(s.sound.key, to->sound.key) >= 0.8F)
            return "its key goes well with " + to->tag.title;
        if (to && s.genre >= 0 && s.genre == to->genre) return "also " + s.tag.genre;
        if (s.plays == 0) return "not played yet";
        if (s.finishes > 0) return "you have finished this one before";
        return "from your library";
    }

    float tiredness(const Song& s) const {  // just heard: 1, a week ago: little
        return static_cast<float>(std::exp(-std::max(0.0, now - s.last) / (2 * kDay)));
    }

    struct Scored {
        int song = 0;
        float base = 0;
    };

    // The best candidates, but no artist may fill the pool alone as long as there are others.
    std::vector<Scored> pool(std::vector<Scored> all, std::size_t size) const {
        const auto better = [](const Scored& a, const Scored& b) { return a.base != b.base ? a.base > b.base : a.song < b.song; };
        if (all.size() <= size) {
            std::sort(all.begin(), all.end(), better);
            return all;
        }
        const std::size_t wide = std::min(all.size(), 8 * size);
        std::partial_sort(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(wide), all.end(), better);
        std::vector<Scored> in, spare;
        std::unordered_map<int, std::size_t> count;
        for (std::size_t i = 0; i < wide && in.size() < size; ++i) {
            const int a = song(all[i].song).artist;
            (a < 0 || count[a]++ < size / 8 + 1 ? in : spare).push_back(all[i]);
        }
        // All of one artist at the top: let the best of the others in, wherever they rank.
        for (std::size_t i = wide, seen = 0; i < all.size() && count.size() < 4 && seen < size; ++i)
            if (const int a = song(all[i].song).artist; a < 0 || count[a]++ < 4) in.push_back(all[i]), ++seen;
        for (std::size_t i = 0; i < spare.size() && in.size() < size; ++i) in.push_back(spare[i]);
        return in;
    }

    // Takes songs one by one: base score, a smooth step from the song before, not too much of the same, artists apart.
    std::vector<Scored> choose(std::vector<Scored> from, std::size_t n, std::vector<int> before, float flow, std::uint64_t seed) const {
        std::vector<Scored> out;
        while (out.size() < n && !from.empty()) {
            const std::size_t have = before.size();
            const auto back = [&](std::size_t k) -> const Song& { return song(before[have - k]); };
            std::size_t best = 0;
            float best_rank = -1e9F, best_score = 0;
            // Thompson sampling: draw a likely completion rate for familiar, rare and new songs from what happened
            // to such picks before, and lean this step towards the best draw. Untried arms draw widely, so they get tried.
            std::size_t lean = 0;
            {
                std::mt19937_64 rng(scramble(seed + 77) + have);
                float top = -1;
                for (std::size_t a = 0; a < arms.size(); ++a) {
                    const float x = std::gamma_distribution<float>(1 + arms[a].first)(rng), y = std::gamma_distribution<float>(1 + arms[a].second)(rng);
                    if (const float theta = x / std::max(x + y, 1e-30F); theta > top) top = theta, lean = a;
                }
            }
            for (std::size_t i = 0; i < from.size(); ++i) {
                const Song& s = song(from[i].song);
                float score = from[i].base, rank = 0;
                if (have > 0) {
                    const float m = match(s, back(1)), step = m + with(s, back(1)) * (1 - m);
                    if (flow > 0) score = (1 - flow) * score + flow * step;
                    float same = step;
                    for (std::size_t k = 2; k <= std::min<std::size_t>(have, 4); ++k) same = std::max(same, match(s, back(k)));
                    rank -= 0.12F * same;
                    if (s.artist >= 0)
                        for (std::size_t k = 1; k <= std::min<std::size_t>(have, 5); ++k)
                            if (s.artist == back(k).artist) rank -= k <= 2 ? 2 : 0.3F / static_cast<float>(k);
                }
                rank += score + 0.08F * chance(seed, static_cast<std::uint64_t>(s.tag.id), have);
                if (arm(s) == lean && s.taste >= 0.45F) rank += 0.15F;  // a pool of songs not turned down
                if (rank > best_rank) best = i, best_rank = rank, best_score = score;
            }
            out.push_back({from[best].song, std::clamp(best_score, 0.0F, 1.0F)});
            before.push_back(from[best].song);
            from[best] = from.back();
            from.pop_back();
        }
        return out;
    }

    std::vector<Pick> explain(const std::vector<Scored>& chosen, int before) const {
        std::vector<Pick> out;
        for (const Scored& c : chosen) {
            out.push_back({song(c.song).tag.id, c.base, reason(song(c.song), before >= 0 ? &song(before) : nullptr)});
            before = c.song;
        }
        return out;
    }

    // k-means over the analysed songs; the rest is grouped by genre, or by artist without one.
    std::vector<std::vector<int>> groups(std::size_t k) const {
        std::vector<int> in;
        std::vector<std::vector<int>> out;
        std::unordered_map<int, std::size_t> by_tag;
        for (std::size_t i = 0; i < songs.size(); ++i) {
            const Song& s = songs[i];
            if (s.analysed) {
                in.push_back(static_cast<int>(i));
                continue;
            }
            const int tag = s.genre >= 0 ? 2 * s.genre : s.artist >= 0 ? 2 * s.artist + 1 : -1;
            const auto [it, added] = by_tag.try_emplace(tag, out.size());
            if (added) out.emplace_back();
            out[it->second].push_back(static_cast<int>(i));
        }
        if (in.empty()) return out;
        k = std::min(k, in.size());
        // Always the same start, so the groups stay put from day to day; k-means++ spreads the centres.
        std::vector<Point> centre{song(in[0]).at};
        std::vector<float> gap(in.size(), 1e9F);
        while (centre.size() < k) {
            double sum = 0;
            for (std::size_t i = 0; i < in.size(); ++i) sum += gap[i] = std::min(gap[i], square_distance(song(in[i]).at, centre.back()));
            if (sum <= 0) break;  // fewer different songs than groups
            double left = chance(5, centre.size()) * sum;
            std::size_t pick = 0;
            while (pick + 1 < in.size() && (left -= gap[pick]) > 0) ++pick;
            centre.push_back(song(in[pick]).at);
        }
        std::vector<std::size_t> home(in.size());
        for (int round = 0; round < 12; ++round) {
            bool moved = round == 0;
            for (std::size_t i = 0; i < in.size(); ++i) {
                std::size_t best = 0;
                float d = 1e9F;
                for (std::size_t c = 0; c < centre.size(); ++c)
                    if (const float e = square_distance(song(in[i]).at, centre[c]); e < d) d = e, best = c;
                moved |= home[i] != best;
                home[i] = best;
            }
            if (!moved) break;
            std::vector<Point> sum(centre.size());
            std::vector<float> n(centre.size());
            for (std::size_t i = 0; i < in.size(); ++i) {
                ++n[home[i]];
                for (std::size_t d = 0; d < kDim; ++d) sum[home[i]][d] += song(in[i]).at[d];
            }
            for (std::size_t c = 0; c < centre.size(); ++c)
                if (n[c] > 0)
                    for (std::size_t d = 0; d < kDim; ++d) centre[c][d] = sum[c][d] / n[c];
        }
        const std::size_t first = out.size();
        out.resize(first + centre.size());
        for (std::size_t i = 0; i < in.size(); ++i) out[first + home[i]].push_back(in[i]);
        std::erase_if(out, [](const auto& g) { return g.empty(); });
        return out;
    }

    std::string mix_name(const std::vector<Scored>& picks) const {
        double energy = 0, analysed = 0;
        std::unordered_map<int, int> count;
        for (const Scored& p : picks) {
            const Song& s = song(p.song);
            if (s.artist >= 0) ++count[s.artist];
            if (s.analysed) energy += s.sound.energy, ++analysed;
        }
        std::string mood = "Mix";
        if (analysed > 0) {
            const double off = energy / analysed - energy_mean;
            if (off < -0.4 * energy_sd) mood = "Calm";
            else if (off > 0.4 * energy_sd) mood = "Energetic";
        } else if (const int g = song(picks[0].song).genre; g >= 0 && std::all_of(picks.begin(), picks.end(), [&](const Scored& p) { return song(p.song).genre == g; })) {
            mood = song(picks[0].song).tag.genre;
        }
        std::vector<std::pair<int, std::string>> names;
        for (const Scored& p : picks)  // in the order of the mix, so that ties do not depend on the hash map
            if (const int a = song(p.song).artist; a >= 0 && count[a] > 0) names.emplace_back(std::exchange(count[a], 0), song(p.song).tag.artist);
        std::stable_sort(names.begin(), names.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        if (names.empty()) return mood;
        if (names.size() == 1) return mood + ": " + names[0].second;
        return mood + ": " + names[0].second + (names.size() == 2 ? " and " : ", ") + names[1].second + (names.size() > 2 ? " and more" : "");
    }
};

Recommender::Recommender(std::vector<Track> tracks, std::unordered_map<TrackId, Features> features, std::vector<Play> plays,
                         std::unordered_set<TrackId> liked, std::int64_t now)
    : d_(std::make_unique<Impl>()) {
    d_->now = static_cast<double>(now);
    std::unordered_map<std::string, int> artists, albums, genres;
    const auto number = [](std::unordered_map<std::string, int>& m, const std::string& name) {
        return name.empty() ? -1 : m.try_emplace(fold(name), static_cast<int>(m.size())).first->second;
    };
    d_->songs.reserve(tracks.size());
    for (Track& t : tracks) {
        if (!d_->index.try_emplace(t.id, static_cast<int>(d_->songs.size())).second) continue;
        Song s;
        if (const auto it = features.find(t.id); it != features.end()) s.sound = it->second, s.analysed = true;
        s.liked = liked.contains(t.id);
        s.artist = number(artists, t.artist);
        s.album = number(albums, t.album.empty() ? "" : t.album + '\n' + (t.album_artist.empty() ? t.artist : t.album_artist));
        s.genre = number(genres, t.genre);
        s.tag = std::move(t);
        d_->songs.push_back(std::move(s));
    }
    d_->artists = static_cast<int>(artists.size());
    d_->place();
    d_->learn(plays);
    d_->sessions(plays);
}
Recommender::~Recommender() = default;
Recommender::Recommender(Recommender&&) noexcept = default;
Recommender& Recommender::operator=(Recommender&&) noexcept = default;

float Recommender::taste(TrackId id) const {
    const int i = d_->find(id);
    return i < 0 ? 0.5F : d_->song(i).taste;
}

std::vector<Pick> Recommender::similar(TrackId to, std::size_t n) const {
    const int center = d_->find(to);
    if (center < 0) return {};
    std::vector<Pick> out;
    for (const Song& s : d_->songs)
        if (s.tag.id != to) {
            const float m = d_->match(s, d_->song(center));
            out.push_back({s.tag.id, m + d_->with(s, d_->song(center)) * (1 - m), {}});
        }
    n = std::min(n, out.size());
    std::partial_sort(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(n), out.end(),
                      [](const Pick& a, const Pick& b) { return a.score != b.score ? a.score > b.score : a.track < b.track; });
    out.resize(n);
    for (Pick& p : out) p.reason = d_->reason(d_->song(d_->find(p.track)), &d_->song(center));
    return out;
}

std::vector<Pick> Recommender::radio(const std::vector<TrackId>& recent, std::size_t n, std::uint64_t seed) const {
    std::vector<char> used(d_->songs.size());
    std::vector<int> before;
    for (const TrackId id : recent)
        if (const int i = d_->find(id); i >= 0) {
            used[static_cast<std::size_t>(i)] = 1;
            before.push_back(i);
        }
    const int playing = before.empty() ? -1 : before.back();
    std::vector<Impl::Scored> out;
    while (out.size() < n) {
        // What this stretch should sound like: the last songs, the latest most.
        std::vector<Impl::Scored> all;
        const std::size_t have = before.size(), around = std::min<std::size_t>(have, 3);
        std::vector<float> with(d_->songs.size());  // played in the same sessions as the last songs
        for (std::size_t k = 1; k <= around; ++k)
            for (const auto& [o, w] : d_->together[static_cast<std::size_t>(before[have - k])]) with[static_cast<std::size_t>(o)] += w / static_cast<float>(k);
        for (std::size_t i = 0; i < d_->songs.size(); ++i) {
            if (used[i]) continue;
            const Song& s = d_->songs[i];
            float near = 0, weight = 0;
            for (std::size_t k = 1; k <= around; ++k) {
                near += d_->match(s, d_->song(before[have - k])) / static_cast<float>(k);
                weight += 1 / static_cast<float>(k);
            }
            near = weight > 0 ? near / weight : 0.5F;
            if (weight > 0) near += std::min(1.0F, with[i] / weight) * (1 - near);  // no history: sound and tags alone
            // The noise lets different seeds bring different songs into the pool.
            const float base = 0.45F * near + 0.55F * s.taste - 0.25F * d_->tiredness(s) + 0.06F * chance(seed, static_cast<std::uint64_t>(s.tag.id), have);
            all.push_back({static_cast<int>(i), base});
        }
        if (all.empty()) break;
        const auto part = d_->choose(d_->pool(std::move(all), 300), std::min<std::size_t>(50, n - out.size()), before, 0.35F, seed);
        for (const auto& c : part) {
            used[static_cast<std::size_t>(c.song)] = 1;
            before.push_back(c.song);
            out.push_back(c);
        }
    }
    return d_->explain(out, playing);
}

std::vector<Mix> Recommender::daily_mixes(std::size_t count, std::size_t songs, std::uint64_t day) const {
    if (count == 0 || songs == 0 || d_->songs.empty()) return {};
    // Groups big enough to bring something else tomorrow, as far as the library allows.
    const std::size_t k = std::clamp<std::size_t>(d_->songs.size() / std::max<std::size_t>(4, songs * 3 / 2), 1, std::min<std::size_t>(24, 2 * count));
    auto groups = d_->groups(k);
    std::vector<std::pair<double, std::size_t>> order;
    for (std::size_t g = 0; g < groups.size(); ++g) {
        double love = 0;
        for (const int i : groups[g]) love += std::max(0.0F, d_->song(i).taste - 0.5F);
        // Most loved first; small groups make poor mixes; the day changes the order a little.
        const double full = std::min(1.0, static_cast<double>(groups[g].size()) / static_cast<double>(songs));
        order.emplace_back((1 + love) * full * (0.8 + 0.4 * chance(day, 31, g)), g);
    }
    std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
    std::vector<Mix> out;
    for (const auto& [rank, g] : order) {
        if (out.size() == count) break;
        if (!out.empty() && groups[g].size() < std::min<std::size_t>(4, songs)) continue;
        std::vector<Impl::Scored> all;
        for (const int i : groups[g]) {
            const Song& s = d_->song(i);
            all.push_back({i, 0.8F * s.taste - 0.15F * d_->tiredness(s) + 0.3F * chance(day, static_cast<std::uint64_t>(s.tag.id))});
        }
        const auto chosen = d_->choose(d_->pool(std::move(all), std::max<std::size_t>(200, 2 * songs)), songs, {}, 0.2F, day);
        out.push_back({d_->mix_name(chosen), d_->explain(chosen, -1)});
    }
    return out;
}

std::vector<Pick> Recommender::on_repeat(std::size_t n) const {
    std::vector<Pick> out;
    int most = 0;
    for (const Song& s : d_->songs) most = std::max(most, s.month);
    for (const Song& s : d_->songs)
        if (s.month > 0)
            out.push_back({s.tag.id, static_cast<float>(s.month) / static_cast<float>(most),
                           "played " + std::to_string(s.month) + (s.month == 1 ? " time" : " times") + " in the last 30 days"});
    std::sort(out.begin(), out.end(), [&](const Pick& a, const Pick& b) {
        if (a.score != b.score) return a.score > b.score;
        const double x = d_->song(d_->find(a.track)).last, y = d_->song(d_->find(b.track)).last;
        return x != y ? x > y : a.track < b.track;
    });
    out.resize(std::min(n, out.size()));
    return out;
}

std::vector<Pick> Recommender::rediscover(std::size_t n) const {
    std::vector<Pick> out;
    for (const Song& s : d_->songs) {
        const double days = (d_->now - s.last) / kDay;
        const float net = s.all_good - s.all_bad;
        // Never heard here (liked before the history began) is not "not for 60 days".
        if (s.plays == 0 || days < 60 || days > 1e6 || net < 2) continue;
        const int months = static_cast<int>(days / 30.4);
        out.push_back({s.tag.id, net / (net + 3), "not heard for " + std::to_string(months) + " months" + (s.liked ? ", and you like it" : "")});
        if (months < 2) out.back().reason = "not heard for 2 months";  // 60 days
    }
    n = std::min(n, out.size());
    std::partial_sort(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(n), out.end(),
                      [](const Pick& a, const Pick& b) { return a.score != b.score ? a.score > b.score : a.track < b.track; });
    out.resize(n);
    return out;
}

std::vector<Pick> Recommender::discover(std::size_t n, std::uint64_t week) const {
    std::vector<Impl::Scored> all;
    for (std::size_t i = 0; i < d_->songs.size(); ++i) {
        const Song& s = d_->songs[i];
        if (s.plays > 1 || s.liked || s.bad > 0.5F) continue;
        // `expected` moves between 0.25 and 0.75; stretch it, so that taste outweighs the weekly noise.
        all.push_back({static_cast<int>(i), std::clamp(2 * s.expected - 0.5F, 0.0F, 1.0F) * 0.85F + 0.15F * chance(week, static_cast<std::uint64_t>(s.tag.id))});
    }
    const auto chosen = d_->choose(d_->pool(std::move(all), std::max<std::size_t>(300, 4 * std::min<std::size_t>(n, 1000))), n, {}, 0, week);
    std::vector<Pick> out;
    for (const auto& c : chosen) {
        const Song& s = d_->song(c.song);
        const Song* like = nullptr;  // the well-liked song that sounds most like it
        float best = 0.5F;
        for (const int k : d_->loved) {
            const Song& o = d_->song(k);
            if (o.taste < 0.6F || !o.analysed || !s.analysed) continue;
            if (const float m = Impl::sound_match(s, o); m > best) best = m, like = &o;
        }
        if (!like && s.artist >= 0)
            for (const int k : d_->loved)
                if (d_->song(k).taste >= 0.6F && d_->song(k).artist == s.artist) {
                    like = &d_->song(k);
                    break;
                }
        out.push_back({s.tag.id, c.base, like ? d_->reason(s, like) : s.plays == 0 ? "not played yet" : "played only once"});
    }
    return out;
}

std::vector<std::size_t> spread(const std::vector<int>& group, const std::vector<int>& inner, std::uint64_t seed) {
    const std::size_t n = group.size();
    std::uint64_t state = scramble(seed);
    std::vector<std::size_t> by(n);
    std::iota(by.begin(), by.end(), 0);
    std::stable_sort(by.begin(), by.end(), [&](std::size_t a, std::size_t b) { return group[a] < group[b]; });
    std::vector<std::pair<double, std::size_t>> place;
    place.reserve(n);
    for (std::size_t first = 0; first < n;) {
        std::size_t end = first + 1;
        if (group[by[first]] >= 0)
            while (end < n && group[by[end]] == group[by[first]]) ++end;
        std::vector<std::size_t> members(by.begin() + static_cast<std::ptrdiff_t>(first), by.begin() + static_cast<std::ptrdiff_t>(end));
        if (!inner.empty() && members.size() > 1) {
            std::vector<int> keys;
            for (const std::size_t m : members) keys.push_back(inner[m]);
            const auto order = spread(keys, {}, state++);
            std::vector<std::size_t> sorted;
            for (const std::size_t o : order) sorted.push_back(members[o]);
            members = std::move(sorted);
        } else {
            for (std::size_t i = members.size(); i > 1; --i) std::swap(members[i - 1], members[scramble(state++) % i]);
        }
        const auto k = static_cast<double>(members.size());
        const double start = uniform(state);
        for (std::size_t j = 0; j < members.size(); ++j)  // jitter: a tenth of the spacing either way
            place.emplace_back((static_cast<double>(j) + start + 0.2 * (uniform(state) - 0.5)) / k, members[j]);
        first = end;
    }
    std::sort(place.begin(), place.end());
    std::vector<std::size_t> out;
    out.reserve(n);
    for (const auto& p : place) out.push_back(p.second);
    return out;
}

std::vector<TrackId> Recommender::smart_shuffle(const std::vector<TrackId>& tracks, std::uint64_t seed) const {
    // A balanced spread first, then a short look ahead in it for smooth steps in sound and to keep one artist apart.
    std::vector<std::pair<TrackId, int>> left;  // unknown ids (-1) and repeated ones are kept, it is the caller's list
    std::vector<int> remaining(static_cast<std::size_t>(d_->artists)), artists, albums;
    for (const TrackId id : tracks) {
        const int i = d_->find(id);
        left.emplace_back(id, i);
        artists.push_back(i < 0 ? -1 : d_->song(i).artist);
        albums.push_back(i < 0 ? -1 : d_->song(i).album);
        if (artists.back() >= 0) ++remaining[static_cast<std::size_t>(artists.back())];
    }
    {
        const auto order = spread(artists, albums, seed);
        std::vector<std::pair<TrackId, int>> spread_out;
        for (const std::size_t o : order) spread_out.push_back(left[o]);
        left = std::move(spread_out);
    }

    const auto artist = [&](const std::pair<TrackId, int>& t) { return t.second < 0 ? -1 : d_->song(t.second).artist; };
    const std::size_t n = left.size();
    int top = remaining.empty() ? 0 : *std::max_element(remaining.begin(), remaining.end());
    std::vector<TrackId> out;
    std::vector<int> before;
    for (std::size_t head = 0, waited = 0; head < n; ++head) {
        const std::size_t count = n - head;
        // An artist with half of what is left must come now, or the songs will clump at the end.
        int due = -1;
        if (!remaining.empty() && 2 * static_cast<std::size_t>(top) >= count) {
            const auto it = std::max_element(remaining.begin(), remaining.end());
            top = *it;
            if (2 * static_cast<std::size_t>(top) > count) due = static_cast<int>(it - remaining.begin());
        }
        const int last = out.empty() ? -1 : before.back() < 0 ? -1 : d_->song(before.back()).artist;
        std::size_t best = head;
        float best_rank = -1e9F;
        for (std::size_t i = head; i < std::min(n, head + 8); ++i) {
            const int a = artist(left[i]);
            // Later in the spread costs a little; the first one may not wait for ever.
            float rank = (due >= 0 && a == due ? 5 : 0) - 0.1F * static_cast<float>(i - head) + (i == head && waited >= 8 ? 3 : 0);
            if (left[i].second >= 0) {
                const Song& s = d_->song(left[i].second);
                for (std::size_t k = 1; k <= std::min<std::size_t>(before.size(), 5); ++k) {
                    const int b = before[before.size() - k];
                    if (b < 0) continue;
                    if (a >= 0 && a == d_->song(b).artist) rank -= k == 1 ? 20 : 1 / static_cast<float>(k);
                    if (s.album >= 0 && s.album == d_->song(b).album) rank -= 0.6F / static_cast<float>(k);
                    if (k == 1) rank += 0.5F * d_->match(s, d_->song(b));
                }
            }
            if (rank > best_rank) best_rank = rank, best = i;
        }
        if (best_rank < -5 || (due >= 0 && due != last && artist(left[best]) != due))
            for (std::size_t i = head; i < n; ++i)  // none of those would do: search
                if (const int a = artist(left[i]); due >= 0 && due != last ? a == due : a < 0 || a != last) {
                    best = i;
                    break;
                }
        if (const int a = artist(left[best]); a >= 0) --remaining[static_cast<std::size_t>(a)];
        out.push_back(left[best].first);
        before.push_back(left[best].second);
        waited = best == head ? 0 : waited + 1;
        std::rotate(left.begin() + static_cast<std::ptrdiff_t>(head), left.begin() + static_cast<std::ptrdiff_t>(best),
                    left.begin() + static_cast<std::ptrdiff_t>(best) + 1);
    }
    return out;
}

}  // namespace offbeat
