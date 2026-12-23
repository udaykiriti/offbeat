#include "player/player.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <numbers>
#include <optional>
#include <thread>

#include "analysis/fft.h"
#include "miniaudio.h"
#include "player/dither.h"
#include "player/limiter.h"
#include "player/source.h"
#include "player/tap.h"

// Three threads. The control thread leaves orders in a mailbox. The worker opens and decodes files into one ring
// buffer per song ("voice"). The callback mixes voices: it decides joins and fades sample by sample, so a song can be
// replaced until the moment it is heard. Voices reach the callback through two atomic pointers and come back through
// Voice::dead; only the worker allocates and frees them.

namespace offbeat {
namespace {

using i64 = std::int64_t;
constexpr std::size_t kRing = 1 << 17;      // frames, 2.7 s: covers a slow seek or a disk waking up
constexpr std::size_t kPrebuffer = 8192;    // frames ready before a voice may be heard
constexpr std::size_t kMaxOut = 8;          // voices fading out at once
constexpr std::size_t kScope = 4096, kFft = 2048;
constexpr i64 kUnknown = std::numeric_limits<i64>::max() / 4;

struct Voice {
    PlayItem item;
    std::unique_ptr<Source> src;            // worker only; null for silence and once a seek has taken it over
    std::uint64_t serial = 0;               // the control call this answers
    bool silent = false;                    // stands for "nothing": used by stop and by a song that cannot be opened
    bool fresh = true;                      // false: a seek within the song that is already playing
    int rate = Player::kRate;               // of the ring, the card's when the voice was made
    i64 start = 0, total = 0;               // song position of the first frame; length from the header, 0 = unknown
    std::vector<float> ring;
    std::atomic<std::uint64_t> written{0}, taken{0};
    std::atomic<bool> eof{false}, dead{false};

    // Callback only.
    std::uint64_t rd = 0, wr = 0;
    bool done_writing = false;
    float base = 1;
    double in = 1, in_step = 0, out = 0, out_step = 0;  // fades run from 0 to 1
    const Voice* partner = nullptr;                     // the voice that fades in while this one fades out

    void refresh() {
        done_writing = eof.load(std::memory_order_acquire);  // before `written`, so that it belongs to the final count
        wr = written.load(std::memory_order_acquire);
    }
    bool ended() {
        if (rd != wr) return false;
        refresh();
        return done_writing && rd == wr;
    }
    i64 pos() const { return start + static_cast<i64>(rd); }
    // The header may promise more than the file holds; what was decoded decides as soon as it is known.
    i64 end() const { return done_writing ? start + static_cast<i64>(wr) : total > 0 ? total : kUnknown; }
    i64 fade_end() const { return item.to > 0 ? std::min(end(), std::lround(item.to * rate)) : end(); }
    i64 audible() const { return std::max<i64>(0, fade_end() - std::lround(item.from * rate)); }
    float gain() const {
        constexpr double q = std::numbers::pi / 2;
        double g = base;
        if (in < 1) g *= std::sin(q * in);
        if (out_step > 0) g *= std::cos(q * std::min(out, 1.0));
        return static_cast<float>(g);
    }
    void fade_out(i64 frames) {
        base = gain();
        in = 1;
        out = 0;
        out_step = 1.0 / static_cast<double>(frames);
    }
};

struct Mail {
    std::optional<PlayItem> play, next;
    bool stop = false, clear_next = false, refit = false, reopen = false;
    std::optional<double> seek;
    std::uint64_t seek_token = 0, serial = 0;
    bool empty() const { return !play && !next && !stop && !clear_next && !refit && !reopen && !seek; }
};

struct Stamped {
    std::uint64_t seq = 0;
    PlayerEvent::Kind kind = PlayerEvent::started;
    std::uint64_t token = 0;
};

}  // namespace

struct Player::Impl {
    const Output output;
    const std::vector<int> pretend;

