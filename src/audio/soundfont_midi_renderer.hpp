#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace dr {

struct PcmAudio {
    int sample_rate = 44100;
    int channels = 2;
    std::uint64_t sequence_frames = 0;
    std::vector<std::int16_t> samples;
};

class SoundFontMidiRenderer final {
public:
    explicit SoundFontMidiRenderer(const std::filesystem::path& soundfont_path);
    ~SoundFontMidiRenderer();

    SoundFontMidiRenderer(const SoundFontMidiRenderer&) = delete;
    SoundFontMidiRenderer& operator=(const SoundFontMidiRenderer&) = delete;

    [[nodiscard]] bool ready() const noexcept;
    [[nodiscard]] const std::string& error() const noexcept;
    [[nodiscard]] std::optional<PcmAudio> render(
        std::span<const std::uint8_t> midi,
        int sample_rate = 44100) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace dr
