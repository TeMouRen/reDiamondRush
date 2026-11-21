#include "core/runtime.hpp"

#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <utility>

#include "core/shop_rules.hpp"
#include "text/text_catalog.hpp"

namespace dr {

namespace {

constexpr std::string_view kPreferencesFileName = "preferences.bin";
constexpr std::array<std::uint8_t, 4> kPreferencesMagic{'D', 'R', 'P', 2};

constexpr std::uint8_t kShopOwnedText = 0;
constexpr std::uint8_t kShopBuyText = 6;
constexpr std::uint8_t kShopInsufficientDiamondsText = 41;

int handset_key(int key) noexcept {
    switch (key) {
    // Top row and numeric keypad, in the handset's layout.
    case '2': case 0x62: return 0x26; // Up
    case '4': case 0x64: return 0x25; // Left
    case '6': case 0x66: return 0x27; // Right
    case '8': case 0x68: return 0x28; // Down
    case '5': case 0x65: return 0x0D; // Fire / confirm
    case 0x6A: return 0x08;           // Keypad *
    default: return key;
    }
}

} // namespace

void Runtime::on_key_down(int vk_code) {
    vk_code = handset_key(vk_code);
    auto& screen = frame_.menu.screen;
    if (screen == ScreenState::LevelOverview) {
        if (vk_code == 'M' || vk_code == 0x1B) {
            screen = ScreenState::Game;
        }
        return;
    }
    if (frame_.menu.screen == ScreenState::Ending || frame_.menu.world_seal_gem ||
        (frame_.menu.screen == ScreenState::Game && gameplay_ &&
         gameplay_->celebrating_world_treasure())) {
        return;
    }
    if (frame_.menu.screen == ScreenState::Game && story_.active()) {
        if (vk_code == 0x20 || vk_code == 0x0D || vk_code == 0x58 || vk_code == 0x5A) {
            if (!input_.action) {
                story_.advance(static_cast<std::uint64_t>(elapsed_seconds_ * 1000.0));
            }
            input_.action = true;
        } else if (vk_code == 0x1B) {
            if (!input_.back) {
                story_.skip();
                if (!gameplay_ || !gameplay_->prologue_player_hidden()) {
                    frame_.story = story_.frame();
                }
            }
            input_.back = true;
        }
        return;
    }
    if (frame_.menu.screen == ScreenState::Game && gameplay_ &&
        gameplay_->prologue_player_hidden()) {
        return;
    }
    if (vk_code == 'M' && screen == ScreenState::Game && gameplay_ &&
        frame_.active_level && !gameplay_->has_story_request() &&
        !gameplay_->entering() && !gameplay_->exiting() &&
        !gameplay_->combat_gate_cutscene_active()) {
        input_ = {};
        no_keys_pressed_ = true;
        gameplay_action_pending_ = false;
        gameplay_suicide_pending_ = false;
        screen = ScreenState::LevelOverview;
        return;
    }
    switch (vk_code) {
    case 0x25:
    case 0x27:
    case 0x26:
    case 0x28:
    case 0x20:
    case 0x0D:
    case 0x58:
    case 0x5A:
    case 0x08:
    case 0x1B:
        no_keys_pressed_ = false;
        break;
    default:
        break;
    }
    if (frame_.menu.shop_purchase_notice) {
        switch (vk_code) {
        case 0x25:
            if (!input_.left) {
                input_.left = true;
                frame_.menu.shop_purchase_notice = false;
            }
            return;
        case 0x27:
            if (!input_.right) {
                input_.right = true;
                frame_.menu.shop_purchase_notice = false;
            }
            return;
        case 0x26:
            if (!input_.up) {
                input_.up = true;
                frame_.menu.shop_purchase_notice = false;
            }
            return;
        case 0x28:
            if (!input_.down) {
                input_.down = true;
                frame_.menu.shop_purchase_notice = false;
            }
            return;
        case 0x20:
        case 0x0D:
        case 0x58:
        case 0x5A:
            if (!input_.action) {
                input_.action = true;
                frame_.menu.shop_purchase_notice = false;
            }
            return;
        case 0x08:
            if (!input_.suicide) {
                input_.suicide = true;
                frame_.menu.shop_purchase_notice = false;
            }
            return;
        case 0x1B:
            if (!input_.back) {
                input_.back = true;
                frame_.menu.shop_purchase_notice = false;
            }
            return;
        default:
            break;
        }
    }
    switch (vk_code) {
    case 0x25:
        if (!input_.left) {
            if (frame_.menu.screen != ScreenState::Game || !gameplay_) {
                handle_press(vk_code);
            }
        }
        input_.left = true;
        break;
    case 0x27:
        if (!input_.right) {
            if (frame_.menu.screen != ScreenState::Game || !gameplay_) {
                handle_press(vk_code);
            }
        }
        input_.right = true;
        break;
    case 0x26:
        if (!input_.up) {
            if (frame_.menu.screen != ScreenState::Game || !gameplay_) {
                handle_press(vk_code);
            }
        }
        input_.up = true;
        break;
    case 0x28:
        if (!input_.down) {
            if (frame_.menu.screen != ScreenState::Game || !gameplay_) {
                handle_press(vk_code);
            }
        }
        input_.down = true;
        break;
    case 0x20:
    case 0x0D:
    case 0x58:
    case 0x5A:
        if (!input_.action) {
            if (frame_.menu.screen == ScreenState::Game && gameplay_) {
                gameplay_action_pending_ = true;
            } else {
                handle_press(vk_code);
            }
        }
        input_.action = true;
        break;
    case 0x08:
        if (!input_.suicide) {
            if (frame_.menu.screen == ScreenState::Game && gameplay_) {
                gameplay_suicide_pending_ = true;
            } else {
                handle_press(vk_code);
            }
        }
        input_.suicide = true;
        break;
    case 0x1B:
        if (!input_.back) {
            handle_press(vk_code);
        }
        input_.back = true;
        break;
    default:
        break;
    }
}

void Runtime::on_key_up(int vk_code) {
    vk_code = handset_key(vk_code);
    switch (vk_code) {
    case 0x25:
    case 0x27:
    case 0x26:
    case 0x28:
    case 0x20:
    case 0x0D:
    case 0x58:
    case 0x5A:
    case 0x08:
    case 0x1B:
        no_keys_pressed_ = true;
        break;
    default:
        break;
    }
    switch (vk_code) {
    case 0x25:
        input_.left = false;
        break;
    case 0x27:
        input_.right = false;
        break;
    case 0x26:
        input_.up = false;
        break;
    case 0x28:
        input_.down = false;
        break;
    case 0x20:
    case 0x0D:
    case 0x58:
    case 0x5A:
        input_.action = false;
        gameplay_action_pending_ = false;
        break;
    case 0x08:
        input_.suicide = false;
        gameplay_suicide_pending_ = false;
        break;
    case 0x1B:
        input_.back = false;
        break;
    default:
        break;
    }
}

void Runtime::begin_world_seal(std::size_t world) {
    auto& menu = frame_.menu;
    reset_story();
    audio_.stop();
    gameplay_.reset();
    frame_.active_level.reset();
    frame_.active_map.reset();
    menu.screen = ScreenState::WorldSelect;
    menu.selected_item = world;
    menu.world_seal_gem = WorldSealGem{world, menu.visual_tick};
}

void Runtime::update_world_seal() {
    auto& menu = frame_.menu;
    const auto& gem = *menu.world_seal_gem;
    if (menu.visual_tick - gem.started_at < static_cast<std::uint64_t>(gem.duration())) {
        return;
    }
    menu.world_seal_gem.reset();
    if ((menu.world_treasure_mask & 0x07u) == 0x07u) {
        begin_ending();
    }
}

void Runtime::handle_press(int vk_code) {
    if (frame_.menu.screen == ScreenState::LevelSelect && frame_.menu.world_map_move) {
        return;
    }
    if (vk_code == 0x08) {
        if (frame_.menu.screen == ScreenState::Game && gameplay_) {
            const auto animation = frame_.menu.player_animation;
            const auto stable_water_animation = static_cast<std::uint8_t>(
                35u + frame_.menu.player_facing);
            const auto animation_allows_suicide =
                animation <= 3 || animation == 34 || animation == 35 ||
                animation == stable_water_animation;
            if (!animation_allows_suicide || gameplay_->player_vanish_effect_active() ||
                gameplay_->health() == 0 || gameplay_->hurt_ticks() > 0 ||
                gameplay_->burn_ticks() > 0 ||
                gameplay_->death_ticks() > 0 || gameplay_->suicide_ticks() > 0 ||
                gameplay_->player_frozen() || gameplay_->entering() ||
                gameplay_->exiting() || gameplay_->chest_opening() ||
                gameplay_->actioning() || gameplay_->player_motion_ticks() > 0) {
                return;
            }
            const auto now_ms = static_cast<std::uint64_t>(elapsed_seconds_ * 1000.0);
            const auto player_tile = static_cast<std::size_t>(gameplay_->player_x()) +
                static_cast<std::size_t>(gameplay_->player_y()) * gameplay_->level().width;
            const auto on_checkpoint = player_tile < gameplay_->level().trigger_tiles.size() &&
                (gameplay_->level().trigger_tiles[player_tile] & 0xff) == 4;
            if (on_checkpoint) {
                gameplay_->restore_checkpoint_with_effect();
                static_cast<void>(gameplay_->take_events());
                finish_checkpoint_restore();
                return;
            }

            if (gameplay_->suicide()) {
                update_player_pose();
                play_gameplay_events(now_ms);
            }
        }
        return;
    }
    if (frame_.menu.screen == ScreenState::Title) {
        handle_action();
        return;
    }
    if (vk_code == 0x1B) {
        auto& menu = frame_.menu;
        if (menu.screen == ScreenState::Game) {
            menu.selected_item = 0;
            menu.screen = ScreenState::Pause;
        } else if (menu.screen == ScreenState::Pause) {
            menu.screen = ScreenState::Game;
        } else if (menu.screen == ScreenState::Help || menu.screen == ScreenState::Confirm) {
            menu.screen = menu.return_screen;
            menu.selected_item = menu.return_selected_item;
            menu.confirmation_action = ConfirmationAction::None;
        } else if (menu.screen == ScreenState::LevelComplete) {
            handle_action();
        } else if (menu.screen == ScreenState::GameOver) {
            restore_checkpoint();
        } else if (menu.screen == ScreenState::Shop) {
            menu.shop_selected_item = menu.selected_item;
            menu.screen = ScreenState::WorldSelect;
            menu.selected_item = 3;
        } else if (menu.screen == ScreenState::LevelPreview) {
            menu.screen = ScreenState::LevelSelect;
            menu.selected_item = menu.level_index;
        } else if (menu.screen == ScreenState::LevelSelect) {
            menu.screen = ScreenState::WorldSelect;
            menu.selected_item = menu.world_index;
            frame_.active_level.reset();
        } else if (menu.screen == ScreenState::WorldSelect) {
            menu.screen = ScreenState::MainMenu;
            menu.selected_item = menu.save_ready ? 0 : 1;
            frame_.active_map.reset();
        } else if (menu.screen == ScreenState::MainMenu) {
            begin_confirmation(ConfirmationAction::ExitGame, ScreenState::MainMenu);
        } else if (menu.screen != ScreenState::Title) {
            return_to_menu();
        }
        return;
    }

    if (vk_code == 0x25 || vk_code == 0x27 || vk_code == 0x26 || vk_code == 0x28) {
        if (frame_.menu.screen == ScreenState::Game && gameplay_) {
            return;
        }
        const int direction = vk_code == 0x25 ? -1 :
            vk_code == 0x27 ? 1 : vk_code == 0x26 ? -2 : 2;
        handle_navigation(direction);
        return;
    }
    if (vk_code == 0x20 || vk_code == 0x0D || vk_code == 0x58 || vk_code == 0x5A) {
        handle_action();
    }
}

void Runtime::handle_navigation(int direction) {
    auto& menu = frame_.menu;
    switch (menu.screen) {
    case ScreenState::Title:
        return;
    case ScreenState::MainMenu: {
        direction = direction < 0 ? -1 : 1;
        constexpr std::array<std::size_t, 4> main_menu_order{0, 1, 2, 4};
        auto position = std::find(
            main_menu_order.begin(), main_menu_order.end(), menu.selected_item);
        auto order_index = position == main_menu_order.end()
            ? 0
            : static_cast<int>(std::distance(main_menu_order.begin(), position));
        do {
            order_index = (order_index + direction + static_cast<int>(main_menu_order.size())) %
                static_cast<int>(main_menu_order.size());
            menu.selected_item = main_menu_order[static_cast<std::size_t>(order_index)];
        } while (!menu.save_ready && menu.selected_item == 0);
        break;
    }
    case ScreenState::WorldSelect: {
        constexpr std::array<std::array<int, 4>, 4> seal_move_direction{{
            {{-1, -1, 0, -1}},
            {{1, -1, 3, -1}},
            {{2, 2, -1, -1}},
            {{-1, 0, -1, 2}},
        }};
        const auto direction_index = direction == -2 ? 0u :
            direction == 1 ? 1u : direction == 2 ? 2u : 3u;
        const auto selected = std::min<std::size_t>(menu.selected_item, 3);
        const auto next = seal_move_direction[direction_index][selected];
        if (next >= 0) {
            menu.selected_item = static_cast<std::size_t>(next);
        }
        break;
    }
    case ScreenState::Shop:
        if (direction == -2 || direction == 2) {
            const auto step = direction < 0 ? -1 : 1;
            menu.selected_item = static_cast<std::size_t>(
                (static_cast<int>(menu.selected_item) + step + 4) % 4);
            menu.shop_selected_item = menu.selected_item;
            refresh_shop_state();
        }
        break;
    case ScreenState::LevelSelect: {
        navigate_world_map(direction);
        break;
    }
    case ScreenState::LevelPreview:
        if (direction != 0) {
            direction = direction < 0 ? -1 : 1;
            menu.selected_item = static_cast<std::size_t>(
                (static_cast<int>(menu.selected_item) + direction + 2) % 2);
        }
        break;
    case ScreenState::Pause:
        direction = direction < 0 ? -1 : 1;
        menu.selected_item = static_cast<std::size_t>(
            (static_cast<int>(menu.selected_item) + direction + 6) % 6);
        break;
    case ScreenState::LevelComplete:
    case ScreenState::Ending:
    case ScreenState::Credits:
    case ScreenState::GameOver:
    case ScreenState::Help:
        break;
    case ScreenState::Confirm:
        direction = direction < 0 ? -1 : 1;
        menu.selected_item = static_cast<std::size_t>(
            (static_cast<int>(menu.selected_item) + direction + 2) % 2);
        break;
    case ScreenState::LevelOverview:
    case ScreenState::Game:
        break;
    }
}

void Runtime::navigate_world_map(int direction) {
    if (!frame_.active_map || frame_.menu.level_index >= frame_.active_map->nodes.size()) {
        return;
    }
    const auto& map = *frame_.active_map;
    const auto& current = map.nodes[frame_.menu.level_index];
    std::optional<std::size_t> first_candidate;
    std::optional<std::size_t> last_candidate;
    for (const auto& link : current.links) {
        const auto found = std::find_if(
            map.nodes.begin(), map.nodes.end(), [&](const WorldMapNode& node) {
                return node.x == link.x && node.y == link.y;
            });
        if (found == map.nodes.end() || !frame_.world_level_unlocked(found->value)) {
            continue;
        }
        const int dx = static_cast<int>(found->x) - static_cast<int>(current.x);
        const int dy = static_cast<int>(found->y) - static_cast<int>(current.y);
        const bool matches = direction == -1 ? dx < 0 :
            direction == 1 ? dx > 0 : direction == -2 ? dy < 0 : dy > 0;
        if (!matches) {
            continue;
        }
        const auto index = static_cast<std::size_t>(std::distance(map.nodes.begin(), found));
        // i.java:1574-1632 keeps the first matching link and the last
        // additional matching link, in the resource's original order.
        if (!first_candidate) {
            first_candidate = index;
        } else {
            last_candidate = index;
        }
    }
    auto selected = first_candidate;
    if (first_candidate && last_candidate) {
        const auto& first = map.nodes[*first_candidate];
        const auto& last = map.nodes[*last_candidate];
        // i.java:1651-1675 prefers a straight link. Its fallback differs
        // by axis: wider horizontal displacement, or greater target x.
        const bool prefer_first = direction == -1 || direction == 1
            ? first.y == current.y ||
                (last.y != current.y &&
                 std::abs(static_cast<int>(first.x) - current.x) >
                     std::abs(static_cast<int>(last.x) - current.x))
            : first.x == current.x ||
                (last.x != current.x && first.x > last.x);
        selected = prefer_first ? first_candidate : last_candidate;
    }
    if (selected) {
        move_on_world_map(*selected);
    }
}

void Runtime::handle_action() {
    auto& menu = frame_.menu;
    switch (menu.screen) {
    case ScreenState::Title:
        menu.screen = ScreenState::MainMenu;
        menu.selected_item = menu.save_ready ? 0 : 1;
        break;
    case ScreenState::MainMenu:
        if (menu.selected_item == 0) {
            if (!menu.save_ready) {
                return;
            }
            if (save_record_ && !prologue_completed(*save_record_)) {
                start_prologue();
                break;
            }
            audio_.stop();
            menu.screen = ScreenState::WorldSelect;
            menu.selected_item = menu.world_index;
        } else if (menu.selected_item == 1) {
            if (menu.save_ready) {
                begin_confirmation(ConfirmationAction::NewGame, ScreenState::MainMenu);
            } else if (rebuild_new_game()) {
                start_prologue();
            }
        } else if (menu.selected_item == 2) {
            menu.return_screen = ScreenState::MainMenu;
            menu.return_selected_item = menu.selected_item;
            menu.screen = ScreenState::Help;
        } else if (menu.selected_item == 4) {
            begin_confirmation(ConfirmationAction::ExitGame, ScreenState::MainMenu);
        }
        break;
    case ScreenState::WorldSelect:
        if (menu.selected_item == 3) {
            enter_shop();
        } else if (menu.seal_destination_available(menu.selected_item)) {
            enter_world(menu.selected_item);
        }
        break;
    case ScreenState::Shop:
        buy_shop_item();
        break;
    case ScreenState::LevelSelect:
        enter_level();
        break;
    case ScreenState::LevelPreview:
        if (menu.selected_item == 0) {
            load_active_level();
        } else {
            menu.screen = ScreenState::LevelSelect;
            menu.selected_item = menu.level_index;
        }
        break;
    case ScreenState::Game:
        if (gameplay_) {
            const auto direction = menu.player_facing == 1 ? MoveDirection::Up :
                menu.player_facing == 2 ? MoveDirection::Right :
                menu.player_facing == 3 ? MoveDirection::Down : MoveDirection::Left;
            if (!gameplay_->activate(direction)) {
                break;
            }
            gameplay_step_accumulator_ = 0.0;
            update_player_pose();
            play_gameplay_events(static_cast<std::uint64_t>(elapsed_seconds_ * 1000.0));
        }
        break;
    case ScreenState::Pause:
        if (menu.selected_item == 0) {
            menu.screen = ScreenState::Game;
        } else if (menu.selected_item == 1) {
            begin_confirmation(ConfirmationAction::RestartLevel, ScreenState::Pause);
        } else if (menu.selected_item == 2) {
            menu.return_screen = ScreenState::Pause;
            menu.return_selected_item = menu.selected_item;
            menu.screen = ScreenState::Help;
        } else if (menu.selected_item == 3) {
            if (!menu.story_prologue) {
                begin_confirmation(ConfirmationAction::ReturnToMap, ScreenState::Pause);
            }
        } else if (menu.selected_item == 4) {
            begin_confirmation(ConfirmationAction::ReturnToMenu, ScreenState::Pause);
        } else {
            begin_confirmation(ConfirmationAction::ExitGame, ScreenState::Pause);
        }
        break;
    case ScreenState::LevelComplete:
        if (!menu.result_revealed) {
            menu.result_revealed = true;
            break;
        }
        return_to_world_map(menu.selected_item, menu.selected_item != menu.level_index);
        break;
    case ScreenState::LevelOverview:
    case ScreenState::Ending:
    case ScreenState::Credits:
        break;
    case ScreenState::GameOver:
        restore_checkpoint();
        break;
    case ScreenState::Help:
        menu.screen = menu.return_screen;
        break;
    case ScreenState::Confirm:
        if (menu.selected_item == 0) {
            menu.screen = menu.return_screen;
            menu.selected_item = menu.return_selected_item;
            menu.confirmation_action = ConfirmationAction::None;
        } else {
            execute_confirmation();
        }
        break;
    }
}

void Runtime::begin_confirmation(ConfirmationAction action, ScreenState return_screen) {
    frame_.menu.confirmation_action = action;
    frame_.menu.return_screen = return_screen;
    frame_.menu.return_selected_item = frame_.menu.selected_item;
    frame_.menu.selected_item = 0;
    frame_.menu.screen = ScreenState::Confirm;
}

void Runtime::execute_confirmation() {
    auto& menu = frame_.menu;
    const auto action = menu.confirmation_action;
    menu.confirmation_action = ConfirmationAction::None;
    switch (action) {
    case ConfirmationAction::NewGame:
        if (rebuild_new_game()) {
            start_prologue();
        } else {
            menu.screen = menu.return_screen;
            menu.selected_item = menu.return_selected_item;
        }
        break;
    case ConfirmationAction::RestartLevel:
        restore_checkpoint();
        break;
    case ConfirmationAction::ReturnToMap:
        reset_story();
        menu.story_prologue = false;
        return_to_world_map(menu.level_index);
        break;
    case ConfirmationAction::ReturnToMenu:
        return_to_menu();
        break;
    case ConfirmationAction::ExitGame:
        menu.exit_requested = true;
        break;
    case ConfirmationAction::None:
        menu.screen = menu.return_screen;
        break;
    }
}

void Runtime::enter_shop() {
    if (!save_record_) {
        return;
    }
    auto& menu = frame_.menu;
    menu.screen = ScreenState::Shop;
    menu.selected_item = std::min<std::size_t>(menu.shop_selected_item, 3);
    refresh_shop_state();
}

void Runtime::refresh_shop_state() {
    auto& menu = frame_.menu;
    const auto item = std::min<std::size_t>(menu.selected_item, kShopPrices.size() - 1);
    menu.shop_selected_item = item;
    menu.shop_balance = save_record_ ? save_record_->diamonds_collected : 0;
    menu.shop_preview_max_health = shop_item_max_health(item);
    if (save_record_ && shop_availability(
            save_record_->diamonds_collected,
            save_record_->max_health,
            item) == ShopAvailability::Owned) {
        menu.shop_price = -1;
        menu.shop_message_text = kShopOwnedText;
        return;
    }
    menu.shop_price = kShopPrices[item];
    menu.shop_message_text = kShopBuyText;
}

void Runtime::buy_shop_item() {
    if (!save_record_) {
        return;
    }
    auto& menu = frame_.menu;
    const auto item = std::min<std::size_t>(menu.selected_item, kShopPrices.size() - 1);
    const auto target_health = shop_item_max_health(item);
    const auto availability = shop_availability(
        save_record_->diamonds_collected,
        save_record_->max_health,
        item);
    if (availability == ShopAvailability::Owned) {
        menu.shop_price = -1;
        menu.shop_message_text = kShopOwnedText;
        return;
    }
    const auto price = kShopPrices[item];
    if (availability == ShopAvailability::InsufficientDiamonds) {
        menu.shop_price = price;
        menu.shop_message_text = kShopInsufficientDiamondsText;
        return;
    }

    save_record_->diamonds_collected = static_cast<std::uint16_t>(
        save_record_->diamonds_collected - price);
    save_record_->max_health = target_health;
    save_record_->bytes[4] = static_cast<std::uint8_t>(
        save_record_->diamonds_collected & 0xffu);
    save_record_->bytes[5] = static_cast<std::uint8_t>(
        save_record_->diamonds_collected >> 8);
    save_record_->bytes[8] = save_record_->max_health;
    menu.total_collected = save_record_->diamonds_collected;
    menu.player_max_health = save_record_->max_health;
    store_save_record();

    refresh_shop_state();
    menu.shop_message_text = kShopOwnedText;
    menu.shop_purchase_notice = true;
    menu.shop_notice_until_ms =
        static_cast<std::uint64_t>(elapsed_seconds_ * 1000.0) +
        kShopPurchaseNoticeDurationMs;
}

void Runtime::load_preferences() {
    std::string error;
    const auto bytes = save_.load(kPreferencesFileName, error);
    if (!bytes || bytes->size() < 6 ||
        !std::equal(kPreferencesMagic.begin(), kPreferencesMagic.begin() + 3, bytes->begin())) {
        return;
    }
    const auto version = (*bytes)[3];
    if ((version == 1 && bytes->size() != 6) ||
        (version == 2 && (bytes->size() < 7 || bytes->size() != 7u + (*bytes)[6])) ||
        (version != 1 && version != 2)) {
        return;
    }
    frame_.menu.sound_enabled = (*bytes)[4] != 0;
    audio_.set_enabled(frame_.menu.sound_enabled);
    const auto voice = (*bytes)[5] == 1
        ? MidiVoice::LloydBank
        : MidiVoice::Nokia3110cFirmware;
    if (audio_.set_midi_voice(voice)) {
        frame_.menu.midi_voice = static_cast<std::uint8_t>(voice);
    }
    if (version == 2) {
        language_locale_.assign(bytes->begin() + 7, bytes->end());
    }
}

void Runtime::store_preferences() {
    std::vector<std::uint8_t> bytes{
        kPreferencesMagic[0], kPreferencesMagic[1],
        kPreferencesMagic[2], kPreferencesMagic[3],
        static_cast<std::uint8_t>(frame_.menu.sound_enabled),
        frame_.menu.midi_voice,
        static_cast<std::uint8_t>(language_locale_.size()),
    };
    bytes.insert(bytes.end(), language_locale_.begin(), language_locale_.end());
    std::string error;
    static_cast<void>(save_.store_bytes(kPreferencesFileName, bytes, error));
}

bool Runtime::select_language(std::size_t index, bool persist) {
    if (index >= frame_.available_languages.size()) {
        return false;
    }
    const auto& locale = frame_.available_languages[index].locale;
    std::string error;
    auto catalog = TextCatalog::load_exact(asset_report_.root, locale, error);
    if (!catalog) {
        const auto message = "language: " + error;
        if (std::find(asset_report_.errors.begin(), asset_report_.errors.end(), message) ==
            asset_report_.errors.end()) {
            asset_report_.errors.push_back(message);
        }
        return false;
    }
    auto localized_text = default_text_;
    const auto& entries = catalog->entries();
    localized_text.resize(std::max(localized_text.size(), entries.size()));
    for (std::size_t entry = 0; entry < entries.size(); ++entry) {
        if (!entries[entry].empty()) {
            localized_text[entry] = entries[entry];
        }
    }
    frame_.localized_text = std::move(localized_text);
    language_locale_ = locale;
    frame_.menu.language_index = index;
    if (persist) {
        store_preferences();
    }
    return true;
}

bool Runtime::set_host_language(std::size_t index) {
    return select_language(index, true);
}

void Runtime::set_host_sound_enabled(bool enabled) {
    auto& menu = frame_.menu;
    if (menu.sound_enabled == enabled) {
        return;
    }
    menu.sound_enabled = enabled;
    audio_.set_enabled(enabled);
    store_preferences();
    const auto screen = menu.screen == ScreenState::Help || menu.screen == ScreenState::Confirm
        ? menu.return_screen : menu.screen;
    if (enabled && (screen == ScreenState::Title || screen == ScreenState::MainMenu)) {
        static_cast<void>(audio_.play(
            SoundId::TitleTheme,
            static_cast<std::uint64_t>(elapsed_seconds_ * 1000.0)));
    }
}

bool Runtime::set_host_midi_voice(std::uint8_t voice_index) {
    if (voice_index != static_cast<std::uint8_t>(MidiVoice::Nokia3110cFirmware) &&
        voice_index != static_cast<std::uint8_t>(MidiVoice::LloydBank)) {
        return false;
    }
    if (voice_index == frame_.menu.midi_voice) {
        return true;
    }
    const auto active_sound = audio_.current_sound();
    if (!audio_.set_midi_voice(static_cast<MidiVoice>(voice_index))) {
        return false;
    }
    frame_.menu.midi_voice = voice_index;
    store_preferences();
    static_cast<void>(audio_.play(
        active_sound.value_or(SoundId::Switch),
        static_cast<std::uint64_t>(elapsed_seconds_ * 1000.0)));
    return true;
}

void Runtime::return_to_menu() {
    reset_story();
    frame_.menu.story_prologue = false;
    audio_.stop();
    static_cast<void>(audio_.play(
        SoundId::TitleTheme,
        static_cast<std::uint64_t>(elapsed_seconds_ * 1000.0)));
    frame_.menu.screen = ScreenState::MainMenu;
    frame_.menu.selected_item = frame_.menu.save_ready ? 0 : 1;
    frame_.menu.confirmation_action = ConfirmationAction::None;
    frame_.active_level.reset();
    frame_.active_map.reset();
    gameplay_.reset();
    immediate_progress_applied_count_ = 0;
    immediate_save_applied_count_ = 0;
}

} // namespace dr