    // Control thread.
    std::uint64_t serial = 0, pend_token = 0;
    double pend_pos = 0;
    bool pend_play = false;

    // Control to worker.
    std::mutex m;
    std::condition_variable wake, passed;
    Mail box;
    bool quit = false;
    std::uint64_t want_pass = 0, done_pass = 0;  // render() without a sound card waits for the worker
    std::vector<std::pair<std::uint64_t, PlayerEvent>> worker_events;

    // Shared atomics.
    std::atomic<Voice*> cut{nullptr}, next{nullptr};  // cut: be heard now; next: follow the current song
    std::atomic<i64> next_half{0};                    // half the length of `next`, so its fades in and out cannot overlap
    std::atomic<double> fade{0};                      // seconds
    std::atomic<int> rate{Player::kRate};             // changed by the worker only while the callback is stopped
    std::atomic<float> volume{1};
    std::atomic<bool> paused{false};
    std::atomic<std::uint64_t> hold{0};               // stay silent until this serial is heard
    std::atomic<std::uint64_t> settled{0};            // serials the worker dropped
    std::atomic<std::uint64_t> event_seq{0};

    // Callback to the others. A sequence lock: odd while being written.
    std::atomic<std::uint64_t> lock{0}, token{0}, applied{0};
    std::atomic<double> pos{0}, length{0};            // seconds
    std::array<Stamped, 1024> events{};  // shortcut: newer events are dropped when nobody polls for 1024, grow if poll() may pause
    std::atomic<std::uint64_t> ev_w{0}, ev_r{0};
    Tap<kScope> scope;

    // Callback only.
    Voice* cur = nullptr;
    std::array<Voice*, kMaxOut> outs{};
    std::size_t n_outs = 0;
    std::uint64_t my_applied = 0;
    float master = 1, vol = -1;
    i64 declick = Player::kRate / 200;  // 5 ms
    bool frozen = false;
    Equaliser eq{Player::kRate};
    SoundMode sound{Player::kRate};
    Limiter limiter{Player::kRate};
    Dither dither;
    bool dither_on = false;  // set while the callback is stopped

    // Worker only.
    std::vector<std::unique_ptr<Voice>> voices;
    Voice *main_voice = nullptr, *next_voice = nullptr;
    bool stopped = true;
    ma_device device{};
    bool device_open = false;
    std::atomic<bool> closing{false}, lost{false};

    const std::vector<float> window = Fft::hann(kFft);
    std::thread worker;

    Impl(Output o, std::vector<int> p) : output(o), pretend(p.empty() ? std::vector<int>{Player::kRate} : std::move(p)) {
        if (output == Output::none) set_rate(pretend[0]);
        worker = std::thread([this] { work(); });
    }
    ~Impl() {
        {
            std::lock_guard l(m);
            quit = true;
        }
        wake.notify_all();
        passed.notify_all();
        worker.join();
        close_device();  // ends the callback before the voices go
    }

    // ---- callback ----

    void push(PlayerEvent::Kind kind, std::uint64_t tok) {
        const auto w = ev_w.load(std::memory_order_relaxed);
        if (w - ev_r.load(std::memory_order_acquire) >= events.size()) return;
        events[w % events.size()] = {event_seq.fetch_add(1), kind, tok};
        ev_w.store(w + 1, std::memory_order_release);
    }

    static void retire(Voice* v) { v->dead.store(true, std::memory_order_release); }  // not touched after this

    void drop_current(i64 frames) {
        cur->fade_out(frames);
        outs[n_outs++] = cur;
        cur = nullptr;
    }

