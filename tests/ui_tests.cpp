// Gumps and other UI pieces on synthetic shapes (no game data).

#include "core/flex.hpp"
#include "core/no_regret.hpp"
#include "core/language.hpp"
#include "core/palette.hpp"
#include "core/shape.hpp"
#include "core/surface.hpp"
#include "engine/ui/christmas_hat.hpp"
#include "engine/ui/enhancements_screen.hpp"
#include "engine/ui/keypad_gump.hpp"
#include "engine/ui/news_screen.hpp"
#include "engine/ui/gump_keys.hpp"
#include "engine/world/render.hpp"

#include <algorithm>
#include <cstdint>
#include <ctime>
#include <cstdio>
#include <filesystem>
#include <vector>

using namespace crusader;

namespace {

int failures = 0;

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                \
        }                                                              \
    } while (0)

void put_u16(std::vector<std::uint8_t>& b, std::size_t at, std::uint16_t v) {
    b[at] = static_cast<std::uint8_t>(v);
    b[at + 1] = static_cast<std::uint8_t>(v >> 8);
}

void put_u24(std::vector<std::uint8_t>& b, std::size_t at, std::uint32_t v) {
    b[at] = static_cast<std::uint8_t>(v);
    b[at + 1] = static_cast<std::uint8_t>(v >> 8);
    b[at + 2] = static_cast<std::uint8_t>(v >> 16);
}

void put_u32(std::vector<std::uint8_t>& b, std::size_t at, std::uint32_t v) {
    for (int k = 0; k < 4; ++k) b[at + static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(v >> (8 * k));
}

// A Flat2D (GUMPS.FLX) frame: a solid block of one palette index.
std::vector<std::uint8_t> solid_frame(int width, int height, std::uint8_t color) {
    std::vector<std::uint8_t> f(20 + 4 * static_cast<std::size_t>(height), 0);
    put_u32(f, 0, 0);  // uncompressed
    put_u32(f, 4, static_cast<std::uint32_t>(width));
    put_u32(f, 8, static_cast<std::uint32_t>(height));
    put_u32(f, 12, 0);  // xoff
    put_u32(f, 16, 0);  // yoff
    // Line offsets are relative to their own position; all lines share one
    // RLE stream: skip 0, run `width`, then the colour bytes.
    for (int y = 0; y < height; ++y) put_u32(f, 20 + 4 * static_cast<std::size_t>(y), 4u * (height - y));
    f.push_back(0);
    f.push_back(static_cast<std::uint8_t>(width));
    f.insert(f.end(), static_cast<std::size_t>(width), color);
    return f;
}

// A Flat2D shape blob holding `frames`.
std::vector<std::uint8_t> shape_blob(const std::vector<std::vector<std::uint8_t>>& frames) {
    const std::size_t table = 6 + 8 * frames.size();
    std::vector<std::uint8_t> s(table, 0);
    put_u16(s, 4, static_cast<std::uint16_t>(frames.size()));
    std::size_t offset = table;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        put_u24(s, 6 + 8 * i, static_cast<std::uint32_t>(offset));
        put_u32(s, 10 + 8 * i, static_cast<std::uint32_t>(frames[i].size()));
        s.insert(s.end(), frames[i].begin(), frames[i].end());
        offset += frames[i].size();
    }
    return s;
}

// KeypadGump::draw (13C8:08F5, GUMPSHAP_1340_0242): the frame rect is
// 0, 0, width - 1, height - 1, so the next digit starts at the frame's width
// + 1, not + 2. Frames 4 and 5 pixels wide show the one-pixel difference.
void test_keypad_digit_spacing() {
    const std::vector<std::vector<std::uint8_t>> digit_frames = {solid_frame(4, 2, 0x21),
                                                                 solid_frame(5, 2, 0x22)};
    const auto blob = shape_blob(digit_frames);
    const auto path = std::filesystem::temp_directory_path() / "crusader_keypad_spacing.flx";
    {
        FlexWriter out(13);  // GUMPS shapes 0..12; only the digits (12) are used here
        out.add(KeypadGump::kDigitShape, blob);
        out.write(path);
    }
    const FlexArchive flex = FlexArchive::open(path);
    ShapeCache gumps(flex, ShapeLayout::Flat2D);

    KeypadGump pad(gumps, 0, [](int) {}, 640, 480);
    pad.key('1');
    pad.key('2');
    CHECK(pad.digit_count() == 2);

    Surface8 screen(640, 480, 0);
    pad.draw(screen);
    int first = -1, second = -1;
    for (int y = 0; y < screen.height && (first < 0 || second < 0); ++y) {
        for (int x = 0; x < screen.width; ++x) {
            const std::uint8_t c = screen.row(y)[x];
            if (c == 0x21 && first < 0) first = x;
            if (c == 0x22 && second < 0) second = x;
        }
    }
    CHECK(first >= 0 && second >= 0);
    CHECK(second - first == 4 + 1);
}

