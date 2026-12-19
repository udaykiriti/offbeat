// Every format, with files made by ffmpeg: mp3, flac, wav and Vorbis are read by miniaudio, the rest through ffmpeg.
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <vector>

#include <unistd.h>

#include "decode/decode.h"

using offbeat::Decoder;
namespace fs = std::filesystem;

std::vector<float> rest(Decoder& d) {
    std::vector<float> all, b(4096 * static_cast<std::size_t>(d.channels()));
    while (const std::size_t n = d.read(b.data(), 4096)) all.insert(all.end(), b.begin(), b.begin() + static_cast<long>(n) * d.channels());
    return all;
}

int main() {
    const fs::path dir = fs::temp_directory_path() / ("offbeat decode:test " + std::to_string(getpid()));  // space and colon on purpose
    fs::create_directories(dir);

    std::ofstream(dir / "fake.m4a") << "....ftyp and nothing more";
    assert(!Decoder((dir / "fake.m4a").string(), 0, 0).ok());
    assert(!Decoder((dir / "missing.m4a").string(), 0, 0).ok());

    if (std::system("ffmpeg -version >/dev/null 2>&1") != 0) {
        std::puts("decode_test: ffmpeg is not installed, formats not tested");
    } else {
        struct Format { const char *codec, *name; int rate; };  // the rate the file ends up with
        const Format formats[] = {
            {"aac", "aac.m4a", 44100}, {"alac", "alac.M4A", 44100}, {"aac", "book.m4b", 44100}, {"libopus", "a.opus", 48000},
            {"wmav2", "a.wma", 44100}, {"wavpack", "a.wv", 44100}, {"pcm_s16be", "a.aiff", 44100}, {"tta", "a.tta", 44100},
            {"libopus", "opus in.ogg", 48000},   // miniaudio refuses it, ffmpeg is the second try
            {"libmp3lame", "a.mp3", 44100}, {"flac", "a.flac", 44100}, {"pcm_s16le", "a.wav", 44100}, {"libvorbis", "a.ogg", 44100},
        };
        for (const auto& [codec, name, rate] : formats) {
            const std::string file = (dir / name).string();
            const std::string make = "ffmpeg -nostdin -v error -y -f lavfi -i \"aevalsrc=0.5*sin(2*PI*t*if(lt(t\\,1)\\,440\\,880)):d=3:s=" + std::to_string(rate) + "\" -c:a " +
                                     std::string(codec) + " \"" + file + "\"";
            if (std::system(make.c_str()) != 0) {  // this ffmpeg was built without the encoder
                std::printf("decode_test: cannot make %s, skipped\n", name);
                continue;
            }

            Decoder own(file, 0, 0);
            assert(own.ok() && own.rate() == rate && own.channels() == 1);
            assert(std::abs(own.duration() - 3) < 0.1);
            const auto a = rest(own);
            assert(std::abs(static_cast<double>(a.size()) / rate - 3) < 0.1);
            assert(std::abs(*std::max_element(a.begin() + 4410, a.end() - 4410) - 0.5f) < 0.1f);

            Decoder d(file, 48000, 2);
            assert(d.ok() && d.rate() == 48000 && d.channels() == 2);
            assert(d.seek(2));
            const auto b = rest(d);
            assert(std::abs(static_cast<double>(b.size()) / 2 / 48000 - 1) < 0.1);
            assert(std::abs(*std::max_element(b.begin() + 9600, b.end() - 9600) - 0.5f) < 0.1f);  // mono on two speakers: no quieter
            int crossings = 0;  // of the left channel over half a second
            for (std::size_t i = 4800; i < 4800 + 24000; ++i) crossings += (b[2 * i] < 0) != (b[2 * i + 2] < 0);
            assert(std::abs(crossings - 880) < 6);

            assert(d.seek(0) && !rest(d).empty());                     // and back again after the end
            d.seek(99);
            assert(rest(d).empty());                                   // past the end: simply over
            assert(d.seek(1) && !rest(d).empty());
            for (int i = 0; i < 3; ++i) assert(Decoder(file, 48000, 2).ok());  // closed half way: nothing left running
        }
        // Contents decide, not names: m4a data called .mp3, and a playlist that points to the network.
        fs::copy_file(dir / "aac.m4a", dir / "wrong name.mp3");
        Decoder wrong((dir / "wrong name.mp3").string(), 0, 0);
        assert(wrong.ok() && std::abs(static_cast<double>(rest(wrong).size()) / 44100 - 3) < 0.1);
        std::ofstream(dir / "list.m4a") << "#EXTM3U\n#EXT-X-TARGETDURATION:3\n#EXTINF:3,\nhttp://127.0.0.1:9/a.ts\n#EXT-X-ENDLIST\n";
        assert(!Decoder((dir / "list.m4a").string(), 0, 0).ok());

        setenv("PATH", "/nonexistent", 1);
        Decoder none((dir / "aac.m4a").string(), 48000, 2);
        assert(!none.ok() && none.error().find("needs ffmpeg") != std::string::npos);
    }
    fs::remove_all(dir);
    std::puts("decode_test: ok");
}