    void take_cut(Voice* v) {
        my_applied = v->serial;
        if (!v->fresh && !(cur && cur->item.token == v->item.token)) return retire(v);  // that song has ended meanwhile
        if (frozen) {
            for (std::size_t i = 0; i < n_outs; ++i) retire(outs[i]);
            n_outs = 0;
            if (cur) retire(cur);
            cur = nullptr;
        } else {
            for (std::size_t i = 0; i < n_outs; ++i) {
                if (outs[i]->out_step < 1.0 / static_cast<double>(declick)) outs[i]->fade_out(declick);
                outs[i]->partner = nullptr;
            }
            if (cur) drop_current(declick);
        }
        if (v->silent) return retire(v);
        cur = v;
        cur->refresh();
        if (cur->start > 0) {
            cur->in = 0;
            cur->in_step = 1.0 / static_cast<double>(declick);
        }
        if (cur->fresh) push(PlayerEvent::started, cur->item.token);
    }

    void start_next(i64 frames) {
        Voice* v = next.exchange(nullptr, std::memory_order_acq_rel);
        if (!v) return;  // withdrawn at this moment
        v->refresh();
        if (cur) {
            frames = std::max(std::min(frames, v->audible() / 2), declick);
            push(PlayerEvent::finished, cur->item.token);
            cur->partner = v;
            drop_current(frames);
            v->in = 0;
            v->in_step = 1.0 / static_cast<double>(frames);
        }
        cur = v;
        push(PlayerEvent::started, v->item.token);
    }

    void mix(float* out, std::size_t n) {
        if (n_outs < kMaxOut && cut.load(std::memory_order_relaxed))
            if (Voice* v = cut.exchange(nullptr, std::memory_order_acq_rel)) take_cut(v);
        const bool still = paused.load(std::memory_order_acquire) || hold.load(std::memory_order_acquire) > my_applied;
        if (frozen && !still && cur && cur->rd == 0) master = 1;  // a new song keeps its attack
        const float v_set = volume.load(std::memory_order_relaxed), target = v_set * v_set * v_set;
        if (vol < 0) vol = target;
        const int hz = rate.load(std::memory_order_relaxed);
        const i64 fade_len = std::lround(fade.load(std::memory_order_relaxed) * hz);

        if (cur) cur->refresh();
        for (std::size_t i = 0; i < n_outs; ++i) {
            Voice& o = *outs[i];
            o.refresh();
            // The song turns out to end inside its fade: finish the fade, on both sides, with what is left.
            const double left = static_cast<double>(o.wr - o.rd);
            if (o.done_writing && left > 0 && (1 - o.out) / o.out_step > left + 0.5) {
                const double step = (1 - o.out) / left;
                if (o.partner && o.partner == cur && cur->in < 1 && cur->in_step == o.out_step) cur->in_step = step;
                o.out_step = step;
            }
        }

        scope.begin(n);
        for (std::size_t i = 0; i < n; ++i) {
            frozen = still && master <= 0;
            float l = 0, r = 0;
            bool boost = eq.active() || sound.active();
            if (!frozen) {
                if (cur && cur->ended()) {
                    push(PlayerEvent::finished, cur->item.token);
                    retire(cur);
                    cur = nullptr;
                }
                if (next.load(std::memory_order_relaxed) && n_outs < kMaxOut) {
                    if (!cur) {
                        start_next(0);
                    } else if (fade_len > 0) {
                        const i64 len = std::min({fade_len, cur->audible() / 2, next_half.load(std::memory_order_relaxed)});
                        const i64 left = cur->fade_end() - cur->pos();
                        if (left <= len) start_next(left);
                    }
                }
                const auto add = [&](Voice& v) {
                    boost |= v.item.gain > 1;
                    if (v.rd != v.wr) {
                        const float g = v.gain() * v.item.gain;
                        const std::size_t at = 2 * (v.rd++ % kRing);
                        l += v.ring[at] * g;
                        r += v.ring[at + 1] * g;
                    }
                    if (v.in < 1) v.in += v.in_step;
                    v.out += v.out_step;
                };
                if (cur) add(*cur);
                for (std::size_t k = 0; k < n_outs;) {
                    add(*outs[k]);
                    if (outs[k]->out >= 1 || outs[k]->ended()) {
                        retire(outs[k]);
                        outs[k] = outs[--n_outs];
                    } else {
                        ++k;
                    }
                }
                eq.run(l, r);
                sound.run(l, r);
                l *= master;
                r *= master;
                master = std::clamp(master + (still ? -1.0F : 1.0F) / static_cast<float>(declick), 0.0F, 1.0F);
            }
            limiter.run(l, r, boost);  // also while frozen: zeros push out what it holds
            l = std::clamp(l, -1.0F, 1.0F);  // unboosted, only a resampled song's own overs come here
            r = std::clamp(r, -1.0F, 1.0F);
            scope.put((l + r) / 2);
            const float ramp = 1.0F / static_cast<float>(2 * declick);
            vol += std::clamp(target - vol, -ramp, ramp);
            out[2 * i] = l * vol;
            out[2 * i + 1] = r * vol;
        }
        scope.publish();

        for (std::size_t i = 0; i < n_outs; ++i) outs[i]->taken.store(outs[i]->rd, std::memory_order_release);
        if (cur) cur->taken.store(cur->rd, std::memory_order_release);
        lock.fetch_add(1);
        token.store(cur ? cur->item.token : 0);
        pos.store(cur ? static_cast<double>(std::min(cur->pos(), cur->end())) / hz : 0);
        length.store(cur && cur->end() != kUnknown ? static_cast<double>(cur->end()) / hz : 0);
        applied.store(my_applied);
        lock.fetch_add(1);
    }

