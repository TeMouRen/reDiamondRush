#include "render/win_board.hpp"

#include "render/animation_timing.hpp"

namespace dr::win {

void BoardPainter::draw_angkor_boss() {
    const auto* angkor_boss = find_sprite_blob(frame, "b0.f", 0);
    const auto* angkor_boss_auxiliary = find_sprite_blob(frame, "gen1.f", 0);
    if (!frame.menu.angkor_boss.active &&
        !frame.menu.angkor_boss.auxiliary_active) {
        return;
    }
    if (frame.menu.angkor_boss.active &&
        !frame.menu.angkor_boss.defeated &&
        angkor_boss != nullptr &&
        frame.menu.angkor_boss.animation < angkor_boss->animations.size()) {
        const auto animation_index = static_cast<std::size_t>(
            frame.menu.angkor_boss.animation);
        const auto& animation = angkor_boss->animations[animation_index];
        if (!animation.frames.empty()) {
            const auto frame_index = frame.menu.angkor_boss.animation_frame;
            const auto anchor_x = static_cast<int>(
                frame.menu.angkor_boss.anchor_x) - camera_pixel_x;
            const auto anchor_y = static_cast<int>(
                frame.menu.angkor_boss.anchor_y) - camera_pixel_y;
            // cGame.method_186() paints b0.f before the map tile pass.
            // PaintAFrame(..., flags=0) does not consume the animation
            // frame's x/y metadata. Those values are used by the Boss
            // state machine, not as a renderer offset.
            blit_anchored(
                surface,
                cached_animation_frame(
                    angkor_boss,
                    animation_index,
                    frame_index,
                    0),
                anchor_x,
                anchor_y);
        }
    }

    // cGame.field_323[4] is gen1.f entry 0. It is loaded by the same
    // special-resource bit as b0.f and is only painted during field_141.
    if (frame.menu.angkor_boss.auxiliary_active &&
        angkor_boss_auxiliary != nullptr &&
        frame.menu.angkor_boss.auxiliary_animation <
            angkor_boss_auxiliary->animations.size()) {
        const auto auxiliary_animation = static_cast<std::size_t>(
            frame.menu.angkor_boss.auxiliary_animation);
        const auto& auxiliary_anim =
            angkor_boss_auxiliary->animations[auxiliary_animation];
        if (!auxiliary_anim.frames.empty()) {
            const auto auxiliary_frame = source_timed_animation_frame(
                auxiliary_anim,
                frame.menu.angkor_boss.auxiliary_animation_tick);
            const auto lane_x = 10 + static_cast<int>(
                frame.menu.angkor_boss.lane) *
                (frame.menu.angkor_boss.lane > 0 ? 3 : 2);
            // The original PaintSprite path also passes flags=0, so the
            // animation frame metadata is not an extra screen offset.
            blit_anchored(
                surface,
                cached_animation_frame(
                    angkor_boss_auxiliary,
                    auxiliary_animation,
                    auxiliary_frame,
                    0),
                (lane_x + 1) * tile_size - camera_pixel_x,
                96 - camera_pixel_y);
        }
    }
}

void BoardPainter::draw_tibet_boss() {
    const auto* tibet_boss = find_sprite_blob(frame, "mm1.f", 0);
    const auto& boss = frame.menu.tibet_boss;
    if (!boss.active || boss.phase == 15 || tibet_boss == nullptr ||
        boss.animation >= tibet_boss->animations.size()) {
        return;
    }
    const auto& animation = tibet_boss->animations[boss.animation];
    if (boss.animation_frame >= animation.frames.size()) {
        return;
    }
    const auto& mapping = animation.frames[boss.animation_frame];
    const int boss_x = static_cast<int>(boss.anchor_x) - camera_pixel_x;
    const int boss_y = 504 - camera_pixel_y;
    // cGame.method_183() paints the Snowman before the tile-object pass;
    // ApplyAnimOff() contributes the current frame's sprite offset.
    blit_anchored(
        surface,
        cached_animation_frame(
            tibet_boss,
            boss.animation,
            boss.animation_frame,
            0),
        boss_x + mapping.x,
        boss_y + mapping.y);
    if (boss.phase == 12 && mine != nullptr && !mine->animations.empty() &&
        !mine->animations[0].frames.empty()) {
        // cGame.method_183() layers gen0.f[3] animation 0 over the
        // Snowman, using frameCounter for both its frame and sweep.
        const auto& explosion = mine->animations[0];
        const auto explosion_frame = static_cast<std::size_t>(
            (frame.menu.gameplay_tick + 1) % explosion.frames.size());
        const auto sweep = static_cast<int>(
            ((frame.menu.gameplay_tick + 1) % 48u) *
            (static_cast<std::uint64_t>(std::max<std::int16_t>(
                0, boss.phase_ticks)) % 48u) % 48u);
        blit_anchored(
            surface,
            cached_animation_frame(mine, 0, explosion_frame, 0),
            boss_x + sweep,
            boss_y + mapping.y + 24);
    }
}

void BoardPainter::draw_bavaria_boss() {
    const auto* bavaria_boss = find_sprite_blob(frame, "b1.f", 0);
    // i.LVoid() case 5 / cGame.method_182(), including the phase-15 corpse.
    const auto& bavaria = frame.menu.bavaria_boss;
    if (bavaria.active && bavaria.phase != -1 && bavaria_boss != nullptr &&
        bavaria.animation < bavaria_boss->animations.size()) {
        const auto& animation = bavaria_boss->animations[bavaria.animation];
        if (bavaria.animation_frame < animation.frames.size()) {
            const auto& mapping = animation.frames[bavaria.animation_frame];
            const int boss_x = bavaria.anchor_x - camera_pixel_x;
            const int boss_y = 504 - camera_pixel_y + mapping.y;
            // ASpriteInstance.ApplyAnimOff() explicitly consumes these offsets.
            blit_anchored(
                surface,
                cached_animation_frame(
                    bavaria_boss, bavaria.animation, bavaria.animation_frame, 0),
                boss_x + mapping.x,
                boss_y);
            if (bavaria.phase == 12 && mine != nullptr && mine->animations.size() > 1 &&
                !mine->animations[1].frames.empty()) {
                // The source paints animation 0 but takes its index modulo
                // animation 1's frame count. PaintAFrame adds no x/y offset.
                const auto explosion_frame = static_cast<std::size_t>(
                    (frame.menu.gameplay_tick + 1u) % mine->animations[1].frames.size());
                if (explosion_frame < mine->animations[0].frames.size()) {
                    const auto sweep = static_cast<int>(
                        ((frame.menu.gameplay_tick + 1u) % 48u) *
                        (static_cast<std::uint64_t>(std::max<std::int32_t>(
                            0, bavaria.phase_ticks)) % 48u) % 48u);
                    blit_anchored(
                        surface,
                        cached_animation_frame(mine, 0, explosion_frame, 0),
                        boss_x + sweep,
                        boss_y + 24);
                }
            }
        }
    }
}

void BoardPainter::draw_angkor_boss_openings() {
    const auto* angkor_boss_background = find_sprite_blob(frame, "b0.f", 1);
    if (frame.menu.world_index != 0 ||
        frame.menu.archive_level_index != 8 ||
        angkor_boss_background == nullptr ||
        angkor_boss_background->compositions.size() <= 1) {
        return;
    }
    for (int lane = 0; lane < 3; ++lane) {
        const auto background_x =
            (10 + lane * (lane > 0 ? 3 : 2)) * tile_size - camera_pixel_x;
        if (background_x < board_width && background_x > -48 && camera_y > -80) {
            blit_anchored(
                surface,
                cached_composition(angkor_boss_background, 1, 0),
                background_x,
                216 - camera_pixel_y);
        }
    }
}

void BoardPainter::draw_bosses() {
    // Composite Boss bodies and their death effects after the opaque floor,
    // before tile objects and the player. Angkor's openings follow its body.
    draw_angkor_boss();
    draw_tibet_boss();
    draw_bavaria_boss();
    draw_angkor_boss_openings();
}

void BoardPainter::draw_angkor_traps(bool wide_view) {
    const auto* angkor_level5_flame = find_sprite_blob(frame, "mm0.f", 0);
    const auto* angkor_level5_pillar = find_sprite_blob(frame, "mm0.f", 1);
    const auto* angkor_level5_flash = find_sprite_blob(frame, "mm0.f", 2);
    if (frame.menu.angkor_level5_active && angkor_level5_flame != nullptr &&
        angkor_level5_pillar != nullptr) {
        const auto& level5 = frame.menu;
        const auto draw_pillar = [&](int world_x, std::uint8_t transform) {
            const auto animation = std::min<std::size_t>(
                level5.angkor_level5_pillar_animation, 2u);
            if (animation >= angkor_level5_pillar->animations.size() ||
                angkor_level5_pillar->animations[animation].frames.empty()) {
                return;
            }
            const auto& source_animation = angkor_level5_pillar->animations[animation];
            const auto frame_index = animation == 1
                ? source_timed_animation_frame(
                      source_animation,
                      level5.angkor_level5_pillar_animation_tick)
                : timed_animation_frame(source_animation, frame.menu.visual_tick);
            const auto& mapping = source_animation.frames[frame_index];
            blit_anchored(
                surface,
                cached_animation_frame(
                    angkor_level5_pillar,
                    animation,
                    frame_index,
                    0,
                    transform),
                world_x - camera_pixel_x + mapping.x,
                42 * tile_size - camera_pixel_y + mapping.y);
        };

        // cGame.method_187() draws the two mirrored pillars at world x=10 and
        // x=14, anchored to y=42, only while the camera is in their corridor.
        if (wide_view || (camera_pixel_y < 1008 && camera_pixel_y > 592)) {
            draw_pillar(10 * tile_size, 0);
            draw_pillar(14 * tile_size, 1);
        }

        if (level5.angkor_level5_flash_ticks > 10 &&
            angkor_level5_flash != nullptr &&
            !angkor_level5_flash->modules_by_palette.empty() &&
            angkor_level5_flash->modules_by_palette.front().size() >= 2) {
            const auto& flash_modules = angkor_level5_flash->modules_by_palette.front();
            for (int source_index = 3; source_index < 13; source_index += 2) {
                const auto divisor = 10 * (2 * source_index / 5 + 1);
                const auto particle_x =
                    ((divisor + static_cast<int>(frame.menu.visual_tick / divisor)) *
                     source_index) % std::max(1, board_width);
                const auto particle_y =
                    (board_height / divisor * static_cast<int>(frame.menu.visual_tick)) %
                    std::max(1, board_height);
                surface.blit(
                    flash_modules[static_cast<std::size_t>(source_index & 1)],
                    particle_x,
                    particle_y);
            }
        }

        const auto line_world_y = static_cast<int>(level.height) * tile_size -
            static_cast<int>(level5.angkor_level5_fire_line);
        if (level5.angkor_level5_fire_animation == 0 &&
            level5.angkor_level5_fire_line > 816 &&
            angkor_level5_flame->animations.size() > 1 &&
            !angkor_level5_flame->animations[1].frames.empty()) {
            const auto wall_y = line_world_y - camera_pixel_y + 20;
            for (int y = wall_y; y < board_height; y += tile_size) {
                for (int x = -tile_size; x < board_width; x += tile_size) {
                    const auto frame_index = static_cast<std::size_t>(
                        ((frame.menu.visual_tick >> 1u) +
                         static_cast<std::uint64_t>(x / tile_size) +
                         static_cast<std::uint64_t>(y / tile_size)) & 1u);
                    blit_anchored(
                        surface,
                        cached_animation_frame(
                            angkor_level5_flame, 1, frame_index, 0),
                        x,
                        y);
                }
            }
        }

        if (level5.angkor_level5_pillar_animation == 2 &&
            angkor_level5_flame->animations.size() > 2 &&
            !angkor_level5_flame->animations[2].frames.empty()) {
            const auto& center_animation = angkor_level5_flame->animations[2];
            const auto frame_index = timed_animation_frame(
                center_animation,
                frame.menu.visual_tick);
            const auto& mapping = center_animation.frames[frame_index];
            const auto center_x = 12 * tile_size - camera_pixel_x;
            const auto center_y = line_world_y - camera_pixel_y;
            blit_anchored(
                surface,
                cached_animation_frame(
                    angkor_level5_flame,
                    2,
                    frame_index,
                    0),
                center_x + mapping.x,
                center_y + mapping.y);
            blit_anchored(
                surface,
                cached_animation_frame(
                    angkor_level5_flame,
                    2,
                    frame_index,
                    0,
                    1),
                center_x + mapping.x,
                center_y + mapping.y);

            const auto pulse = static_cast<int>((frame.menu.visual_tick << 3u) % 160u);
            const auto red_amount = (frame.menu.visual_tick / 160u) % 2u == 0
                ? 160 - pulse
                : pulse;
            surface.blend_fill(
                0,
                0,
                board_width,
                board_height,
                0xFFFF0000u,
                static_cast<std::uint8_t>(std::clamp(red_amount / 3, 0, 80)));
        }
    }
}

void BoardPainter::draw_angkor_death_effect() {
    // cGame.method_184(): the Angkor Boss death uses gen0.f entry 3,
    // animation 1. It advances by AFrame index (not frame duration) and
    // sweeps horizontally by frameCounter * field_181 modulo 48.
    if (frame.menu.angkor_boss.active &&
        frame.menu.angkor_boss.phase == 7 &&
        mine != nullptr && mine->animations.size() > 1 &&
        !mine->animations[1].frames.empty()) {
        const auto& explosion = mine->animations[1];
        const auto explosion_frame = static_cast<std::size_t>(
            (frame.menu.gameplay_tick + 1) % explosion.frames.size());
        const auto sweep = static_cast<int>(
            ((frame.menu.gameplay_tick + 1) % 48u) *
            (static_cast<std::uint64_t>(std::max<std::int16_t>(
                0, frame.menu.angkor_boss.phase_ticks)) % 48u) % 48u);
        const auto strike_offset = frame.menu.angkor_boss.damage_phase == 10
            ? 144
            : 0;
        blit_anchored(
            surface,
            cached_animation_frame(mine, 1, explosion_frame, 0),
            static_cast<int>(frame.menu.angkor_boss.anchor_x) -
                camera_pixel_x + sweep,
            static_cast<int>(frame.menu.angkor_boss.anchor_y) -
                camera_pixel_y - strike_offset);
    }
}

} // namespace dr::win
