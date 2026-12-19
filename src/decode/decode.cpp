#include "decode/decode.h"

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
// miniaudio reads Vorbis only if it sees stb_vorbis' declarations first; the implementation follows it.
#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"
#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#include "miniaudio.h"
#undef STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace offbeat {
namespace {

// A program whose output we read. Killed when no longer needed.
class Pipe {
public:
    Pipe() = default;
    Pipe(const Pipe&) = delete;
    Pipe& operator=(const Pipe&) = delete;
    ~Pipe() { close(); }

    int start(const std::vector<std::string>& command) {  // 0 or an errno value
        close();
        int fds[2];
        if (pipe2(fds, O_CLOEXEC) != 0) return errno;
        std::vector<char*> argv;
        for (const std::string& a : command) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        posix_spawn_file_actions_t files;
        posix_spawn_file_actions_init(&files);
        posix_spawn_file_actions_adddup2(&files, fds[1], STDOUT_FILENO);
        posix_spawn_file_actions_addopen(&files, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
        posix_spawn_file_actions_addopen(&files, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
        // Should offbeat die, the next write ends the program, even if we ignore SIGPIPE ourselves.
        sigset_t none, pipe_signal;
        sigemptyset(&none);
        sigemptyset(&pipe_signal);
        sigaddset(&pipe_signal, SIGPIPE);
        posix_spawnattr_t attr;
        posix_spawnattr_init(&attr);
        posix_spawnattr_setsigmask(&attr, &none);
        posix_spawnattr_setsigdefault(&attr, &pipe_signal);
        posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
        const int rc = posix_spawnp(&pid_, argv[0], &files, &attr, argv.data(), environ);
        posix_spawnattr_destroy(&attr);
        posix_spawn_file_actions_destroy(&files);
        ::close(fds[1]);
        if (rc != 0) {
            pid_ = -1;
            ::close(fds[0]);
            return rc;
        }
        fd_ = fds[0];
        return 0;
    }

    std::size_t read(char* to, std::size_t bytes) {  // fewer than asked only at the end
        std::size_t got = 0;
        while (fd_ >= 0 && got < bytes) {
            const ssize_t n = ::read(fd_, to + got, bytes - got);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            got += static_cast<std::size_t>(n);
        }
        return got;
    }

private:
    void close() {
        if (fd_ >= 0) ::close(fd_);
        fd_ = -1;
        if (pid_ > 0) {
            kill(pid_, SIGKILL);
            while (waitpid(pid_, nullptr, 0) < 0 && errno == EINTR) {}
        }
        pid_ = -1;
    }
    int fd_ = -1;
    pid_t pid_ = -1;
};

// The formats miniaudio reads. Others go straight to ffmpeg: miniaudio's mp3 reader looks for anything
// like a frame and could play noise from, say, an m4a file, even one misnamed .mp3.
bool built_in(const std::string& path) {
    const std::size_t dot = path.rfind('.');
    std::string ext = dot == std::string::npos ? "" : path.substr(dot + 1);
    for (char& c : ext) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
    if (ext != "mp3" && ext != "flac" && ext != "wav" && ext != "ogg" && ext != "oga") return false;
    char head[8] = {};
    if (std::FILE* f = std::fopen(path.c_str(), "rbe")) {
        const std::size_t n = std::fread(head, 1, sizeof head, f);
        std::fclose(f);
        return n < sizeof head || std::memcmp(head + 4, "ftyp", 4) != 0;
    }
    return true;  // miniaudio reports why it cannot be opened
}

}  // namespace

constexpr const char* kNoFfmpeg = "this format needs ffmpeg, which is not installed";

struct Decoder::Impl {
    ma_decoder dec{};
    bool open = false;    // miniaudio has the file
    bool ff = false;      // ffmpeg has it: everything miniaudio cannot read
    bool over = false;    // after a seek past the end: Ogg readers would go on from some earlier place
    std::string error, path;
    int rate = 0, channels = 0;
    bool from_mono = false;  // the file has one channel and two are wanted
    double duration = 0;
    Pipe pipe;

    ~Impl() {
        if (open) ma_decoder_uninit(&dec);
    }