    // ---- worker ----

    void report(PlayerEvent::Kind kind, std::uint64_t tok, std::string message) {
        std::lock_guard l(m);
        worker_events.emplace_back(event_seq.fetch_add(1), PlayerEvent{kind, tok, std::move(message)});
    }

    void free_voice(const Voice* v) {
        std::erase_if(voices, [v](const auto& p) { return p.get() == v; });
    }

    void notice_claimed() {
        if (next_voice && !next.load(std::memory_order_acquire)) {
            main_voice = next_voice;
            next_voice = nullptr;
        }
    }

    void reap() {
        notice_claimed();
        if (main_voice && main_voice->dead.load(std::memory_order_acquire)) main_voice = nullptr;
        std::erase_if(voices, [](const auto& p) { return p->dead.load(std::memory_order_acquire); });
    }

    // Writes up to one block; true while there is more to do.
    static bool fill(Voice& v) {
        if (!v.src || v.eof.load(std::memory_order_relaxed)) return false;
        const auto w = v.written.load(std::memory_order_relaxed);
        const std::size_t room = kRing - static_cast<std::size_t>(w - v.taken.load(std::memory_order_acquire));
        const std::size_t at = w % kRing, n = std::min({room, kRing - at, std::size_t{4096}});
        if (n == 0) return false;
        const std::size_t got = v.src->read(&v.ring[2 * at], n);
        v.written.store(w + got, std::memory_order_release);
        if (got < n) v.eof.store(true, std::memory_order_release);
        return got == n;
    }

    static void prebuffer(Voice& v) {
        while (v.written.load(std::memory_order_relaxed) < kPrebuffer && fill(v)) {}
    }

    static void go_to(Voice& v, double seconds) {
        v.start = std::lround(std::min(seconds, 1e9) * v.rate);
        if (v.total > 0) v.start = std::min(v.start, v.total);
        // Nothing can be read from there, as in a damaged file: the song is over.
        if ((v.total > 0 && v.start >= v.total) || (v.start > 0 && !v.src->seek(static_cast<double>(v.start) / v.rate)))
            v.eof.store(true, std::memory_order_release);
    }