// Port addition: the enhancements window, its first page and its pages.
using Entry = EnhancementsScreen::Entry;
using Page = EnhancementsScreen::Page;

// Down to `entry` on the page shown, then Enter.
void choose(EnhancementsScreen& screen, Entry entry) {
    const int row = screen.row_of(entry);
    CHECK(row >= 0);
    while (screen.focus() > row) screen.key(gump_key::kUp);
    while (screen.focus() < row) screen.key(gump_key::kDown);
    screen.key(gump_key::kEnter);
}

void test_vibration_settings() {
    FontSet fonts;
    GameConfig config;
    int pad_focus = 0;
    int previews = 0;
    EnhancementsScreen screen(fonts, config, pad_focus, [&] { ++previews; });
    choose(screen, Entry::Controls);
    CHECK(screen.page() == Page::Controls);
    for (int i = 0; i < screen.row_of(Entry::VibrationIntensity); ++i) screen.key(gump_key::kDown);
    screen.key(gump_key::kLeft);
    CHECK(config.vibration_intensity == 90 && previews == 1);
    screen.key(gump_key::kEnter);
    CHECK(config.vibration_intensity == 100 && previews == 2);
    screen.key(gump_key::kRight);
    CHECK(config.vibration_intensity == 100 && previews == 2);
    choose(screen, Entry::Vibration);
    CHECK(!config.vibration);

    EnhancementsScreen smooth(fonts, config, pad_focus);
    choose(smooth, Entry::Display);
    choose(smooth, Entry::Smooth);
    CHECK(config.smooth_scaling);
    // The frame rate: no limit, 60 (one frame a tick), no limit.
    CHECK(config.frame_limit == 0);
    choose(smooth, Entry::FrameRate);
    CHECK(config.frame_limit == 60);
    choose(smooth, Entry::FrameRate);
    CHECK(config.frame_limit == 0);

    // Without the 3D lighting, its smoke, flashlight and ambient light are
    // greyed and stay as they are.
    CHECK(!config.lighting && config.volumetric_smoke && config.flashlight);
    CHECK(smooth.inactive(Entry::Smoke) && smooth.inactive(Entry::Flashlight) &&
          smooth.inactive(Entry::CeilingLights) && smooth.inactive(Entry::Ambient) &&
          smooth.inactive(Entry::LightingQuality));
    CHECK(!smooth.inactive(Entry::Lighting) && !smooth.inactive(Entry::Smooth));
    choose(smooth, Entry::Smoke);
    choose(smooth, Entry::Flashlight);
    choose(smooth, Entry::Ambient);
    smooth.key(gump_key::kLeft);
    CHECK(config.volumetric_smoke && config.flashlight && config.ambient_light == 85);
    choose(smooth, Entry::Lighting);
    CHECK(config.lighting && !smooth.inactive(Entry::Smoke) && !smooth.inactive(Entry::Ambient));
    choose(smooth, Entry::Smoke);
    CHECK(!config.volumetric_smoke);
    choose(smooth, Entry::Smoke);
    config.ambient_light = 85;

    // The ambient light: Enter adds 5 and wraps after 100, left / right by 5 within 0..100.
    choose(smooth, Entry::Ambient);
    CHECK(config.ambient_light == 90);
    smooth.key(gump_key::kLeft);
    CHECK(config.ambient_light == 85);
    config.ambient_light = 100;
    smooth.key(gump_key::kRight);
    CHECK(config.ambient_light == 100);
    smooth.key(gump_key::kEnter);
    CHECK(config.ambient_light == 0);
    smooth.key(gump_key::kLeft);
    CHECK(config.ambient_light == 0);

    // The lighting quality (issue #35): Enter goes low, medium, high, low;
    // left / right step within them.
    CHECK(config.lighting_quality == 1);
    choose(smooth, Entry::LightingQuality);
    CHECK(config.lighting_quality == 2);
    smooth.key(gump_key::kRight);
    CHECK(config.lighting_quality == 2);
    smooth.key(gump_key::kEnter);
    CHECK(config.lighting_quality == 0);
    smooth.key(gump_key::kLeft);
    CHECK(config.lighting_quality == 0);
    smooth.key(gump_key::kRight);
    CHECK(config.lighting_quality == 1);
}

