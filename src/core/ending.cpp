#include "core/runtime.hpp"

#include <algorithm>
#include <array>
#include <sstream>

namespace dr {

void Runtime::begin_ending() {
    frame_.ending = {};
    ending_started_at_ = ending_updated_at_ = frame_.menu.visual_tick;
    frame_.menu.screen = ScreenState::Ending;
    input_ = {};
    no_keys_pressed_ = true;
}

void Runtime::update_ending() {
    auto& menu = frame_.menu;
    auto& ending = frame_.ending;
    while (ending_updated_at_ < menu.visual_tick) {
        ++ending_updated_at_;
        if (menu.screen == ScreenState::Credits) {
            auto& scroll = ending.credits_scroll;
            if (input_.up && scroll >= 240) {
                scroll = std::max(240, scroll - 3);
            } else {
                scroll += !input_.up && input_.down ? 3 : 1;
            }
            const auto last_line = std::max(0, static_cast<int>(ending.credits_lines.size()) - 1);
            if (scroll >= 340 + last_line * 17) {
                scroll = 0;
            }
            continue;
        }

        // Each tick is 50 ms, as in the original ending loop.
        const auto age = ending_updated_at_ - ending_started_at_;
        switch (ending.phase) {
        case EndingPhase::Seal:
            if (age < 60) {
                continue;
            }
            ending.phase = EndingPhase::Flash;
            break;
        case EndingPhase::Flash:
            ending.wheel_visible = age % 6 < 3;
            if (!ending.wheel_visible) {
                ending.flash_color = (ending.flash_color + 0x199999u) & 0xFFFFFFu;
            }
            if (age < 100) {
                continue;
            }
            ending.phase = EndingPhase::Shake;
            ending.wheel_visible = true;
            break;
        case EndingPhase::Shake: {
            constexpr std::array offsets{0, 2, 4, 2, 0, -2, -4, -2};
            ending.offset_y = offsets[age % offsets.size()];
            if (age < 200) {
                continue;
            }
            ending.phase = EndingPhase::Still;
            ending.offset_y = 0;
            break;
        }
        case EndingPhase::Still:
            // Two one-second holds, with three idle updates between them.
            if (age < 43) {
                continue;
            }
            ending.phase = EndingPhase::Rain;
            static_cast<void>(audio_.play(SoundId::TitleTheme,
                static_cast<std::uint64_t>(elapsed_seconds_ * 1000.0)));
            break;
        case EndingPhase::Rain:
            ++ending.rain_ticks;
            if (age < 300) {
                continue;
            }
            ending.phase = EndingPhase::Congratulations;
            break;
        case EndingPhase::Congratulations: {
            ++ending.rain_ticks;
            if (age < 241) {
                continue;
            }
            menu.screen = ScreenState::Credits;
            audio_.stop();
            std::string error;
            if (const auto entry = read_pack_entry(asset_report_.root / "cr.f", 0, error)) {
                std::istringstream credits(std::string(entry->begin(), entry->end()));
                for (std::string line; std::getline(credits, line);) {
                    if (!line.empty() && line.back() == '\r') {
                        line.pop_back();
                    }
                    if (const auto version = line.find("$.$.$"); version != std::string::npos) {
                        line.replace(version, 5, game_version_);
                    }
                    ending.credits_lines.push_back(std::move(line));
                }
            }
            break;
        }
        }
        ending_started_at_ = ending_updated_at_;
    }
}

}  // namespace dr
