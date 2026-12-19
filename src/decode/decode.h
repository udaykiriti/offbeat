// The one place that compiles miniaudio and stb_vorbis. Decodes mp3, flac, wav and ogg to float samples.
#pragma once
#include <cstddef>
#include <memory>
#include <string>

namespace offbeat {

class Decoder {
public:
    // Converts to the given rate and channel count; 0 keeps the file's own. Check ok() after opening.
    Decoder(const std::string& path, int rate, int channels);
    ~Decoder();
    Decoder(Decoder&&) noexcept;
    Decoder& operator=(Decoder&&) noexcept;

    bool ok() const;
    const std::string& error() const;
    int rate() const;
    int channels() const;
    std::size_t read(float* interleaved, std::size_t frames);  // fewer than asked only at the end
    bool seek(double seconds);
    double duration() const;                                   // seconds, 0 if unknown

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

}  // namespace offbeat