void test_enhancements_pages() {
    FontSet fonts;
    GameConfig config;
    int pad_focus = 0;
    EnhancementsScreen screen(fonts, config, pad_focus);
    // The first page: a row per page, "retour" last.
    CHECK(screen.page() == Page::Main && screen.entries().size() == 6 && screen.entries().back() == Entry::Back);
    // Every page ends with "retour" and fits the window.
    for (Entry page : {Entry::Controls, Entry::Display, Entry::Effects, Entry::Game, Entry::Bonus}) {
        EnhancementsScreen s(fonts, config, pad_focus);
        choose(s, page);
        CHECK(s.page() != Page::Main && s.focus() == 0 && s.entries().back() == Entry::Back);
        CHECK(s.entries().size() <= 12 && s.row_rect(static_cast<int>(s.entries().size()) - 1).y1 < 460);
    }
    choose(screen, Entry::Controls);
    choose(screen, Entry::AnalogueMovement);
    CHECK(config.analogue_movement && !config.voxel_silencer);
    choose(screen, Entry::Back);
    // Effects: both toggles on their own.
    choose(screen, Entry::Effects);
    choose(screen, Entry::Blood);
    CHECK(config.blood_marks && !config.impact_marks);
    choose(screen, Entry::Impact);
    CHECK(config.impact_marks && config.blood_marks);
    // Blood: on, gore, off.
    choose(screen, Entry::Blood);
    CHECK(config.blood_marks && config.gore_mode);
    choose(screen, Entry::Blood);
    CHECK(!config.blood_marks && !config.gore_mode);
    choose(screen, Entry::Blood);
    CHECK(config.blood_marks && !config.gore_mode);
    // Casings: off by default, on their own.
    CHECK(!config.casings);
    choose(screen, Entry::Casings);
    CHECK(config.casings && config.blood_marks && config.impact_marks);
    choose(screen, Entry::Casings);
    CHECK(!config.casings);
    // Leaking barrels: off by default.
    CHECK(!config.barrel_leaks);
    choose(screen, Entry::BarrelLeaks);
    CHECK(config.barrel_leaks && !config.casings);
    choose(screen, Entry::BarrelLeaks);
    CHECK(!config.barrel_leaks);
    // Debris (glass and scenery, one option): off by default.
    CHECK(!config.debris);
    choose(screen, Entry::Debris);
    CHECK(config.debris && !config.barrel_leaks);
    choose(screen, Entry::Debris);
    CHECK(!config.debris);
    CHECK(!config.smooth_falls);
    choose(screen, Entry::SmoothFalls);
    CHECK(config.smooth_falls);
    choose(screen, Entry::SmoothFalls);
    CHECK(!config.smooth_falls);
    // Laser sight, and the colour that cycles red, green, blue.
    choose(screen, Entry::LaserSight);
    CHECK(config.laser_sight);
    CHECK(config.laser_colour == 0);
    choose(screen, Entry::LaserColour);
    CHECK(config.laser_colour == 1);
    choose(screen, Entry::LaserColour);
    CHECK(config.laser_colour == 2);
    choose(screen, Entry::LaserColour);
    CHECK(config.laser_colour == 0);
    // Escape goes back to the first page on the page's row, then closes.
    screen.key(gump_key::kEscape);
    CHECK(screen.page() == Page::Main && screen.focus() == screen.row_of(Entry::Effects) && !screen.closed());
    // "retour" on a page does the same.
    choose(screen, Entry::Game);
    CHECK(!config.advanced_ai);
    choose(screen, Entry::AdvancedAi);
    CHECK(config.advanced_ai);
    choose(screen, Entry::AdvancedAi);
    CHECK(!config.advanced_ai);
    CHECK(!config.instant_quick_save);
    choose(screen, Entry::InstantQuickSave);
    CHECK(config.instant_quick_save);
    choose(screen, Entry::InstantQuickSave);
    CHECK(!config.instant_quick_save);
    CHECK(!config.keycard_display);
    choose(screen, Entry::Keycards);
    CHECK(config.keycard_display);
    choose(screen, Entry::Keycards);
    CHECK(!config.keycard_display);
    CHECK(!config.fire_on_move);
    choose(screen, Entry::FireOnMove);
    CHECK(config.fire_on_move && !config.advanced_ai);
    choose(screen, Entry::FireOnMove);
    CHECK(!config.fire_on_move && !config.realistic_reach);
    choose(screen, Entry::RealisticReach);
    CHECK(config.realistic_reach && !config.fire_on_move);
    choose(screen, Entry::RealisticReach);
    CHECK(!config.realistic_reach);
    // Without its library the option still switches on: the game then
    // generates the library (game/voxel_generator.hpp).
    choose(screen, Entry::VoxelSilencer);
    CHECK(config.voxel_silencer);
    choose(screen, Entry::VoxelSilencer);
    CHECK(!config.voxel_silencer);
    config.voxel_library_available = true;
    choose(screen, Entry::VoxelSilencer);
    CHECK(config.voxel_silencer);
    choose(screen, Entry::VoxelSilencer);
    CHECK(!config.voxel_silencer);
    // Updates and news: two options, unanswered at first (off), each on
    // its own.
    CHECK(config.check_updates == -1 && config.check_news == -1);
    choose(screen, Entry::Updates);
    CHECK(config.check_updates == 1 && config.check_news == -1);
    choose(screen, Entry::News);
    CHECK(config.check_updates == 1 && config.check_news == 1);
    choose(screen, Entry::Updates);
    CHECK(config.check_updates == 0 && config.check_news == 1);
    choose(screen, Entry::News);
    CHECK(config.check_updates == 0 && config.check_news == 0);
    choose(screen, Entry::Back);
    CHECK(screen.page() == Page::Main && screen.focus() == screen.row_of(Entry::Game));
    // Bonus: the minigun, the rail gun (on by default), "butin des cendres" (off by
    // default).
    choose(screen, Entry::Bonus);
    CHECK(screen.page() == Page::Bonus && screen.entries().size() == 4);
    CHECK(config.minigun);
    choose(screen, Entry::Minigun);
    CHECK(!config.minigun);
    choose(screen, Entry::Minigun);
    CHECK(config.minigun);
    CHECK(config.railgun);
    choose(screen, Entry::Railgun);
    CHECK(!config.railgun && config.minigun);
    choose(screen, Entry::Railgun);
    CHECK(config.railgun);
    CHECK(!config.remains_loot);
    choose(screen, Entry::RemainsLoot);
    CHECK(config.remains_loot);
    choose(screen, Entry::RemainsLoot);
    CHECK(!config.remains_loot);
    // The Christmas mode: offered only from 24 to 31 December; then on by
    // default, after the guns.
    CHECK(screen.row_of(Entry::Christmas) < 0);
    EnhancementsScreen::set_christmas_option(true);
    CHECK(config.christmas && screen.row_of(Entry::Christmas) == 2 && screen.entries().size() == 5);
    choose(screen, Entry::Christmas);
    CHECK(!config.christmas);
    choose(screen, Entry::Christmas);
    CHECK(config.christmas);
    EnhancementsScreen::set_christmas_option(false);
    CHECK(screen.row_of(Entry::Christmas) < 0);
    screen.key(gump_key::kEscape);
    CHECK(screen.page() == Page::Main && screen.focus() == screen.row_of(Entry::Bonus));
    // Language (the repository's files, French data): auto, German, English,
    // French, auto.
    choose(screen, Entry::Game);
    CHECK(std::string(tr("BACK")) == "RETOUR");
    choose(screen, Entry::Language);
    CHECK(config.language == "de" && selected_language().name == "DEUTSCH" && std::string(tr("BACK")) == "ZURUECK");
    choose(screen, Entry::Language);
    CHECK(config.language == "en" && selected_language().id == "en" && std::string(tr("BACK")) == "BACK");
    choose(screen, Entry::Language);
    CHECK(config.language == "fr" && selected_language().name == "FRANCAIS" && std::string(tr("BACK")) == "RETOUR");
    choose(screen, Entry::Language);
    CHECK(config.language.empty() && selected_language().id.empty() && std::string(tr("BACK")) == "RETOUR");
    screen.key(gump_key::kEscape);
    screen.key(gump_key::kEscape);
    CHECK(screen.closed());
    // The mouse: a row pressed opens it.
    EnhancementsScreen mouse(fonts, config, pad_focus);
    const auto r = mouse.row_rect(mouse.row_of(Entry::Display));
    mouse.mouse_down(r.x0 + 5, r.y0 + 5);
    CHECK(mouse.page() == Page::Display);
    const auto follow = mouse.row_rect(mouse.row_of(Entry::Follow));
    mouse.mouse_down(follow.x0 + 5, follow.y0 + 5);
    CHECK(config.follow_player);
}

