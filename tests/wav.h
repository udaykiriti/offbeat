// Writes small tagged WAV files for the tests.
#pragma once
#include <cmath>
#include <cstdint>
#include <fstream>
#include <string>

inline void write_wav(const std::string& path, const std::string& title, const std::string& artist, const std::string& album,
                      double seconds = 1, double hz = 440) {
    const auto le = [](std::uint32_t v, int n) {
        std::string s;
        for (int i = 0; i < n; ++i) s += static_cast<char>(v >> (8 * i));
        return s;
    };
    const auto chunk = [&](const std::string& id, std::string data) {
        if (data.size() % 2) data += '\0';
        return id + le(static_cast<std::uint32_t>(data.size()), 4) + data;
    };
    constexpr int kRate = 8000;
    std::string samples;
    for (int i = 0; i < static_cast<int>(seconds * kRate); ++i)
        samples += le(static_cast<std::uint32_t>(static_cast<std::int16_t>(8000 * std::sin(6.283185307 * hz * i / kRate))), 2);
    const std::string body = "WAVE" + chunk("fmt ", le(1, 2) + le(1, 2) + le(kRate, 4) + le(kRate * 2, 4) + le(2, 2) + le(16, 2)) +
                             chunk("LIST", "INFO" + chunk("INAM", title + '\0') + chunk("IART", artist + '\0') + chunk("IPRD", album + '\0')) +
                             chunk("data", samples);
    std::ofstream(path, std::ios::binary) << "RIFF" << le(static_cast<std::uint32_t>(body.size()), 4) << body;
}
