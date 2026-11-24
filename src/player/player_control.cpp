#include "core/runtime.hpp"

#include <algorithm>

#include "audio/level_sounds.hpp"
#include "world/level_detail.hpp"
#include "player/animation_rules.hpp"

namespace dr {

bool Runtime::gameplay_input_gated() const noexcept {
    if (!gameplay_) {
        return true;
    }
    return story_.active() || gameplay_->has_story_request() ||
        gameplay_->prologue_player_hidden() || gameplay_->player_motion_ticks() > 0 ||
        gameplay_->hurt_ticks() > 0 || gameplay_->burn_ticks() > 0 ||
        gameplay_->death_ticks() > 0 || gameplay_->suicide_ticks() > 0 ||
        gameplay_->health() == 0 || gameplay_->entering() ||
        gameplay_->exiting() || gameplay_->combat_gate_cutscene_active() ||
        gameplay_->chest_opening() || gameplay_->has_treasure_completion() || gameplay_->actioning();
}

void Runtime::process_gameplay_input(bool gated_before_step) {
    if (!gameplay_ || frame_.menu.screen != ScreenState::Game) {
        return;
    }
    if (story_.active()) {
        gameplay_action_pending_ = false;
        gameplay_suicide_pending_ = false;
        return;
    }
    const bool action_pressed = gameplay_action_pending_;
    const bool suicide_pressed = gameplay_suicide_pending_;
    if (gameplay_->player_frozen()) {
        const auto struggle_direction = held_move_direction();
        if (struggle_direction || action_pressed) {
            // Frozen input precedes the ordinary walking/turning gates in
            // handleKeyPresses(), including during the shell's fall.
            if (struggle_direction) {
                static_cast<void>(gameplay_->move(*struggle_direction));
            } else {
                static_cast<void>(gameplay_->activate(MoveDirection::Down));
            }
            // Java consumes all key bits here. The Windows shell filters
            // repeated WM_KEYDOWN messages, so a held key cannot count again
            // or turn into a walking input after the fifth struggle.
            input_ = {};
            gameplay_action_pending_ = false;
            gameplay_suicide_pending_ = false;
            update_player_pose();
        }
        return;
    }
    const auto next_move = held_move_direction();
    if (gated_before_step) {
        // handleKeyPresses() consumes KEY_OK as soon as no direction bit is
        // selected, even when UVoid() still refuses the action. A held
        // direction remains live and may retry on a later logical frame.
        if (!next_move && action_pressed) {
            gameplay_action_pending_ = false;
        }
        return;
    }
    if (next_move) {
        const auto requested_facing = *next_move == MoveDirection::Up ? 1u :
            *next_move == MoveDirection::Right ? 2u :
            *next_move == MoveDirection::Down ? 3u : 4u;
        const bool turn_requested =
            frame_.menu.player_facing != requested_facing &&
            input_turn_cooldown_ticks_ == 0;
        move_player(*next_move, turn_requested);
        return;
    }

    const bool input_gated_after_step = gameplay_input_gated();
    if (action_pressed) {
        // Java checks direction bits before KEY_OK. Once no direction bit is
        // present, the KEY_OK branch clears keysPressed immediately; UVoid()
        // may still reject the resulting action while movement or another
        // gate is active, but it is not queued for a later frame.
        gameplay_action_pending_ = false;
        if (!input_gated_after_step) {
            handle_action();
        }
        return;
    }
    if (suicide_pressed) {
        if (input_gated_after_step) {
            return;
        }
        gameplay_suicide_pending_ = false;
        handle_press(0x08);
        return;
    }
    if (input_gated_after_step) {
        return;
    }
    if (!gameplay_->player_frozen()) {
        // UVoid() reaches case 0 only when no direction/action branch was
        // selected; a tool action uses aByte 5/6 and must not reset aXInt.
        gameplay_->reset_push_hold_counter();
    }
    if (frame_.menu.player_animation >= 4 &&
        frame_.menu.player_crush_ticks == 0) {
        set_player_animation(static_cast<std::uint8_t>(
            frame_.menu.player_facing - 1));
    }
}

void Runtime::move_player(MoveDirection direction, bool turn_requested) {
    if (!gameplay_) {
        return;
    }
    if (gameplay_->player_motion_ticks() > 0 ||
        gameplay_->hurt_ticks() > 0 || gameplay_->burn_ticks() > 0 || gameplay_->death_ticks() > 0 ||
        gameplay_->suicide_ticks() > 0 ||
        gameplay_->health() == 0 ||
        gameplay_->entering() || gameplay_->exiting() ||
        gameplay_->combat_gate_cutscene_active() ||
        gameplay_->chest_opening() || gameplay_->actioning()) {
        return;
    }
    const auto facing = direction == MoveDirection::Up ? 1u :
        direction == MoveDirection::Right ? 2u :
        direction == MoveDirection::Down ? 3u : 4u;
    if (turn_requested && frame_.menu.player_facing != facing) {
        frame_.menu.player_facing = static_cast<std::uint8_t>(facing);
        set_player_animation(static_cast<std::uint8_t>(facing - 1u));
        gameplay_->begin_player_turn(direction);
        gameplay_->mark_player_input_committed_after_world_step();
        frame_.menu.last_move_blocked = false;
        update_player_pose();
        return;
    }
    const bool player_was_frozen = gameplay_->player_frozen();
    const auto result = gameplay_->move(direction);
    if (!player_was_frozen) {
        frame_.menu.player_facing = static_cast<std::uint8_t>(facing);
    }
    gameplay_->mark_player_input_committed_after_world_step();
    if (result == MoveResult::Pushed) {
        set_player_animation(direction == MoveDirection::Right ? 8u : 9u);
    } else if (result == MoveResult::Moved || result == MoveResult::Collected ||
               result == MoveResult::Completed) {
        set_player_animation(static_cast<std::uint8_t>(facing + 3u));
    } else if (result == MoveResult::Damaged) {
        if (gameplay_->player_motion_ticks() > 0) {
            const auto knockback = gameplay_->player_motion_direction();
            frame_.menu.player_facing = knockback == MoveDirection::Up ? 1u :
                knockback == MoveDirection::Right ? 2u :
                knockback == MoveDirection::Down ? 3u : 4u;
        }
        set_player_animation(10);
    } else if (result == MoveResult::Blocked) {
        if (gameplay_->push_attempted() &&
            (direction == MoveDirection::Left ||
             direction == MoveDirection::Right)) {
            // cGame.a(dx, dy, false) still selects the push animation when
            // the two-cell destination test fails. The hero stays put while
            // a vertically moving rock continues its own motion.
            set_player_animation(direction == MoveDirection::Right ? 8u : 9u);
        } else {
            set_player_animation(static_cast<std::uint8_t>(facing - 1u));
        }
    }
    frame_.menu.last_move_blocked = result == MoveResult::Blocked;
    update_player_pose();
    play_gameplay_events(static_cast<std::uint64_t>(elapsed_seconds_ * 1000.0));
    // A move that changes screens bypasses the tick's frame publication.
    if (result != MoveResult::Completed && result != MoveResult::Died) {
        return;
    }
    publish_gameplay_frame();
    persist_immediate_level_progress();
    if (result == MoveResult::Completed) {
        complete_active_level();
    } else {
        frame_.menu.screen = ScreenState::GameOver;
        frame_.menu.selected_item = 0;
    }
}

void Runtime::play_gameplay_events(std::uint64_t now_ms) {
    if (!gameplay_) {
        return;
    }
    for (const auto event : gameplay_->take_events()) {
        const auto sound = sound_for_gameplay_event(event);
        static_cast<void>(audio_.play(sound, now_ms));
    }
}

std::optional<MoveDirection> Runtime::held_move_direction() const noexcept {
    if (input_.up) {
        return MoveDirection::Up;
    }
    if (input_.down) {
        return MoveDirection::Down;
    }
    if (input_.left) {
        return MoveDirection::Left;
    }
    if (input_.right) {
        return MoveDirection::Right;
    }
    return std::nullopt;
}

void Runtime::restore_checkpoint() {
    if (!gameplay_) {
        load_active_level();
        return;
    }
    gameplay_->restore_checkpoint();
    reset_story();
    gameplay_step_accumulator_ = 0.0;
    frame_.menu.last_move_blocked = false;
    update_player_pose();
    publish_gameplay_frame();
    play_level_theme();
    frame_.menu.screen = ScreenState::Game;
    frame_.menu.selected_item = 0;
}

void Runtime::finish_checkpoint_restore() {
    reset_story();
    gameplay_step_accumulator_ = 0.0;
    frame_.menu.last_move_blocked = false;
    // cGame.method_347() displays animation 2 during the restore effect but
    // writes field_233 direction 2, so the next right input must not turn first.
    frame_.menu.player_facing = 2;
    update_player_pose();
    set_player_animation(2);
    publish_gameplay_frame();
    frame_.menu.screen = ScreenState::Game;
    frame_.menu.selected_item = 0;
}

void Runtime::play_level_theme() {
    audio_.stop();
    static_cast<void>(audio_.play(
        AudioSystem::world_theme(frame_.menu.world_index),
        static_cast<std::uint64_t>(elapsed_seconds_ * 1000.0)));
}

void Runtime::update_player_pose() {
    if (gameplay_->burn_ticks() > 0) {
        set_player_animation(64);
    } else if (gameplay_->player_frozen()) {
        set_player_animation(0);
    } else if (gameplay_->hurt_ticks() > 0) {
        set_player_animation(10);
    } else if (gameplay_->death_ticks() > 0) {
        set_player_animation(12);
    } else if (gameplay_->suicide_ticks() > 0) {
        set_player_animation(19);
    } else if (gameplay_->crush_ticks() > 0 &&
               (gameplay_->player_turning() || gameplay_->player_motion_ticks() == 0)) {
        set_player_animation(11);
    } else if (gameplay_->entering() || gameplay_->exiting()) {
        const auto direction = gameplay_->transition_direction();
        const auto facing = direction == MoveDirection::Up ? 1u :
            direction == MoveDirection::Right ? 2u :
            direction == MoveDirection::Down ? 3u : 4u;
        frame_.menu.player_facing = static_cast<std::uint8_t>(facing);
        set_player_animation(static_cast<std::uint8_t>(facing + 3u));
    } else if (gameplay_->chest_searching()) {
        set_player_animation(gameplay_->chest_search_animation());
    } else if (gameplay_->chest_displaying_reward()) {
        set_player_animation(47);
    } else if (gameplay_->actioning()) {
        const auto direction = gameplay_->action_direction();
        const auto facing = direction == MoveDirection::Up ? 1u :
            direction == MoveDirection::Right ? 2u :
            direction == MoveDirection::Down ? 3u : 4u;
        frame_.menu.player_facing = static_cast<std::uint8_t>(facing);
        set_player_animation(gameplay_->action_animation());
    } else if (frame_.menu.player_animation == 64) {
        set_player_animation(static_cast<std::uint8_t>(frame_.menu.player_facing - 1));
    } else if (player_action_animation_is_finite(
                   frame_.menu.player_animation)) {
        set_player_animation(static_cast<std::uint8_t>(frame_.menu.player_facing - 1));
    } else if (frame_.menu.player_animation == 10 ||
               frame_.menu.player_animation == 12 ||
               frame_.menu.player_animation == 19 ||
               frame_.menu.player_animation == 40 ||
               frame_.menu.player_animation == 47 ||
               frame_.menu.player_animation == 48) {
        set_player_animation(static_cast<std::uint8_t>(frame_.menu.player_facing - 1));
    }
}

void Runtime::set_player_animation(std::uint8_t animation) {
    if (gameplay_) {
        const auto& level = gameplay_->level();
        const auto player_x = gameplay_->player_x();
        const auto player_y = gameplay_->player_y();
        const bool interior = player_x > 0 && player_y > 0 &&
            player_x + 1 < level.width && player_y + 1 < level.height;
        if (interior) {
            const auto player_tile = static_cast<std::size_t>(player_x) +
                static_cast<std::size_t>(player_y) * level.width;
            const auto below_tile = player_tile + level.width;
            const auto environment_cell =
                player_tile < level.environment_tiles.size()
                ? level.environment_tiles[player_tile]
                : 0;
            animation = map_player_animation_request(
                animation,
                frame_.menu.player_facing,
                true,
                environment_cell,
                level.base_tiles[below_tile]);
        }
    }
    if (frame_.menu.player_animation == animation) {
        return;
    }
    frame_.menu.player_animation = animation;
    frame_.menu.player_animation_started_at = frame_.menu.visual_tick;
}

void Runtime::refresh_player_support() {
    if (!gameplay_) {
        return;
    }
    const auto& level = gameplay_->level();
    const auto player_x = gameplay_->player_x();
    const auto player_y = gameplay_->player_y();
    if (player_x == 0 || player_y == 0 ||
        player_x + 1 >= level.width || player_y + 1 >= level.height) {
        return;
    }
    const auto below = static_cast<std::size_t>(player_x) +
        static_cast<std::size_t>(player_y + 1) * level.width;
    player_has_support_ = static_cast<std::int8_t>(level.base_tiles[below]) >= 0;
}

void Runtime::post_update_player_animation() {
    const auto requested = post_update_player_animation_request(
        frame_.menu.player_animation,
        frame_.menu.player_facing,
        player_has_support_);
    set_player_animation(requested);
}

} // namespace dr
