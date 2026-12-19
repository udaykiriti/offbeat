#include "decode/decode.h"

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

struct Decoder::Impl {
    ma_decoder dec{};
    bool open = false;
    std::string error;
    ~Impl() {
        if (open) ma_decoder_uninit(&dec);
    }
};

Decoder::Decoder(const std::string& path, int rate, int channels) : d_(std::make_unique<Impl>()) {
    const ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, static_cast<ma_uint32>(channels), static_cast<ma_uint32>(rate));
    const ma_result r = ma_decoder_init_file(path.c_str(), &cfg, &d_->dec);
    d_->open = r == MA_SUCCESS;
    if (!d_->open) d_->error = ma_result_description(r);
}
Decoder::~Decoder() = default;
Decoder::Decoder(Decoder&&) noexcept = default;
Decoder& Decoder::operator=(Decoder&&) noexcept = default;

bool Decoder::ok() const { return d_->open; }
const std::string& Decoder::error() const { return d_->error; }
int Decoder::rate() const { return d_->open ? static_cast<int>(d_->dec.outputSampleRate) : 0; }
int Decoder::channels() const { return d_->open ? static_cast<int>(d_->dec.outputChannels) : 0; }

std::size_t Decoder::read(float* interleaved, std::size_t frames) {
    ma_uint64 got = 0;
    if (d_->open) ma_decoder_read_pcm_frames(&d_->dec, interleaved, frames, &got);
    return static_cast<std::size_t>(got);
}

bool Decoder::seek(double seconds) {
    if (!d_->open) return false;
    const double frame = (seconds > 0 ? seconds : 0) * d_->dec.outputSampleRate;
    return ma_decoder_seek_to_pcm_frame(&d_->dec, static_cast<ma_uint64>(frame)) == MA_SUCCESS;
}

double Decoder::duration() const {
    ma_uint64 n = 0;
    if (!d_->open || ma_decoder_get_length_in_pcm_frames(&d_->dec, &n) != MA_SUCCESS) return 0;
    return static_cast<double>(n) / d_->dec.outputSampleRate;
}

}  // namespace offbeat
