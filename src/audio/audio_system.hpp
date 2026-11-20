#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace dr {

enum class MidiVoice : std::uint8_t {
    Nokia3110cFirmware = 0,
    LloydBank = 1,
};

enum class SoundId : std::uint8_t {
    Switch = 0,
    Riddle = 1,
    Death = 2,
    ChestSearch = 3,
    ChestOpen = 4,
    HeroHurt = 5,
    HammerBlocked = 6,
    Mine = 7,
    Working = 8,
    Checkpoint = 9,
    EnemyHurt = 10,
    Break = 11,
    Hooking = 12,
    Water = 13,
    Boulder = 14,
    LevelClear = 15,
    AngkorTheme = 16,
    BavariaTheme = 17,
    SiberiaTheme = 18,
    TitleTheme = 19,
    GameOverTheme = 20,
};

class AudioBackend {
public:
    virtual ~AudioBackend() = default;

    virtual bool play_midi(std::span<const std::uint8_t> midi) = 0;
    virtual bool set_midi_voice(MidiVoice voice) = 0;
    virtual void stop() = 0;
    [[nodiscard]] virtual bool is_playing() const = 0;
    [[nodiscard]] virtual bool is_sequence_playing() const { return is_playing(); }
};

class AudioSystem final {
public:
    static constexpr std::size_t kSoundCount = 21;

    explicit AudioSystem(
        const std::filesystem::path& resource_root,
        std::unique_ptr<AudioBackend> backend = {});

    void set_enabled(bool enabled);
    [[nodiscard]] bool set_midi_voice(MidiVoice voice);
    [[nodiscard]] bool enabled() const noexcept;
    [[nodiscard]] MidiVoice midi_voice() const noexcept;
    [[nodiscard]] bool ready() const noexcept;
    [[nodiscard]] const std::string& error() const noexcept;

    [[nodiscard]] bool play(SoundId sound, std::uint64_t now_ms);
    void stop();
    void tick(std::uint64_t now_ms);

    [[nodiscard]] std::optional<SoundId> current_sound() const noexcept;
    [[nodiscard]] std::size_t sound_size(SoundId sound) const noexcept;
    [[nodiscard]] static int priority(SoundId sound) noexcept;
    [[nodiscard]] static SoundId world_theme(std::size_t world_index) noexcept;

private:
    std::vector<std::vector<std::uint8_t>> sounds_;
    std::unique_ptr<AudioBackend> backend_;
    std::optional<SoundId> current_sound_;
    int current_priority_ = 0;
    std::uint64_t current_started_at_ms_ = 0;
    bool enabled_ = true;
    MidiVoice midi_voice_ = MidiVoice::Nokia3110cFirmware;
    std::string error_;
};

}  // namespace dr
