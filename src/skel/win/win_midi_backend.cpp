#include "skel/win/win_midi_backend.hpp"

#include <fstream>
#include <system_error>

#include <windows.h>
#include <mmsystem.h>

namespace dr::win {

WinMidiBackend::WinMidiBackend(const std::filesystem::path& resource_root)
    : soundfont_paths_{
          resource_root / "soundfonts" / "13-nokiaLyd-3110c-Firmware.sf2",
          resource_root / "soundfonts" / "05-Lloyd-Bank.sf2"} {
    auto renderer = std::make_unique<SoundFontMidiRenderer>(
        soundfont_paths_[voice_index(midi_voice_)]);
    if (renderer->ready()) {
        renderer_ = std::move(renderer);
    }
    const auto directory = std::filesystem::temp_directory_path() / "DiamondRushPort";
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    const auto process_id = std::to_wstring(GetCurrentProcessId());
    midi_path_ = directory / (L"playback-" + process_id + L".mid");
    alias_ = L"diamond_rush_port_" + process_id;
}

WinMidiBackend::~WinMidiBackend() {
    stop();
    std::error_code error;
    std::filesystem::remove(midi_path_, error);
}

bool WinMidiBackend::play_midi(std::span<const std::uint8_t> midi) {
    stop();
    if (midi.empty()) {
        return false;
    }
    if (renderer_ && play_soundfont(midi)) {
        return true;
    }
    return play_mci(midi);
}

bool WinMidiBackend::set_midi_voice(MidiVoice voice) {
    if (voice == midi_voice_) {
        return true;
    }
    auto renderer = std::make_unique<SoundFontMidiRenderer>(
        soundfont_paths_[voice_index(voice)]);
    if (!renderer->ready()) {
        // Keep the current voice and renderer intact.  A missing optional
        // SoundFont must not be reported as a successful preference change
        // while silently changing playback to the MCI fallback.
        return false;
    }
    stop();
    renderer_ = std::move(renderer);
    pcm_cache_.clear();
    midi_voice_ = voice;
    return true;
}

bool WinMidiBackend::play_soundfont(std::span<const std::uint8_t> midi) {
    const auto key = midi_key(midi);
    auto cached = pcm_cache_.find(key);
    if (cached == pcm_cache_.end()) {
        auto rendered = renderer_->render(midi);
        if (!rendered) {
            return false;
        }
        cached = pcm_cache_.emplace(key, std::move(*rendered)).first;
    }
    playing_pcm_ = &cached->second;

    WAVEFORMATEX format{};
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = static_cast<WORD>(playing_pcm_->channels);
    format.nSamplesPerSec = static_cast<DWORD>(playing_pcm_->sample_rate);
    format.wBitsPerSample = 16;
    format.nBlockAlign = static_cast<WORD>(format.nChannels * format.wBitsPerSample / 8u);
    format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
    if (waveOutOpen(&wave_out_, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        wave_out_ = nullptr;
        playing_pcm_ = nullptr;
        return false;
    }

    wave_header_ = {};
    wave_header_.lpData = reinterpret_cast<LPSTR>(
        const_cast<std::int16_t*>(playing_pcm_->samples.data()));
    wave_header_.dwBufferLength =
        static_cast<DWORD>(playing_pcm_->samples.size() * sizeof(std::int16_t));
    if (waveOutPrepareHeader(wave_out_, &wave_header_, sizeof(wave_header_)) !=
        MMSYSERR_NOERROR) {
        waveOutClose(wave_out_);
        wave_out_ = nullptr;
        playing_pcm_ = nullptr;
        return false;
    }
    wave_header_prepared_ = true;
    if (waveOutWrite(wave_out_, &wave_header_, sizeof(wave_header_)) != MMSYSERR_NOERROR) {
        stop();
        return false;
    }
    return true;
}

std::uint64_t WinMidiBackend::midi_key(std::span<const std::uint8_t> midi) noexcept {
    constexpr std::uint64_t offset_basis = 14695981039346656037ull;
    constexpr std::uint64_t prime = 1099511628211ull;
    auto hash = offset_basis;
    for (const auto byte : midi) {
        hash ^= byte;
        hash *= prime;
    }
    hash ^= midi.size();
    return hash * prime;
}

std::size_t WinMidiBackend::voice_index(MidiVoice voice) noexcept {
    return voice == MidiVoice::LloydBank ? 1u : 0u;
}

bool WinMidiBackend::play_mci(std::span<const std::uint8_t> midi) {

    std::ofstream output(midi_path_, std::ios::binary | std::ios::trunc);
    if (!output) {
        return false;
    }
    output.write(
        reinterpret_cast<const char*>(midi.data()),
        static_cast<std::streamsize>(midi.size()));
    output.close();
    if (!output) {
        return false;
    }

    const auto open_command = L"open \"" + midi_path_.wstring() +
        L"\" type sequencer alias " + alias_;
    if (mciSendStringW(open_command.c_str(), nullptr, 0, nullptr) != 0) {
        return false;
    }
    mci_opened_ = true;
    const auto play_command = L"play " + alias_;
    if (mciSendStringW(play_command.c_str(), nullptr, 0, nullptr) != 0) {
        stop();
        return false;
    }
    return true;
}

void WinMidiBackend::stop() {
    if (wave_out_ != nullptr) {
        waveOutReset(wave_out_);
        if (wave_header_prepared_) {
            waveOutUnprepareHeader(wave_out_, &wave_header_, sizeof(wave_header_));
        }
        waveOutClose(wave_out_);
        wave_out_ = nullptr;
        wave_header_prepared_ = false;
        wave_header_ = {};
        playing_pcm_ = nullptr;
    }
    if (mci_opened_) {
        const auto stop_command = L"stop " + alias_;
        mciSendStringW(stop_command.c_str(), nullptr, 0, nullptr);
        const auto close_command = L"close " + alias_;
        mciSendStringW(close_command.c_str(), nullptr, 0, nullptr);
        mci_opened_ = false;
    }
}

bool WinMidiBackend::is_sequence_playing() const {
    if (!wave_out_ || !playing_pcm_ || (wave_header_.dwFlags & WHDR_DONE) != 0) {
        return is_playing();
    }
    MMTIME pos{};
    pos.wType = TIME_SAMPLES;
    if (waveOutGetPosition(wave_out_, &pos, sizeof(pos)) != MMSYSERR_NOERROR) {
        return true;
    }
    const auto end = playing_pcm_->sequence_frames;
    switch (pos.wType) {
    case TIME_SAMPLES: return pos.u.sample < end;
    case TIME_BYTES: return pos.u.cb < end * playing_pcm_->channels * sizeof(std::int16_t);
    case TIME_MS: return static_cast<std::uint64_t>(pos.u.ms) * playing_pcm_->sample_rate < end * 1000;
    default: return true;
    }
}

bool WinMidiBackend::is_playing() const {
    if (wave_out_ != nullptr) {
        return (wave_header_.dwFlags & WHDR_DONE) == 0;
    }
    if (!mci_opened_) {
        return false;
    }
    wchar_t mode[32]{};
    const auto command = L"status " + alias_ + L" mode";
    return mciSendStringW(command.c_str(), mode, 32, nullptr) == 0 &&
        std::wstring_view(mode) == L"playing";
}

}  // namespace dr::win