// Port addition: the No Regret page, only when No Regret data is found.
void test_no_regret() {
    FontSet fonts;
    GameConfig config;
    int pad_focus = 0;
    // No data: no row, no page.
    set_no_regret_detected(false);
    EnhancementsScreen plain(fonts, config, pad_focus);
    CHECK(plain.page() == Page::Main && plain.entries().size() == 6);
    CHECK(plain.row_of(Entry::NoRegret) < 0);
    CHECK(plain.row_of(Entry::FrontRoll) < 0);
    // Data found: the page is offered.
    set_no_regret_detected(true);
    EnhancementsScreen screen(fonts, config, pad_focus);
    CHECK(screen.page() == Page::Main && screen.entries().size() == 7 && screen.entries()[5] == Entry::NoRegret);
    CHECK(std::string(tr("NO REGRET")) == "NO REGRET");
    choose(screen, Entry::NoRegret);
    CHECK(screen.page() == Page::NoRegret);
    CHECK(!config.front_roll && !config.crouched_steps);
    choose(screen, Entry::FrontRoll);
    CHECK(config.front_roll && !config.crouched_steps);
    choose(screen, Entry::CrouchedSteps);
    CHECK(config.front_roll && config.crouched_steps);
    choose(screen, Entry::FrontRoll);
    CHECK(!config.front_roll && config.crouched_steps);
    choose(screen, Entry::Back);
    CHECK(screen.page() == Page::Main && screen.focus() == screen.row_of(Entry::NoRegret));
    // The row can also be reached with the mouse.
    const auto r = screen.row_rect(screen.row_of(Entry::NoRegret));
    screen.mouse_down(r.x0 + 5, r.y0 + 5);
    CHECK(screen.page() == Page::NoRegret);
    screen.key(gump_key::kEscape);
    set_no_regret_detected(false);
}

