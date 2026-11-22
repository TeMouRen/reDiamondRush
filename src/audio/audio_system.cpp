#include "audio/audio_system.hpp"

#include <algorithm>
#include <array>
#include <utility>

#include "core/asset_report.hpp"

namespace dr {

namespace {

class SilentAudioBackend final : public AudioBackend {
public:
    bool play_midi(std::span<const std::uint8_t> midi) override {
        playing_ = !midi.empty();
        return playing_;
    }

    bool set_midi_voice(MidiVoice) override {
        return true;
    }

    void stop() override {
        playing_ = false;
    }

    [[nodiscard]] bool is_playing() const override {
        return playing_;
    }

private:
    bool playing_ = false;
};

std::size_t sound_index(SoundId sound) {
    return static_cast<std::size_t>(sound);
}

bool is_reusable_short_effect(SoundId sound) {
    switch (sound) {
    case SoundId::Switch:
    case SoundId::HeroHurt:
    case SoundId::HammerBlocked:
    case SoundId::Mine:
    case SoundId::Working:
    case SoundId::EnemyHurt:
    case SoundId::Break:
    case SoundId::Hooking:
    case SoundId::Water:
        return true;
    // A second landing needs a fresh MIDI attack, even during the first one's tail.
    case SoundId::Boulder:
        return false;
    default:
        return false;
    }
}

}  // namespace

AudioSystem::AudioSystem(
    const std::filesystem::path& resource_root,
    std::unique_ptr<AudioBackend> backend)
    : backend_(backend ? std::move(backend) : std::make_unique<SilentAudioBackend>()) {
    sounds_.reserve(kSoundCount);
    for (std::size_t index = 0; index < kSoundCount; ++index) {
        std::string read_error;
        auto midi = read_pack_entry(resource_root / "snd.f", index, read_error);
        if (!midi || midi->size() < 4 ||
            !std::equal(midi->begin(), midi->begin() + 4, "MThd")) {
            error_ = read_error.empty()
                ? "snd.f entry " + std::to_string(index) + " is not MIDI data"
                : std::move(read_error);
            sounds_.clear();
            return;
        }
        sounds_.push_back(std::move(*midi));
    }
}

void AudioSystem::set_enabled(bool enabled) {
    if (enabled_ == enabled) {
        return;
    }
    enabled_ = enabled;
    if (!enabled_) {
        stop();
    }
}

bool AudioSystem::set_midi_voice(MidiVoice voice) {
    if (midi_voice_ == voice) {
        return true;
    }
    stop();
    if (!backend_->set_midi_voice(voice)) {
        return false;
    }
    midi_voice_ = voice;
    return true;
}

bool AudioSystem::enabled() const noexcept {
    return enabled_;
}

MidiVoice AudioSystem::midi_voice() const noexcept {
    return midi_voice_;
}

bool AudioSystem::ready() const noexcept {
    return sounds_.size() == kSoundCount;
}

const std::string& AudioSystem::error() const noexcept {
    return error_;
}

bool AudioSystem::play(SoundId sound, std::uint64_t now_ms) {
    if (!enabled_ || !ready()) {
        return false;
    }

    const auto index = sound_index(sound);
    if (index >= sounds_.size()) {
        return false;
    }

    const int requested_priority = priority(sound);
    if (current_sound_) {
        const auto elapsed = now_ms >= current_started_at_ms_
            ? now_ms - current_started_at_ms_
            : current_started_at_ms_ - now_ms;
        // MIDP reuses the active player for repeated Mine and Break requests.
        // A new hit can play after the MIDI sequence ends, during its SF2 tail.
        const bool check_sequence =
            *current_sound_ == SoundId::Mine || *current_sound_ == SoundId::Break;
        const bool sequence_active = !check_sequence || backend_->is_sequence_playing();
        if (sequence_active && current_priority_ >= requested_priority &&
            (current_priority_ != requested_priority || elapsed <= 50)) {
            return false;
        }
        if (sequence_active && *current_sound_ == sound && is_reusable_short_effect(sound) &&
            backend_->is_playing()) {
            // The original reuses the running MIDI player for repeated short effects.
            current_started_at_ms_ = now_ms;
            return true;
        }
        stop();
    }

    if (!backend_->play_midi(sounds_[index])) {
        return false;
    }
    current_sound_ = sound;
    current_priority_ = requested_priority;
    current_started_at_ms_ = now_ms;
    return true;
}

void AudioSystem::stop() {
    backend_->stop();
    current_sound_.reset();
    current_priority_ = 0;
}

void AudioSystem::tick(std::uint64_t) {
    if (current_sound_ && !backend_->is_playing()) {
        stop();
    }
}

std::optional<SoundId> AudioSystem::current_sound() const noexcept {
    return current_sound_;
}

std::size_t AudioSystem::sound_size(SoundId sound) const noexcept {
    const auto index = sound_index(sound);
    return index < sounds_.size() ? sounds_[index].size() : 0;
}

int AudioSystem::priority(SoundId sound) noexcept {
    switch (sound) {
    case SoundId::Riddle:
    case SoundId::Death:
    case SoundId::ChestOpen:
    case SoundId::LevelClear:
    case SoundId::AngkorTheme:
    case SoundId::BavariaTheme:
    case SoundId::SiberiaTheme:
    case SoundId::TitleTheme:
    case SoundId::GameOverTheme:
        return 30;
    case SoundId::ChestSearch:
    case SoundId::Mine:
    case SoundId::Working:
    case SoundId::Checkpoint:
    case SoundId::Break:
    case SoundId::Hooking:
    case SoundId::Water:
        return 20;
    case SoundId::Switch:
    case SoundId::HeroHurt:
    case SoundId::HammerBlocked:
    case SoundId::EnemyHurt:
    case SoundId::Boulder:
        return 10;
    }
    return 0;
}

SoundId AudioSystem::world_theme(std::size_t world_index) noexcept {
    constexpr std::array themes{
        SoundId::AngkorTheme,
        SoundId::BavariaTheme,
        SoundId::SiberiaTheme,
    };
    return themes[std::min(world_index, themes.size() - 1)];
}

}  // namespace dr