    std::unique_ptr<Voice> open(const PlayItem& item, double from, std::uint64_t for_serial, std::unique_ptr<Source> src = nullptr) {
        auto v = std::make_unique<Voice>();
        v->item = item;
        v->serial = for_serial;
        v->src = src ? std::move(src) : std::make_unique<Source>(item.path);
        v->rate = rate.load();
        v->src->to(v->rate);
        std::string why = v->src->error();
        if (v->src->ok()) {
            v->total = v->src->frames();
            v->ring.resize(2 * kRing);
            if (from > 0) go_to(*v, from);
            prebuffer(*v);
            if (from > 0 || v->written.load(std::memory_order_relaxed) > 0) return v;
            why = "there is no sound in this file";
        }
        report(PlayerEvent::failed, item.token, why);
        return nullptr;
    }

    void publish_cut(std::unique_ptr<Voice> v) {
        main_voice = v->silent ? nullptr : v.get();
        voices.push_back(std::move(v));
        if (Voice* old = cut.exchange(voices.back().get(), std::memory_order_acq_rel)) free_voice(old);
    }

    void withdraw_next() {
        if (next_voice) {
            if (Voice* v = next.exchange(nullptr, std::memory_order_acq_rel)) {
                free_voice(v);
                next_voice = nullptr;
            } else {
                notice_claimed();  // too late: it is being heard
            }
        }
    }

    void prepare_next(const PlayItem& item) {
        withdraw_next();
        auto v = open(item, fade.load() > 0 ? item.from : 0, 0);
        if (!v) return;
        next_half.store(v->audible() / 2, std::memory_order_relaxed);
        next_voice = v.get();
        voices.push_back(std::move(v));
        next.store(next_voice, std::memory_order_release);
    }

    void do_seek(const Mail& mail) {
        if (!main_voice || !main_voice->src || main_voice->item.token != mail.seek_token) {
            settled.store(mail.serial);  // the song ended before the seek got here
            return;
        }
        Voice* unheard = cut.exchange(nullptr, std::memory_order_acq_rel);
        auto v = std::make_unique<Voice>();
        v->item = main_voice->item;
        v->serial = mail.serial;
        v->fresh = unheard && unheard->fresh;
        v->total = main_voice->total;
        v->rate = main_voice->rate;
        v->ring.resize(2 * kRing);
        // The old voice plays on from its buffer until the new one is ready.
        v->src = std::move(main_voice->src);
        if (*mail.seek > 0) go_to(*v, *mail.seek);
        else if (!v->src->seek(0)) v->eof.store(true);
        prebuffer(*v);
        if (unheard) free_voice(unheard);
        publish_cut(std::move(v));
    }

    void handle(const Mail& mail) {
        reap();
        if (lost.exchange(false)) device_gone("the sound device stopped");
        if (mail.stop || mail.play) withdraw_next();
        if (mail.reopen && main_voice && output == Output::device && !device_open) open_device(rate.load(), true);
        if (mail.stop || mail.play) {
            std::unique_ptr<Voice> v;
            if (mail.play) {
                auto src = std::make_unique<Source>(mail.play->path);
                settle(src->ok() ? src->rate() : 0);
                v = open(*mail.play, mail.seek.value_or(0), mail.serial, std::move(src));
            }
            if (!v) {
                v = std::make_unique<Voice>();
                v->silent = true;
                v->serial = mail.serial;
            }
            stopped = mail.stop;
            publish_cut(std::move(v));
        } else if (mail.seek) {
            do_seek(mail);
        }
        if (mail.clear_next) withdraw_next();
        if (mail.next) {
            if (!stopped) prepare_next(*mail.next);
        } else if (mail.refit && next_voice && next_voice->item.from > 0 && (next_voice->start > 0) != (fade.load() > 0)) {
            // Crossfades start at the audible part, gapless joins at the first sample.
            const PlayItem item = next_voice->item;
            withdraw_next();
            if (!main_voice || main_voice->item.token != item.token) prepare_next(item);
        }
    }