// The Christmas hat of the main menu: 24 to 31 December only, drawn over the
// Silencer's head (the background's top row is at y = 120 in No Remorse, 75
// in No Regret) and nowhere else.
void test_christmas_hat() {
    std::tm date{};
    date.tm_mon = 11;
    date.tm_mday = 23;
    CHECK(!is_christmas(date));
    date.tm_mday = 24;
    CHECK(is_christmas(date));
    date.tm_mday = 31;
    CHECK(is_christmas(date));
    date.tm_mon = 0;
    date.tm_mday = 1;
    CHECK(!is_christmas(date));
    date.tm_mon = 10;
    date.tm_mday = 25;
    CHECK(!is_christmas(date));

    for (const bool regret : {false, true}) {
        Surface8 screen(640, 480, 7);
        draw_christmas_hat(screen, regret);
        int drawn = 0, x0 = 640, y0 = 480, x1 = -1, y1 = -1;
        for (int y = 0; y < screen.height; ++y) {
            for (int x = 0; x < screen.width; ++x) {
                const std::uint8_t c = screen.row(y)[x];
                if (c == 7) continue;
                CHECK(c != kTransparentIndex);
                ++drawn;
                x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
            }
        }
        CHECK(drawn > 1500);
        CHECK(x0 >= 240 && x1 < 360);
        CHECK(y0 >= (regret ? 75 : 120) && y1 < (regret ? 160 : 200));
    }
    // A small screen: clipped, no write outside.
    Surface8 small(300, 150, 7);
    draw_christmas_hat(small, false);
    CHECK(small.pixels.size() == 300u * 150u);
}

}  // namespace

