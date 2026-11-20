#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "audio/audio_system.hpp"
#include "audio/soundfont_midi_renderer.hpp"

#include <windows.h>
#include <mmsystem.h>

namespace dr::win {

class WinMidiBackend final : public AudioBackend {
public:
    explicit WinMidiBackend(const std::filesystem::path& resource_root);
    ~WinMidiBackend() override;

    bool play_midi(std::span<const std::uint8_t> midi) override;
    bool set_midi_voice(MidiVoice voice) override;
    void stop() override;
    [[nodiscard]] bool is_playing() const override;
    [[nodiscard]] bool is_sequence_playing() const override;

private:
    [[nodiscard]] bool play_soundfont(std::span<const std::uint8_t> midi);
    [[nodiscard]] bool play_mci(std::span<const std::uint8_t> midi);
    [[nodiscard]] static std::size_t voice_index(MidiVoice voice) noexcept;
    [[nodiscard]] static std::uint64_t midi_key(std::span<const std::uint8_t> midi) noexcept;

    std::array<std::filesystem::path, 2> soundfont_paths_;
    std::unique_ptr<SoundFontMidiRenderer> renderer_;
    std::unordered_map<std::uint64_t, PcmAudio> pcm_cache_;
    const PcmAudio* playing_pcm_ = nullptr;
    HWAVEOUT wave_out_ = nullptr;
    WAVEHDR wave_header_{};
    bool wave_header_prepared_ = false;
    std::filesystem::path midi_path_;
    std::wstring alias_;
    bool mci_opened_ = false;
    MidiVoice midi_voice_ = MidiVoice::Nokia3110cFirmware;
};

}  // namespace dr::win