    void work() {
        std::unique_lock l(m);
        while (!quit) {
            const Mail mail = std::exchange(box, {});
            const std::uint64_t pass = want_pass;
            l.unlock();
            handle(mail);
            bool more = false;
            for (const auto& v : voices) more |= fill(*v);
            l.lock();
            if (more) continue;
            done_pass = pass;  // covers every order given before the request, even if new ones wait already
            passed.notify_all();
            if (!box.empty()) continue;
            // The callback may not wake anyone, so the rings are looked after on a timer.
            const auto ready = [&] { return quit || !box.empty() || want_pass != done_pass; };
            if (voices.empty() && !device_open) wake.wait(l, ready);
            else wake.wait_for(l, std::chrono::milliseconds(200), ready);
        }
    }

    // A song started with play() gets the card at the song's own rate when the card runs at that natively, so it is
    // not resampled at all. Songs that follow it are resampled to the rate in use instead: a gapless join or a
    // crossfade never waits for the card to be opened again, and never mixes two rates.
    void settle(int want) {
        if (output == Output::none) {
            if (want > 0 && std::find(pretend.begin(), pretend.end(), want) != pretend.end()) set_rate(want);
            return;
        }
        if (device_open) {
            if (want <= 0 || want == rate.load() || !native(want)) return;
            close_device();
        }
        open_device(want, false);
    }

    bool native(int want) {
        ma_device_info info;
        if (ma_device_get_info(&device, ma_device_type_playback, &info) != MA_SUCCESS) return false;
        for (ma_uint32 i = 0; i < info.nativeDataFormatCount; ++i)
            if (info.nativeDataFormats[i].sampleRate == static_cast<ma_uint32>(want) || info.nativeDataFormats[i].sampleRate == 0) return true;
        return false;
    }

    // Only while the callback is stopped. A new rate leaves nothing of the old one to be heard.
    void set_rate(int r) {
        if (r == rate.load()) return;
        for (std::size_t i = 0; i < n_outs; ++i) retire(outs[i]);
        n_outs = 0;
        if (cur) retire(cur);
        cur = nullptr;
        if (Voice* v = cut.exchange(nullptr, std::memory_order_acq_rel)) {
            if (v == main_voice) main_voice = nullptr;
            free_voice(v);
        }
        vol = -1;
        limiter.set_rate(r);
        rate.store(r);
        declick = r / 200;
        std::lock_guard l(m);
        eq.set_rate(r);
        sound.set_rate(r);
    }

    // `want`: 0 = the card's own rate. Unless `exact`, a rate the card would only reach by resampling gives way to
    // its own; exact keeps the rings' rate when the card comes back after it was lost.
    // shortcut: the device stays open while paused or stopped, close it after some idle time if battery use matters
    void open_device(int want, bool exact) {
        ma_device_config c = ma_device_config_init(ma_device_type_playback);
        c.playback.format = ma_format_f32;
        c.playback.channels = 2;
        c.sampleRate = static_cast<ma_uint32>(std::max(want, 0));
        c.periodSizeInMilliseconds = 20;
        c.noClip = MA_TRUE;
        c.noPreSilencedOutputBuffer = MA_TRUE;
        c.pUserData = this;
        c.dataCallback = [](ma_device* d, void* out, const void*, ma_uint32 n) {
            auto* self = static_cast<Impl*>(d->pUserData);
            self->mix(static_cast<float*>(out), n);
            if (self->dither_on) self->dither.run(static_cast<float*>(out), 2 * std::size_t{n});
        };
        c.notificationCallback = [](const ma_device_notification* e) {
            auto* self = static_cast<Impl*>(e->pDevice->pUserData);
            if (e->type == ma_device_notification_type_stopped && !self->closing.load()) self->lost.store(true);
        };
        ma_result r = ma_device_init(nullptr, &c, &device);
        if (r == MA_SUCCESS && !exact && want > 0 && !native(want)) {
            ma_device_uninit(&device);
            c.sampleRate = 0;
            r = ma_device_init(nullptr, &c, &device);
        }
        if (r == MA_SUCCESS) {
            device_open = true;
            dither_on = device.playback.internalFormat == ma_format_s16;  // f32 and the wider integers are left alone
            set_rate(static_cast<int>(device.sampleRate));
            r = ma_device_start(&device);
        }
        if (r != MA_SUCCESS) device_gone(ma_result_description(r));
    }