// Issue #34: the keyboard and mouse screen, first row of the controls page.
void test_keyboard_screen() {
    FontSet fonts;
    GameConfig config;
    int pad_focus = 0;
    EnhancementsScreen enh(fonts, config, pad_focus);
    choose(enh, Entry::Controls);
    CHECK(enh.row_of(Entry::Keyboard) == 0 && enh.row_of(Entry::Pad) == 1);
    choose(enh, Entry::Keyboard);
    const KeyboardScreen* ks = enh.keyboard();
    CHECK(ks && ks->focus() == 0 && !enh.waiting_for_key());
    if (!ks) return;
    // Row 0 is "move forward", on the up arrow; Enter waits, other keys do nothing then.
    CHECK(ks->value_of(kKeyForward) == tr("UP ARROW"));
    enh.key(gump_key::kEnter);
    CHECK(enh.waiting_for_key());
    enh.key(gump_key::kDown);
    CHECK(ks->waiting() && ks->focus() == 0);
    enh.key_input(0x11);  // W
    CHECK(!enh.waiting_for_key() && config.keys.inputs[kKeyForward] == 0x11 &&
          config.keys.inputs[kKeyNextWeapon] == kInputNone);
    CHECK(ks->value_of(kKeyNextWeapon) == tr("NONE") && ks->value_of(kKeyForward) == "W");
    // A mouse button; not waiting, an input is ignored.
    enh.key(gump_key::kDown);
    enh.key(gump_key::kEnter);
    enh.key_input(kInputMouse + 3);
    CHECK(config.keys.inputs[kKeyBackward] == kInputMouse + 3 && ks->value_of(kKeyBackward) == tr("MIDDLE MOUSE BUTTON"));
    enh.key_input(0x1E);
    CHECK(config.keys.action_of(0x1E) < 0);
    // Escape cancels the wait without closing; ten seconds as well.
    enh.key(gump_key::kEnter);
    enh.key(gump_key::kEscape);
    CHECK(!ks->waiting() && enh.keyboard());
    enh.key(gump_key::kEnter);
    enh.update(10);
    enh.update(10 + KeyboardScreen::kWaitTicks);
    CHECK(!ks->waiting());
    // The combinations show the keys of their parts, and follow them.
    CHECK(ks->value_of(kKeyRollLeft) == std::string(tr("CTRL")) + " + " + tr("LEFT ARROW") &&
          ks->value_of(kKeyRun) == std::string(tr("SHIFT")) + " + W");
    // Delete unbinds; "par defaut" resets; "retour" closes the screen only.
    enh.key(0x153);
    CHECK(config.keys.inputs[kKeyBackward] == kInputNone && ks->value_of(kKeyBackward) == tr("NONE"));
    while (ks->focus() < KeyboardScreen::kDefaultRow) enh.key(gump_key::kDown);
    enh.key(gump_key::kEnter);
    CHECK(config.keys.is_default());
    // The mouse: a click on a value binds, on a label only focuses.
    const auto v = ks->value_rect(4);
    enh.mouse_down(v.x0 + 5, v.y0 + 5);
    CHECK(ks->focus() == 4 && ks->waiting());
    enh.key_input(kInputMouse + 2);
    CHECK(config.keys.inputs[kKeyFire] == kInputMouse + 2);
    const auto label = ks->row_rect(5);
    enh.mouse_down(label.x0 + 5, label.y0 + 5);
    CHECK(ks->focus() == 5 && !ks->waiting());
    enh.key(gump_key::kEscape);
    CHECK(!enh.keyboard() && enh.page() == Page::Controls);
}