    void open_ffmpeg() {
        Pipe probe;
        // "file:" keeps ffmpeg from reading a name like "a:b" as a protocol, and the whitelist keeps a
        // file that refers to other places, such as a disguised playlist, off the network.
        const int rc = probe.start({"ffprobe", "-v", "error", "-protocol_whitelist", "file,pipe", "-select_streams", "a:0", "-show_entries",
                                    "stream=sample_rate,channels:format=duration", "-of", "default=noprint_wrappers=1", "file:" + path});
        std::string out(4096, '\0');
        out.resize(probe.read(out.data(), out.size()));
        auto value = [&](const char* key) {
            const std::size_t at = out.find(key);
            return at == std::string::npos ? 0.0 : std::atof(out.c_str() + at + std::strlen(key));
        };
        if (rate == 0) rate = static_cast<int>(value("sample_rate="));
        if (channels == 0) channels = static_cast<int>(value("channels="));
        duration = value("duration=");
        from_mono = channels == 2 && value("channels=") == 1;
        if (rc == ENOENT) error = kNoFfmpeg;
        else if (rc != 0) error = std::strerror(rc);
        else if (value("sample_rate=") <= 0 || rate <= 0 || channels <= 0) error = "no sound that ffmpeg can read";
        else ff = start_ffmpeg(0);
    }

    bool start_ffmpeg(double from) {
        std::vector<std::string> command = {"ffmpeg", "-nostdin", "-v", "error", "-protocol_whitelist", "file,pipe",
                                            "-ss", std::to_string(from), "-i", "file:" + path, "-map", "0:a:0"};
        // By itself ffmpeg makes mono 3 dB quieter on two channels; miniaudio and we do not.
        if (from_mono) command.insert(command.end(), {"-af", "pan=stereo|c0=c0|c1=c0"});
        command.insert(command.end(), {"-f", "f32le", "-ar", std::to_string(rate), "-ac", std::to_string(channels), "pipe:1"});
        const int rc = pipe.start(command);
        if (rc != 0) error = rc == ENOENT ? kNoFfmpeg : std::strerror(rc);
        return rc == 0;
    }
};

Decoder::Decoder(const std::string& path, int rate, int channels) : d_(std::make_unique<Impl>()) {
    d_->path = path;
    d_->rate = rate;
    d_->channels = channels;
    std::string first_error;
    if (built_in(path)) {
        const ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, static_cast<ma_uint32>(channels), static_cast<ma_uint32>(rate));
        const ma_result r = ma_decoder_init_file(path.c_str(), &cfg, &d_->dec);
        if (r == MA_SUCCESS) {
            d_->open = true;
            d_->rate = static_cast<int>(d_->dec.outputSampleRate);
            d_->channels = static_cast<int>(d_->dec.outputChannels);
            return;
        }
        first_error = ma_result_description(r);
    }
    d_->open_ffmpeg();  // also the second try for a file that miniaudio refused
    if (!d_->ff && !first_error.empty()) d_->error = first_error;
}
Decoder::~Decoder() = default;
Decoder::Decoder(Decoder&&) noexcept = default;
Decoder& Decoder::operator=(Decoder&&) noexcept = default;

bool Decoder::ok() const { return d_->open || d_->ff; }
const std::string& Decoder::error() const { return d_->error; }
int Decoder::rate() const { return ok() ? d_->rate : 0; }
int Decoder::channels() const { return ok() ? d_->channels : 0; }

std::size_t Decoder::read(float* interleaved, std::size_t frames) {
    if (d_->over) return 0;
    if (d_->ff) {
        const std::size_t frame = sizeof(float) * static_cast<std::size_t>(d_->channels);
        return d_->pipe.read(reinterpret_cast<char*>(interleaved), frames * frame) / frame;
    }
    ma_uint64 got = 0;
    if (d_->open) ma_decoder_read_pcm_frames(&d_->dec, interleaved, frames, &got);
    return static_cast<std::size_t>(got);
}

bool Decoder::seek(double seconds) {
    if (!(seconds > 0)) seconds = 0;
    if (d_->ff) {
        d_->over = d_->duration > 0 && seconds >= d_->duration;
        return d_->over || d_->start_ffmpeg(seconds);
    }
    if (!d_->open) return false;
    const bool done = ma_decoder_seek_to_pcm_frame(&d_->dec, static_cast<ma_uint64>(seconds * d_->rate)) == MA_SUCCESS;
    d_->over = !done;
    return done;
}

double Decoder::duration() const {
    if (d_->ff) return d_->duration;
    ma_uint64 n = 0;
    if (!d_->open || ma_decoder_get_length_in_pcm_frames(&d_->dec, &n) != MA_SUCCESS) return 0;
    return static_cast<double>(n) / d_->rate;
}

}  // namespace offbeat
