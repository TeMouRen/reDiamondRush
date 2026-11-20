#include "audio/soundfont_midi_renderer.hpp"

#include <algorithm>
#include <fstream>
#include <limits>

#define TSF_IMPLEMENTATION
#include "tsf.h"
#define TML_IMPLEMENTATION
#include "tml.h"

namespace dr {

namespace {

constexpr int kChannelCount = 16;
constexpr int kDrumChannel = 9;
constexpr int kReleaseTailMs = 1500;
constexpr std::uint64_t kMaximumDurationMs = 5u * 60u * 1000u;

std::vector<std::uint8_t> read_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) {
        return {};
    }
    const auto size = input.tellg();
    if (size <= 0 || size > std::numeric_limits<int>::max()) {
        return {};
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    input.seekg(0);
    input.read(reinterpret_cast<char*>(bytes.data()), size);
    return input ? bytes : std::vector<std::uint8_t>{};
}

void apply_message(tsf* synth, const tml_message& message) {
    const auto channel = static_cast<int>(message.channel);
    const auto value = [](char byte) {
        return static_cast<int>(static_cast<unsigned char>(byte));
    };

    switch (message.type) {
    case TML_PROGRAM_CHANGE:
        tsf_channel_set_presetnumber(
            synth, channel, value(message.program), channel == kDrumChannel);
        break;
    case TML_NOTE_ON:
        if (value(message.velocity) == 0) {
            tsf_channel_note_off(synth, channel, value(message.key));
        } else {
            tsf_channel_note_on(
                synth,
                channel,
                value(message.key),
                static_cast<float>(value(message.velocity)) / 127.0f);
        }
        break;
    case TML_NOTE_OFF:
        tsf_channel_note_off(synth, channel, value(message.key));
        break;
    case TML_PITCH_BEND:
        tsf_channel_set_pitchwheel(synth, channel, message.pitch_bend);
        break;
    case TML_CONTROL_CHANGE:
        tsf_channel_midi_control(
            synth, channel, value(message.control), value(message.control_value));
        break;
    default:
        break;
    }
}

void render_frames(tsf* synth, PcmAudio& audio, std::uint64_t frame_count) {
    constexpr std::uint64_t kBlockFrames = 4096;
    while (frame_count != 0) {
        const auto frames = static_cast<int>(std::min(frame_count, kBlockFrames));
        const auto old_size = audio.samples.size();
        audio.samples.resize(old_size + static_cast<std::size_t>(frames * audio.channels));
        tsf_render_short(synth, audio.samples.data() + old_size, frames, 0);
        frame_count -= static_cast<std::uint64_t>(frames);
    }
}

}  // namespace

struct SoundFontMidiRenderer::Impl {
    std::vector<std::uint8_t> soundfont_bytes;
    tsf* soundfont = nullptr;
    std::string error;

    ~Impl() {
        if (soundfont != nullptr) {
            tsf_close(soundfont);
        }
    }
};

SoundFontMidiRenderer::SoundFontMidiRenderer(
    const std::filesystem::path& soundfont_path)
    : impl_(std::make_unique<Impl>()) {
    impl_->soundfont_bytes = read_file(soundfont_path);
    if (impl_->soundfont_bytes.empty()) {
        impl_->error = "SoundFont is missing or empty";
        return;
    }
    impl_->soundfont = tsf_load_memory(
        impl_->soundfont_bytes.data(),
        static_cast<int>(impl_->soundfont_bytes.size()));
    if (impl_->soundfont == nullptr) {
        impl_->error = "SoundFont could not be decoded";
    }
}

SoundFontMidiRenderer::~SoundFontMidiRenderer() = default;

bool SoundFontMidiRenderer::ready() const noexcept {
    return impl_->soundfont != nullptr;
}

const std::string& SoundFontMidiRenderer::error() const noexcept {
    return impl_->error;
}

std::optional<PcmAudio> SoundFontMidiRenderer::render(
    std::span<const std::uint8_t> midi,
    int sample_rate) const {
    if (!ready() || midi.empty() || midi.size() > std::numeric_limits<int>::max() ||
        sample_rate <= 0) {
        return std::nullopt;
    }

    tml_message* messages = tml_load_memory(midi.data(), static_cast<int>(midi.size()));
    if (messages == nullptr) {
        return std::nullopt;
    }
    tsf* synth = tsf_copy(impl_->soundfont);
    if (synth == nullptr) {
        tml_free(messages);
        return std::nullopt;
    }

    tsf_set_output(synth, TSF_STEREO_INTERLEAVED, sample_rate, -3.0f);
    for (int channel = 0; channel < kChannelCount; ++channel) {
        tsf_channel_set_presetnumber(synth, channel, 0, channel == kDrumChannel);
    }

    PcmAudio audio;
    audio.sample_rate = sample_rate;
    std::uint64_t current_frame = 0;
    for (const tml_message* message = messages; message != nullptr; message = message->next) {
        if (message->time > kMaximumDurationMs) {
            tsf_close(synth);
            tml_free(messages);
            return std::nullopt;
        }
        const auto target_frame =
            static_cast<std::uint64_t>(message->time) * static_cast<std::uint64_t>(sample_rate) /
            1000u;
        if (target_frame > current_frame) {
            render_frames(synth, audio, target_frame - current_frame);
            current_frame = target_frame;
        }
        apply_message(synth, *message);
    }
    audio.sequence_frames = current_frame;
    render_frames(
        synth,
        audio,
        static_cast<std::uint64_t>(sample_rate) * kReleaseTailMs / 1000u);

    tsf_close(synth);
    tml_free(messages);
    return audio.samples.empty() ? std::nullopt : std::optional<PcmAudio>{std::move(audio)};
}

}  // namespace dr
