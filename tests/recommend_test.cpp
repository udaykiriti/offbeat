// Behaviour on made-up libraries: what goes up, what goes down, what may never happen.
#include "recommend/recommend.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <map>
#include <random>
#include <set>

using namespace offbeat;

namespace {

constexpr std::int64_t kNow = 1'800'000'000, kDay = 86400;

struct Library {
    std::vector<Track> tracks;
    std::unordered_map<TrackId, Features> features;
    std::vector<Play> plays;
    std::unordered_set<TrackId> liked;
    Recommender make() const { return {tracks, features, plays, liked, kNow}; }
    void play(TrackId id, PlayEnd end, double days_ago, int times = 1, double seconds = -1, bool chosen = false) {
        for (int i = 0; i < times; ++i)
            plays.push_back({id, kNow - static_cast<std::int64_t>((days_ago + i * 0.1) * kDay), seconds >= 0 ? seconds : end == PlayEnd::finished ? 200.0 : 10.0, end, chosen});
    }
    const Track& track(TrackId id) const { return tracks[static_cast<std::size_t>(id - 1)]; }
};

// Song id belongs to sound group (id - 1) % groups and to artist (id - 1) % artists.
Library make(int songs, int artists, int groups, bool analysed = true) {
    Library l;
    std::mt19937 rng(7);
    std::normal_distribution<float> noise;
    std::vector<std::array<float, Features::kTimbre>> centre(static_cast<std::size_t>(groups));
    for (auto& c : centre)
        for (float& v : c) v = 3 * noise(rng);
    for (int i = 0; i < songs; ++i) {
        Track t;
        t.id = i + 1;
        t.title = "Song " + std::to_string(t.id);
        t.artist = "Artist " + std::to_string(i % artists);
        t.album = "Album " + std::to_string(i % (3 * artists));
        t.duration = 200;
        l.tracks.push_back(t);
        if (!analysed) continue;
        const int g = i % groups;
        Features f;
        for (std::size_t k = 0; k < f.timbre.size(); ++k) f.timbre[k] = centre[static_cast<std::size_t>(g)][k] + 0.5F * noise(rng);
        f.energy = std::clamp(static_cast<float>(g + 1) / static_cast<float>(groups + 1) + 0.03F * noise(rng), 0.0F, 1.0F);
        f.brightness = 1000 + 300.0F * static_cast<float>(g) + 50 * noise(rng);
        f.loudness = -12 + noise(rng);
        f.onset_rate = 3 + 0.3F * noise(rng);
        f.bpm = 90 + 10.0F * static_cast<float>(i % 6);
        f.key = i % 24;
        l.features[t.id] = f;
    }
    return l;
}

std::vector<TrackId> ids(const std::vector<Pick>& picks) {
    std::vector<TrackId> r;
    for (const Pick& p : picks) r.push_back(p.track);
    return r;
}

std::size_t rank(const std::vector<Pick>& picks, TrackId id) {
    return static_cast<std::size_t>(std::find_if(picks.begin(), picks.end(), [&](const Pick& p) { return p.track == id; }) - picks.begin());
}

void check(const Library& l, const std::vector<Pick>& picks) {
    std::set<TrackId> seen;
    for (const Pick& p : picks) {
        assert(p.track >= 1 && p.track <= static_cast<TrackId>(l.tracks.size()) && seen.insert(p.track).second);
        assert(p.score >= 0 && p.score <= 1 && !p.reason.empty());
    }
}

int clumps(const Library& l, const std::vector<TrackId>& list) {
    int n = 0;
    for (std::size_t i = 1; i < list.size(); ++i) n += l.track(list[i]).artist == l.track(list[i - 1]).artist;
    return n;
}

void degenerate() {
    for (const int songs : {0, 1, 2, 5}) {
        for (const bool analysed : {true, false}) {
            Library l = make(songs, 1, 1, analysed);
            l.play(1, PlayEnd::finished, 3, 3);
            l.play(999, PlayEnd::finished, 3, 3);  // deleted since
            l.liked = {1, 998};
            const Recommender r = l.make();
            const auto n = static_cast<std::size_t>(songs);
            assert(r.similar(1, 10).size() == (n ? n - 1 : 0) && r.similar(999, 10).empty());
            assert(r.radio({}, 10, 1).size() == n && r.radio({1, 999}, 10, 1).size() == (n ? n - 1 : 0));
            assert(r.daily_mixes(3, 10, 1).size() == (n ? 1 : 0) && r.daily_mixes(0, 10, 1).empty() && r.daily_mixes(3, 0, 1).empty());
            for (const Mix& m : r.daily_mixes(3, 10, 1)) assert(!m.name.empty() && !m.picks.empty());
            assert(r.on_repeat(10).size() == (n ? 1 : 0) && r.rediscover(10).empty());
            check(l, r.discover(10, 1));
            assert(r.taste(999) == 0.5F);
            assert(r.smart_shuffle({}, 1).empty() && r.smart_shuffle({5, 5, 77}, 1).size() == 3);
        }
    }
    // Broken numbers from a database must not spread.
    Library l = make(50, 5, 2);
    l.features[3].timbre[4] = std::nanf("");
    l.features[4].energy = INFINITY;
    l.play(5, PlayEnd::skipped, -400, 1, -5);  // in the future
    l.plays.push_back({6, 0, std::nan(""), PlayEnd::skipped, false});
    l.tracks[6].duration = 0;
    l.play(7, PlayEnd::skipped, 1);
    const Recommender r = l.make();
    check(l, r.radio({3}, 49, 1));
    for (int id = 1; id <= 50; ++id) assert(std::isfinite(r.taste(id)));
}

void sound() {
    const Library l = make(400, 40, 4);
    const Recommender r = l.make();
    for (const TrackId to : {1, 2, 3, 4, 100}) {
        const auto s = r.similar(to, 50);
        check(l, s);
        assert(s.size() == 50 && rank(s, to) == 50);
        int same = 0;
        for (std::size_t i = 0; i < 50; ++i) {
            same += (s[i].track - to) % 4 == 0;
            assert(i == 0 || s[i].score <= s[i - 1].score);
            if (s[i].reason.starts_with("similar sound")) assert(s[i].reason == "similar sound to " + l.track(to).title && (s[i].track - to) % 4 == 0);
            if (s[i].reason.starts_with("also by")) assert(l.track(s[i].track).artist == l.track(to).artist);
        }
        assert(same >= 45);
    }
    // Only the tempo differs: double time is nearly the same, 1.4 times is not.
    Library t = make(3, 3, 1);
    for (int i = 1; i <= 3; ++i) t.features[i] = t.features[1];
    t.features[1].bpm = 80, t.features[2].bpm = 112, t.features[3].bpm = 160;
    assert(t.make().similar(1, 2)[0].track == 3);
    // Only the key differs: A minor goes with C major, F sharp does not.
    for (int i = 1; i <= 3; ++i) t.features[i].bpm = 120;
    t.features[1].key = 0, t.features[2].key = 6, t.features[3].key = 21;
    assert(t.make().similar(1, 2)[0].track == 3);
    // Without analysis the tags decide.
    const Library tags = make(40, 10, 1, false);
    const auto s = tags.make().similar(1, 3);
    for (const Pick& p : s) assert(tags.track(p.track).artist == "Artist 0" && p.reason == "also by Artist 0");
}

void taste() {
    Library l = make(400, 40, 4);
    const Recommender none = l.make();
    for (int id = 1; id <= 400; ++id) assert(none.taste(id) == 0.5F);
    l.play(1, PlayEnd::finished, 5, 5);
    l.play(2, PlayEnd::skipped, 5, 5);
    l.play(3, PlayEnd::skipped, 5);
    l.play(4, PlayEnd::finished, 5);
    l.play(8, PlayEnd::finished, 5, 1, -1, true);
    l.play(12, PlayEnd::finished, 900);
    l.play(16, PlayEnd::stopped, 5, 5);
    l.play(20, PlayEnd::finished, 5, 5);
    l.play(20, PlayEnd::skipped, 5);
    l.liked = {24};
    const Recommender r = l.make();
    assert(r.taste(1) > 0.7F && r.taste(2) < 0.3F);
    assert(r.taste(3) > 0.3F && r.taste(3) < 0.45F);  // one skip does not condemn
    assert(r.taste(20) > 0.6F);                        // nor does one spoil a favourite
    assert(r.taste(8) > r.taste(4) && r.taste(4) > r.taste(12));  // chosen over not, new over old
    assert(std::abs(r.taste(16) - none.taste(16)) < 0.15F && r.taste(24) > 0.7F);
    // It spreads to the same artist (41) and the same sound (5), only partly; not to other groups as much.
    assert(r.taste(41) > 0.52F && r.taste(41) < r.taste(1));
    assert(r.taste(5) > r.taste(6) + 0.05F);
}

void radio() {
    Library l = make(400, 40, 4);
    const std::vector<TrackId> recent{5, 9, 13, 1};
    const auto before = l.make().radio(recent, 400, 3);
    check(l, before);
    assert(before.size() == 396);
    for (const TrackId id : recent) assert(rank(before, id) == 396);
    assert(ids(before) == ids(l.make().radio(recent, 400, 3)) && ids(before) != ids(l.make().radio(recent, 400, 4)));

    const auto start = l.make().radio(recent, 30, 3);
    assert(clumps(l, ids(start)) == 0);
    int same = 0;
    for (const Pick& p : start) same += (p.track - 1) % 4 == 0;
    assert(same >= 20);  // stays with the sound of what is playing

    // Skipped songs sink, liked ones rise, for every seed.
    const TrackId up = 121, down = start[0].track;
    l.liked = {up};
    l.play(down, PlayEnd::skipped, 10, 4);
    const Recommender r = l.make();
    double up_before = 0, up_after = 0;
    for (std::uint64_t seed = 0; seed < 20; ++seed) {
        const auto list = r.radio(recent, 100, seed);
        assert(rank(list, down) >= 30);
        up_after += static_cast<double>(rank(list, up));
        up_before += static_cast<double>(rank(before, up));
    }
    assert(up_after / 20 < 15 && up_after < up_before);

    // Songs just heard wait, even if `recent` does not list them.
    Library h = make(100, 20, 1);
    h.play(50, PlayEnd::finished, 0.05, 1);
    assert(rank(h.make().radio({1}, 30, 1), 50) == 30);

    // One artist with most of the sound-alikes still does not clump, and the reasons are true.
    Library one = make(300, 60, 3);
    for (Track& t : one.tracks)
        if (t.id % 3 == 1) t.artist = "The Same";
    for (std::uint64_t seed = 0; seed < 10; ++seed) {
        const auto list = one.make().radio({1}, 40, seed);
        assert(clumps(one, ids(list)) == 0);
        TrackId last = 1;
        for (const Pick& p : list) {
            if (p.reason.starts_with("similar sound")) assert(p.reason == "similar sound to " + one.track(last).title && (p.track - last) % 3 == 0);
            if (p.reason.starts_with("also by")) assert(p.reason == "also by " + one.track(last).artist && one.track(p.track).artist == one.track(last).artist);
            last = p.track;
        }
    }
}

void shelves() {
    Library l = make(400, 40, 4);
    for (int id = 1; id <= 100; id += 4) l.play(id, PlayEnd::finished, 10, 3);         // group 0, loved
    for (int id = 2; id <= 100; id += 4) l.play(id, PlayEnd::skipped, 10, 2);          // group 1, not
    l.play(200, PlayEnd::finished, 3, 9);
    l.play(204, PlayEnd::skipped, 3, 20);
    l.play(208, PlayEnd::finished, 100, 5);
    l.play(212, PlayEnd::finished, 100, 5), l.play(212, PlayEnd::finished, 20);        // heard again since
    l.play(216, PlayEnd::skipped, 100, 5);
    const Recommender r = l.make();

    const auto repeat = r.on_repeat(5);
    check(l, repeat);
    assert(repeat[0].track == 200 && repeat[0].reason == "played 9 times in the last 30 days" && rank(r.on_repeat(400), 204) == r.on_repeat(400).size());
    const auto again = r.rediscover(10);
    assert(again.size() == 1 && again[0].track == 208 && again[0].reason == "not heard for 3 months");

    const auto fresh = r.discover(40, 1);
    check(l, fresh);
    int good = 0, bad = 0;
    for (const Pick& p : fresh) {
        assert(std::none_of(l.plays.begin(), l.plays.end(), [&](const Play& q) { return q.track == p.track; }));
        good += p.track % 4 == 1, bad += p.track % 4 == 2;
        if (p.reason.starts_with("similar sound to Song ")) assert((std::stol(p.reason.substr(22)) - p.track) % 4 == 0);
    }
    assert(fresh.size() == 40 && good >= 25 && bad <= 2 && clumps(l, ids(fresh)) == 0);
    assert(ids(fresh) == ids(r.discover(40, 1)) && ids(fresh) != ids(r.discover(40, 2)));

    const auto mixes = r.daily_mixes(4, 25, 11);
    assert(mixes.size() == 4);
    std::set<TrackId> all;
    std::set<std::string> names;
    for (const Mix& m : mixes) {
        check(l, m.picks);
        assert(m.picks.size() == 25 && names.insert(m.name).second && m.name.find("Artist ") != std::string::npos);
        std::map<TrackId, int> group;
        for (const Pick& p : m.picks) ++group[p.track % 4], assert(all.insert(p.track).second);
        assert(std::max_element(group.begin(), group.end(), [](auto a, auto b) { return a.second < b.second; })->second >= 23);  // one sound each
        assert(clumps(l, ids(m.picks)) <= 1);
        std::printf("mix: %s\n", m.name.c_str());
    }
    const auto same = r.daily_mixes(4, 25, 11), other = r.daily_mixes(4, 25, 12);
    for (std::size_t i = 0; i < 4; ++i) assert(same[i].name == mixes[i].name && ids(same[i].picks) == ids(mixes[i].picks));
    bool differs = false;
    for (std::size_t i = 0; i < 4; ++i) differs |= ids(other[i].picks) != ids(mixes[i].picks);
    assert(differs);

    // Not analysed yet: mixes by genre.
    Library tags = make(60, 12, 1, false);
    for (Track& t : tags.tracks) t.genre = t.id % 2 ? "Jazz" : "Punk";
    const auto by_genre = tags.make().daily_mixes(2, 10, 1);
    assert(by_genre.size() == 2 && by_genre[0].name.substr(0, 4) != by_genre[1].name.substr(0, 4));
}

void shuffle() {
    const Library l = make(400, 40, 4);
    const Recommender r = l.make();
    std::vector<TrackId> all;
    for (int i = 1; i <= 400; ++i) all.push_back(i);
    for (std::uint64_t seed = 0; seed < 20; ++seed) {
        auto s = r.smart_shuffle(all, seed);
        assert(clumps(l, s) == 0 && s == r.smart_shuffle(all, seed) && s != r.smart_shuffle(all, seed + 1));
        std::sort(s.begin(), s.end());
        assert(s == all);
    }
    // Half of the songs by one artist: every other place, the only way without clumps.
    Library half = make(101, 25, 4);
    for (Track& t : half.tracks)
        if (t.id % 2) t.artist = "The Same";
    const Recommender h = half.make();
    const std::vector<TrackId> list(all.begin(), all.begin() + 101);
    for (std::uint64_t seed = 0; seed < 20; ++seed) assert(clumps(half, h.smart_shuffle(list, seed)) == 0);
    const auto odd = r.smart_shuffle({3, 3, 1000, 4, 3}, 1);
    assert(std::multiset<TrackId>(odd.begin(), odd.end()) == std::multiset<TrackId>({3, 3, 3, 4, 1000}));
}


// How evenly each artist is spread: per artist with two songs or more, the smallest gap between its songs over the
// gap it would have if spread perfectly (list length / its songs), averaged. 1 is perfect, Fisher-Yates gets ~0.1.
double spread_score(const Library& l, const std::vector<TrackId>& list) {
    std::map<std::string, std::vector<std::size_t>> at;
    for (std::size_t i = 0; i < list.size(); ++i) at[l.track(list[i]).artist].push_back(i);
    double sum = 0;
    int n = 0;
    for (const auto& [artist, places] : at) {
        if (places.size() < 2) continue;
        std::size_t gap = list.size();
        for (std::size_t i = 1; i < places.size(); ++i) gap = std::min(gap, places[i] - places[i - 1]);
        sum += std::min(1.0, static_cast<double>(gap) * static_cast<double>(places.size()) / static_cast<double>(list.size())), ++n;
    }
    return n ? sum / n : 1;
}

// Artists of very different sizes, as in a real library: artist k has about 120 / (k + 1) songs.
Library skewed(int songs) {
    Library l = make(songs, 1, 6);
    std::mt19937 rng(11);
    std::vector<double> weight;
    for (int k = 0; k < 150; ++k) weight.push_back(1.0 / (k + 1));
    std::discrete_distribution<int> pick(weight.begin(), weight.end());
    for (Track& t : l.tracks) {
        const int a = pick(rng);
        t.artist = "Artist " + std::to_string(a);
        t.album = "Album " + std::to_string(a) + "." + std::to_string(rng() % 4);
    }
    return l;
}

void measure() {
    const Library l = skewed(2000);
    const Recommender r = l.make();
    std::vector<TrackId> all;
    for (const Track& t : l.tracks) all.push_back(t.id);
    double fy = 0, smart = 0;
    for (std::uint64_t seed = 0; seed < 20; ++seed) {
        auto f = all;
        std::shuffle(f.begin(), f.end(), std::mt19937_64(seed));
        fy += spread_score(l, f) / 20, smart += spread_score(l, r.smart_shuffle(all, seed)) / 20;
    }
    std::printf("shuffle spread (1 = even): Fisher-Yates %.3f, smart %.3f\n", fy, smart);
    assert(smart > 2 * fy);
}

void feedback() {
    Library l = make(400, 40, 4);
    l.play(10, PlayEnd::finished, 300, 10);
    l.play(10, PlayEnd::skipped, 3, 3);   // loved long ago, not any more
    l.play(14, PlayEnd::finished, 300, 10);  // loved long ago, not heard since
    l.tracks[17].duration = l.tracks[21].duration = 60;
    l.play(18, PlayEnd::skipped, 5, 2, 25);  // gone within 30 s
    l.play(22, PlayEnd::skipped, 5, 2, 35);
    l.play(26, PlayEnd::finished, 5, 1, -1, true), l.play(26, PlayEnd::finished, 4.9, 1, -1, true);  // again the same day
    l.play(30, PlayEnd::finished, 5, 1, -1, true), l.play(30, PlayEnd::finished, 3, 1, -1, true);
    const Recommender r = l.make();
    std::printf("taste: changed %.2f, old favourite %.2f\n", r.taste(10), r.taste(14));
    assert(r.taste(10) < 0.45F && r.taste(14) > 0.55F);
    assert(r.taste(18) < r.taste(22) && r.taste(26) > r.taste(30));
}

void together() {
    Library l = make(400, 40, 4);
    std::mt19937 rng(5);
    for (int day = 40; day >= 1; --day) {  // 302 sounds unlike 1, but is played right after it; other sessions between
        const std::int64_t at = kNow - (day + 4) * kDay;  // not just heard
        if (day <= 12) l.plays.push_back({1, at, 200, PlayEnd::finished, true}), l.plays.push_back({302, at + 210, 200, PlayEnd::finished, true});
        for (int k = 0; k < 3; ++k) l.plays.push_back({static_cast<TrackId>(2 + rng() % 299), at + 5000 + 210 * k, 200, PlayEnd::finished, true});
    }
    const Recommender r = l.make(), none = make(400, 40, 4).make();
    int first = 0;
    for (std::uint64_t seed = 0; seed < 10; ++seed) {
        const auto list = r.radio({1}, 10, seed);
        std::printf("sessions: seed %d, played-together song at %d\n", static_cast<int>(seed), static_cast<int>(rank(list, 302)));
        // In the list for every seed (without history it never is); the exact place moves with the random explore
        // draws, which differ between standard libraries.
        assert(rank(list, 302) < 10 && (rank(list, 302) > 0 || list[0].reason == "you often play it with Song 1"));
        first += rank(list, 302) == 0;
        assert(rank(none.radio({1}, 10, seed), 302) == 10);
    }
    std::printf("sessions: played-together song first in radio for %d of 10 seeds, without history never\n", first);
    assert(first >= 3 && rank(r.similar(1, 5), 302) < 5 && rank(none.similar(1, 5), 302) == 5);
}

void bandit() {
    // The same sixty first plays: picked by the user, or by autoplay and finished. Only the second says
    // autoplay's new songs work, so autoplay brings more new ones.
    Library chosen = make(400, 40, 4), autoplay = make(400, 40, 4);
    for (int id = 1; id <= 60; ++id) chosen.play(id, PlayEnd::finished, 3, 1, -1, true), autoplay.play(id, PlayEnd::finished, 3, 1, -1, false);
    const auto fresh = [](const Library& l) {
        const Recommender r = l.make();
        int n = 0;
        for (std::uint64_t seed = 0; seed < 10; ++seed)
            for (const Pick& p : r.radio({200}, 30, seed)) n += p.track > 60;
        return n;
    };
    std::printf("bandit: new songs in autoplay, no evidence %d, new songs liked %d of 300\n", fresh(chosen), fresh(autoplay));
    assert(fresh(autoplay) > fresh(chosen));
}

void large() {  // must not freeze; the exact speed is measured elsewhere
    Library l = make(20000, 1500, 12);
    std::mt19937 rng(3);
    for (int i = 0; i < 30000; ++i) l.play(1 + rng() % 20000, rng() % 3 ? PlayEnd::finished : PlayEnd::skipped, rng() % 700);
    const auto t0 = std::chrono::steady_clock::now();
    const Recommender r = l.make();
    const auto t1 = std::chrono::steady_clock::now();
    check(l, r.radio({1, 2, 3}, 200, 1));
    assert(r.daily_mixes(6, 50, 1).size() == 6);
    std::vector<TrackId> all;
    for (const Track& t : l.tracks) all.push_back(t.id);
    const auto t2 = std::chrono::steady_clock::now();
    const auto s = r.smart_shuffle(all, 1);
    const auto t3 = std::chrono::steady_clock::now();
    const auto ms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
    std::printf("20,000 songs, 30,000 plays: learn %.0f ms, radio 200 + 6 mixes %.0f ms, shuffle %.0f ms\n", ms(t0, t1), ms(t1, t2), ms(t2, t3));
    assert(s.size() == all.size() && std::set<TrackId>(s.begin(), s.end()).size() == all.size() && clumps(l, s) == 0);
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);  // keep the output when an assert fails
    degenerate();
    sound();
    taste();
    radio();
    shelves();
    shuffle();
    measure();
    feedback();
    together();
    bandit();
    large();
    std::puts("recommend: ok");
}