    void close_device() {
        if (!device_open) return;
        closing.store(true);
        ma_device_uninit(&device);
        closing.store(false);
        device_open = false;
    }

    // Left paused at the same place; play() and resume() try the device again.
    void device_gone(std::string why) {
        close_device();
        lost.store(false);
        paused.store(true);
        report(PlayerEvent::device_lost, 0, std::move(why));
    }

    // ---- control ----

    struct Heard {
        std::uint64_t token = 0, applied = 0;
        double pos = 0, length = 0;
    };
    Heard heard() const {
        for (;;) {
            const auto a = lock.load();
            const Heard h{token.load(), applied.load(), pos.load(), length.load()};
            if (a % 2 == 0 && lock.load() == a) return h;
        }
    }
    bool pending(const Heard& h) const { return serial > std::max(h.applied, settled.load()); }

    template <class F>
    void order(F f) {
        {
            std::lock_guard l(m);
            f(box);
        }
        wake.notify_one();
    }

    // Orders that replace the song also end a pause, but the old song must not be heard again for a moment.
    void replace(std::uint64_t tok) {
        ++serial;
        pend_token = tok;
        pend_pos = 0;
        pend_play = true;
        if (paused.load()) {
            hold.store(serial);
            paused.store(false);
        }
    }
};

Player::Player(Output output, std::vector<int> pretend) : d_(std::make_unique<Impl>(output, std::move(pretend))) {}
Player::~Player() = default;

namespace {
double sane(double v, double lo, double hi) { return v >= lo ? std::min(v, hi) : lo; }  // NaN gives lo
PlayItem sane(PlayItem i) {
    i.gain = static_cast<float>(sane(i.gain, 0, 16));
    i.from = sane(i.from, 0, 1e9);
    i.to = sane(i.to, 0, 1e9);
    if (i.to <= i.from) i.to = 0;
    return i;
}
}  // namespace

void Player::play(const PlayItem& item) {
    d_->replace(item.token);
    d_->order([&](Mail& b) {
        b.play = sane(item);
        b.stop = b.clear_next = false;
        b.next.reset();
        b.seek.reset();
        b.serial = d_->serial;
    });
}

void Player::stop() {
    d_->replace(0);
    d_->order([&](Mail& b) {
        b.stop = true;
        b.clear_next = false;
        b.play.reset();
        b.next.reset();
        b.seek.reset();
        b.serial = d_->serial;
    });
}

// After stop() there is no current song to follow, so the order has no effect until play().
void Player::set_next(const PlayItem& item) {
    d_->order([&](Mail& b) { b.next = sane(item); });
}

void Player::clear_next() {
    d_->order([](Mail& b) {
        b.next.reset();
        b.clear_next = true;
    });
}

void Player::pause() { d_->paused.store(true); }

void Player::resume() {
    d_->paused.store(false);
    d_->order([](Mail& b) { b.reopen = true; });
}

void Player::seek(double seconds) {
    const auto h = d_->heard();
    const bool pending = d_->pending(h);
    const std::uint64_t tok = pending ? d_->pend_token : h.token;
    if (tok == 0) return;
    d_->pend_play = pending && d_->pend_play;
    ++d_->serial;
    d_->pend_token = tok;
    d_->pend_pos = sane(seconds, 0, 1e9);
    d_->order([&](Mail& b) {
        b.seek = d_->pend_pos;
        b.seek_token = tok;
        b.serial = d_->serial;
    });
}

void Player::set_volume(float v) { d_->volume.store(static_cast<float>(sane(v, 0, 1))); }

void Player::set_crossfade(double seconds) {
    d_->fade.store(sane(seconds, 0, 60));
    d_->order([](Mail& b) { b.refit = true; });
}

void Player::set_equaliser(const Equaliser::Curve& db) {
    std::lock_guard l(d_->m);  // not while the worker designs it for another rate
    d_->eq.set(db);
}

void Player::set_mode(SoundMode::Mode mode, float strength) { d_->sound.set(mode, strength); }

int Player::rate() const { return d_->rate.load(); }

int Player::latency() const { return Limiter::latency(rate()); }

bool Player::playing() const { return current() != 0 && !d_->paused.load(); }

std::uint64_t Player::current() const {
    const auto h = d_->heard();
    return d_->pending(h) ? d_->pend_token : h.token;
}

double Player::position() const {
    const auto h = d_->heard();
    if (!d_->pending(h)) return h.pos;
    return d_->pend_play || h.length == 0 ? d_->pend_pos : std::min(d_->pend_pos, h.length);
}

double Player::duration() const {
    const auto h = d_->heard();
    return d_->pending(h) && d_->pend_play ? 0 : h.length;
}

std::vector<PlayerEvent> Player::poll() {
    std::vector<std::pair<std::uint64_t, PlayerEvent>> all;
    auto r = d_->ev_r.load(std::memory_order_relaxed);
    for (const auto w = d_->ev_w.load(std::memory_order_acquire); r != w; ++r) {
        const Stamped& e = d_->events[r % d_->events.size()];
        all.push_back({e.seq, PlayerEvent{e.kind, e.token, {}}});
    }
    d_->ev_r.store(r, std::memory_order_release);
    {
        std::lock_guard l(d_->m);
        std::move(d_->worker_events.begin(), d_->worker_events.end(), std::back_inserter(all));
        d_->worker_events.clear();
    }
    std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<PlayerEvent> out;
    for (auto& e : all) out.push_back(std::move(e.second));
    return out;
}

void Player::levels(float* bands, int count) const {
    if (count <= 0) return;
    std::array<float, kFft> x;
    std::array<float, kFft / 2 + 1> p;
    for (int tries = 0; !d_->scope.latest(x.data(), kFft) && tries < 3; ++tries) {}  // overtaken: the newest picture will do
    for (std::size_t i = 0; i < kFft; ++i) x[i] *= d_->window[i];
    static thread_local Fft fft(kFft);
    fft.power(x.data(), p.data());
    constexpr double lo = 40, hi = 16000;
    const double bin = static_cast<double>(d_->rate.load()) / kFft;
    const std::vector<std::size_t> edge = log_bands(count, lo, hi, bin, p.size());
    for (int b = 0; b < count; ++b) {
        const std::size_t first = edge[b], last = edge[b + 1];
        const float top = *std::max_element(&p[first], &p[0] + last);
        // Music falls off by about 3 dB per octave; level that out so that the right side of the picture moves too.
        const double db = 10 * std::log10(top + 1e-12) + 3 * std::log2(static_cast<double>(first + last) / 2 * bin / 1000);
        bands[b] = static_cast<float>(std::clamp((db + 70) / 60, 0.0, 1.0));
    }
}

void Player::render(float* stereo, std::size_t frames) {
    if (d_->output != Output::none) {
        std::fill_n(stereo, 2 * frames, 0.0F);
        return;
    }
    // Faster than real time, so each step waits until the worker has carried out all orders and filled the rings.
    while (frames > 0) {
        const std::size_t n = std::min<std::size_t>(frames, 4800);
        {
            std::unique_lock l(d_->m);
            const auto pass = ++d_->want_pass;
            d_->wake.notify_one();
            d_->passed.wait(l, [&] { return d_->done_pass >= pass || d_->quit; });
        }
        d_->mix(stereo, n);
        stereo += 2 * n;
        frames -= n;
    }
}

}  // namespace offbeat