// Port addition (Android): Native Resolution gets a third 16:9 (854x480) state
// only when EnhancementsScreen::set_widescreen_option(true) is enabled.
void test_widescreen_option() {
    FontSet fonts;
    int pad_focus = 0;

    // Desktop default (switch off): plain on/off toggle, Left/Right do nothing,
    // and Zoom is greyed out only when native resolution is off.
    EnhancementsScreen::set_widescreen_option(false);
    {
        GameConfig config;
        config.native_resolution = true;
        config.widescreen_16_9 = true;  // ignored on desktop
        EnhancementsScreen screen(fonts, config, pad_focus);
        choose(screen, Entry::Display);
        CHECK(!screen.inactive(Entry::Zoom));
        choose(screen, Entry::Native);
        CHECK(!config.native_resolution && config.widescreen_16_9 && screen.inactive(Entry::Zoom));
        screen.key(gump_key::kLeft);
        screen.key(gump_key::kRight);
        CHECK(!config.native_resolution && config.widescreen_16_9);
        screen.key(gump_key::kEnter);
        CHECK(config.native_resolution && config.widescreen_16_9 && !screen.inactive(Entry::Zoom));
    }

    // Android (switch on): Enter wraps OFF -> 16:9 -> ON -> OFF;
    // Left / Right step without wrapping; Zoom is inactive in OFF and 16:9.
    EnhancementsScreen::set_widescreen_option(true);
    {
        GameConfig config;
        config.native_resolution = false;
        config.widescreen_16_9 = false;
        EnhancementsScreen screen(fonts, config, pad_focus);
        choose(screen, Entry::Display);
        CHECK(screen.inactive(Entry::Zoom));

        // Enter cycle: OFF -> 16:9 -> ON -> OFF.
        choose(screen, Entry::Native);
        CHECK(!config.native_resolution && config.widescreen_16_9 && screen.inactive(Entry::Zoom));
        screen.key(gump_key::kEnter);
        CHECK(config.native_resolution && !config.widescreen_16_9 && !screen.inactive(Entry::Zoom));
        screen.key(gump_key::kEnter);
        CHECK(!config.native_resolution && !config.widescreen_16_9 && screen.inactive(Entry::Zoom));

        // Right steps OFF -> 16:9 -> ON and stops at ON.
        screen.key(gump_key::kRight);
        CHECK(!config.native_resolution && config.widescreen_16_9);
        screen.key(gump_key::kRight);
        CHECK(config.native_resolution && !config.widescreen_16_9);
        screen.key(gump_key::kRight);
        CHECK(config.native_resolution && !config.widescreen_16_9);

        // Left steps ON -> 16:9 -> OFF and stops at OFF.
        screen.key(gump_key::kLeft);
        CHECK(!config.native_resolution && config.widescreen_16_9);
        screen.key(gump_key::kLeft);
        CHECK(!config.native_resolution && !config.widescreen_16_9);
        screen.key(gump_key::kLeft);
        CHECK(!config.native_resolution && !config.widescreen_16_9);
    }
    EnhancementsScreen::set_widescreen_option(false);
}

// Port addition: the first launch's question (EditionQuestion): ENHANCED
// focused, left / right move, Enter answers, Escape does nothing; a press on
// a button answers it.
void test_edition_question() {
    FontSet fonts;
    EditionQuestion q(fonts);
    CHECK(!q.original_focused() && !q.original());
    q.key(gump_key::kEscape);
    CHECK(!q.original());
    q.key(gump_key::kLeft);
    CHECK(q.original_focused());
    q.key(gump_key::kRight);
    CHECK(!q.original_focused());
    q.key(gump_key::kEnter);
    CHECK(q.original() && !*q.original());
    q.key(gump_key::kLeft);  // answered: nothing changes
    CHECK(!q.original_focused() && !*q.original());
    EditionQuestion m(fonts);
    const EditionQuestion::Rect left = m.button(true), right = m.button(false);
    CHECK(left.x1 < right.x0 && left.y0 == right.y0);
    m.mouse_down(right.x1 + 5, right.y0 + 5);
    CHECK(!m.original());
    m.mouse_down(left.x0 + 5, left.y0 + 5);
    CHECK(m.original() && *m.original());
}

int main() {
    set_languages_dir(CRUSADER_LANGUAGES_DIR);  // the French texts (languages/fr/port.txt)
    test_keypad_digit_spacing();
    test_vibration_settings();
    test_keyboard_screen();
    test_enhancements_pages();
    test_no_regret();
    test_christmas_hat();
    test_widescreen_option();
    test_edition_question();
    if (failures == 0) std::printf("all ui checks passed\n");
    return failures == 0 ? 0 : 1;
}
