#include "engine/ui/enhancements_screen.hpp"

#include "core/language.hpp"
#include "engine/ui/gump_keys.hpp"

#include <algorithm>
#include <utility>

namespace crusader {

namespace {

// At most 12 rows a page.
constexpr int kPanelX0 = 100, kPanelY0 = 34, kPanelX1 = 539, kPanelY1 = 465;
constexpr int kTitleY = 66, kIconSize = 14, kIconGap = 8;
constexpr int kRowX0 = 130, kRowX1 = 509, kRowY0 = 90, kRowStep = 26, kRowHeight = 24;
constexpr int kTextDrop = 17, kRowPad = 18;  // glyphs hang from their baseline
constexpr std::uint8_t kFrameColour = 0x57, kGreen = 0x0C, kDimGreen = 0x75;
// A row that does nothing as things are (MISC.PAL): focused, not.
constexpr std::uint8_t kInactiveFocused = 0x1C, kInactive = 0x7F;

// @orig none: screen of the port's enhancements
void print_tinted(Surface8& screen, const FontSet& fonts, int x, int y, const std::string& text, int tint) {
    crusader::print_tinted(screen, fonts, EnhancementsScreen::kFont, x, y, text, tint);
}

}  // namespace

// @orig none: screen of the port's enhancements
void print_tinted(Surface8& screen, const FontSet& fonts, int font, int x, int y, const std::string& text, int tint) {
    TextWriter writer(fonts, font);
    constexpr int kPad = 4, kAbove = 32, kHeight = 48;
    const int width = writer.measure(text).width + 2 * kPad;
    Surface8 scratch(width, kHeight);
    writer.print(scratch, kPad, kAbove, text);
    for (int sy = 0; sy < kHeight; ++sy) {
        for (int sx = 0; sx < width; ++sx) {
            const int dx = x - kPad + sx, dy = y - kAbove + sy;
            if (scratch.row(sy)[sx] && dx >= 0 && dy >= 0 && dx < screen.width && dy < screen.height) {
                screen.row(dy)[dx] = static_cast<std::uint8_t>(tint);
            }
        }
    }
}

// @orig none: port-only enhancements window
void draw_rounded_box(Surface8& screen, int x0, int y0, int x1, int y1, int fill, std::uint8_t colour) {
    // Corners cut over three pixels, like the frames of the original buttons.
    constexpr int kInset[3] = {3, 2, 1};
    for (int y = y0; y <= y1; ++y) {
        const int d = std::min(y - y0, y1 - y);
        const int in = d < 3 ? kInset[d] : 0;
        if (fill >= 0) fill_rect(screen, x0 + in, y, x1 - in, y, static_cast<std::uint8_t>(fill));
        if (d == 0) {
            hline(screen, x0 + in, y, x1 - in, colour);
        } else {
            outline(screen, x0 + in, y, x0 + in, y, colour);
            outline(screen, x1 - in, y, x1 - in, y, colour);
        }
    }
}

// @orig none: port-only enhancements window
void draw_plus_icon(Surface8& screen, int x, int y, int size, std::uint8_t colour) {
    outline(screen, x, y, x + size - 1, y + size - 1, colour);
    const int mid = x + size / 2, midy = y + size / 2;
    const int arm = size / 2 - 2;
    fill_rect(screen, mid - arm, midy - 1, mid + arm, midy, colour);
    fill_rect(screen, mid - 1, midy - arm, mid, midy + arm, colour);
}

namespace {

using Entry = EnhancementsScreen::Entry;
using Page = EnhancementsScreen::Page;

constexpr Entry kMainEntriesNoRegret[] = {Entry::Controls, Entry::Display, Entry::Effects,
                                          Entry::Game,     Entry::Bonus,   Entry::NoRegret, Entry::Back};
constexpr Entry kMainEntries[] = {Entry::Controls, Entry::Display, Entry::Effects,
                                  Entry::Game,     Entry::Bonus,   Entry::Back};
constexpr Entry kControlsEntries[] = {Entry::Keyboard,   Entry::Pad,         Entry::Directional, Entry::Aim,
                                      Entry::Draw,       Entry::PreciseAim,  Entry::Run,
                                      Entry::Vibration,  Entry::VibrationIntensity, Entry::AnalogueMovement, Entry::Back};
constexpr Entry kDisplayEntries[] = {Entry::Native,     Entry::Zoom,     Entry::Smooth,          Entry::FrameRate,
                                     Entry::Follow,     Entry::Lighting, Entry::LightingQuality, Entry::Smoke,
                                     Entry::Flashlight, Entry::CeilingLights, Entry::Ambient,     Entry::Back};

// The lighting quality's names (GameConfig::lighting_quality).
// @orig none: port-only enhancements window
std::string quality_label(int quality) {
    return quality <= 0 ? tr("LOW") : quality >= 2 ? tr("HIGH") : tr("MEDIUM");
}
constexpr Entry kEffectsEntries[] = {Entry::Impact,     Entry::Blood,      Entry::Casings,
                                     Entry::BarrelLeaks, Entry::Debris,    Entry::SmoothFalls, Entry::LaserSight,
                                     Entry::LaserColour, Entry::Back};
constexpr Entry kGameEntries[] = {Entry::Autosave, Entry::InstantQuickSave, Entry::AdvancedAi, Entry::FireOnMove,
                                  Entry::RealisticReach, Entry::Keycards, Entry::FixBugs, Entry::Language,
                                  Entry::Updates, Entry::News, Entry::VoxelSilencer, Entry::Back};
constexpr Entry kBonusEntries[] = {Entry::Minigun, Entry::Railgun, Entry::RemainsLoot, Entry::Back};
// From 24 to 31 December (EnhancementsScreen::set_christmas_option).
constexpr Entry kBonusEntriesChristmas[] = {Entry::Minigun, Entry::Railgun, Entry::Christmas, Entry::RemainsLoot,
                                            Entry::Back};
constexpr Entry kNoRegretEntries[] = {Entry::FrontRoll, Entry::CrouchedSteps, Entry::Back};

// The name of a row that opens something (a page, the controller screen,
// "retour"), shown in its middle.
// @orig none: port-only enhancements window
std::string button_label(Entry entry) {
    switch (entry) {
    case Entry::Controls: return tr("CONTROLS");
    case Entry::Display: return tr("DISPLAY");
    case Entry::Effects: return tr("EFFECTS");
    case Entry::Game: return tr("GAME");
    case Entry::Bonus: return tr("BONUS");
    case Entry::NoRegret: return tr("NO REGRET");
    case Entry::Keyboard: return tr("KEYBOARD AND MOUSE");
    case Entry::Pad: return tr("CONTROLLER");
    case Entry::Back: return tr("BACK");
    default: return {};
    }
}

// The page a row of the first page opens.
// @orig none: port-only enhancements window
Page page_of(Entry entry) {
    switch (entry) {
    case Entry::Controls: return Page::Controls;
    case Entry::Display: return Page::Display;
    case Entry::Effects: return Page::Effects;
    case Entry::Game: return Page::Game;
    case Entry::Bonus: return Page::Bonus;
    case Entry::NoRegret: return Page::NoRegret;
    default: return Page::Main;
    }
}

}  // namespace

bool EnhancementsScreen::widescreen_option_ = false;

void EnhancementsScreen::set_widescreen_option(bool on) { widescreen_option_ = on; }

bool EnhancementsScreen::widescreen_option() { return widescreen_option_; }

bool EnhancementsScreen::christmas_option_ = false;

void EnhancementsScreen::set_christmas_option(bool on) { christmas_option_ = on; }

bool EnhancementsScreen::christmas_option() { return christmas_option_; }

EnhancementsScreen::EnhancementsScreen(const FontSet& fonts, GameConfig& config, int& pad_focus,
                                       std::function<void()> vibration_preview)
    : fonts_(&fonts), config_(&config), pad_focus_(&pad_focus), vibration_preview_(std::move(vibration_preview)) {}

// @orig none: port-only enhancements window
std::string EnhancementsScreen::option_name(Entry entry) {
    switch (entry) {
    case Entry::Directional: return tr("DIRECTIONAL MOVE");
    case Entry::Aim: return tr("DIRECTIONAL AIM");
    case Entry::Draw: return tr("DRAW ON AIM");
    case Entry::PreciseAim: return tr("PRECISE AIM");
    case Entry::Run: return tr("TOGGLE RUN");
    case Entry::Vibration: return tr("VIBRATION");
    case Entry::VibrationIntensity: return tr("INTENSITY");
    case Entry::Native: return tr("NATIVE RESOLUTION");
    case Entry::Zoom: return tr("ZOOM");
    case Entry::Smooth: return tr("SMOOTHING");
    case Entry::FrameRate: return tr("FRAME RATE");
    case Entry::Follow: return tr("CAMERA FOLLOW");
    case Entry::Lighting: return tr("3D LIGHTING");
    case Entry::AnalogueMovement: return tr("ANALOGUE MOVEMENT");
    case Entry::VoxelSilencer: return tr("VOXEL SILENCER");
    case Entry::LightingQuality: return tr("LIGHTING QUALITY");
    case Entry::Smoke: return tr("VOLUMETRIC SMOKE");
    case Entry::Flashlight: return tr("FLASHLIGHT");
    case Entry::CeilingLights: return tr("CEILING LIGHTS");
    case Entry::Ambient: return tr("AMBIENT LIGHT");
    case Entry::Impact: return tr("IMPACT MARKS");
    case Entry::Blood: return tr("BLOOD");
    case Entry::Casings: return tr("CASINGS");
    case Entry::BarrelLeaks: return tr("LEAKING BARRELS");
    case Entry::Debris: return tr("DEBRIS");
    case Entry::SmoothFalls: return tr("SMOOTH FALLS");
    case Entry::LaserSight: return tr("LASER SIGHT");
    case Entry::LaserColour: return tr("LASER COLOUR");
    case Entry::Autosave: return tr("AUTOSAVE");
    case Entry::InstantQuickSave: return tr("INSTANT QUICK SAVE");
    case Entry::AdvancedAi: return tr("ADVANCED AI");
    case Entry::FireOnMove: return tr("FIRE ON THE MOVE");
    case Entry::RealisticReach: return tr("REALISTIC REACH");
    case Entry::Keycards: return tr("KEYCARD DISPLAY");
    case Entry::FixBugs: return tr("ORIGINAL BUG FIXES");
    case Entry::Language: return tr("LANGUAGE");
    case Entry::Updates: return tr("UPDATES");
    case Entry::News: return tr("NEWS");
    case Entry::Christmas: return tr("CHRISTMAS MODE");
    case Entry::Minigun: return tr("MINIGUN");
    case Entry::Railgun: return tr("RAIL GUN");
    case Entry::RemainsLoot: return tr("LOOT FROM REMAINS");
    case Entry::FrontRoll: return tr("FRONT ROLL");
    case Entry::CrouchedSteps: return tr("CROUCHED STEPS");
    default: return button_label(entry);
    }
}

// @orig none: port-only enhancements window
std::span<const EnhancementsScreen::Entry> EnhancementsScreen::entries() const {
    switch (page_) {
    case Page::NoRegret: return kNoRegretEntries;
    case Page::Controls: return kControlsEntries;
    case Page::Display: return kDisplayEntries;
    case Page::Effects: return kEffectsEntries;
    case Page::Game: return kGameEntries;
    case Page::Bonus:
        return christmas_option_ ? std::span<const Entry>(kBonusEntriesChristmas) : std::span<const Entry>(kBonusEntries);
    default:
        return no_regret_available() ? std::span<const Entry>(kMainEntriesNoRegret) : std::span<const Entry>(kMainEntries);
    }
}

// @orig none: port-only enhancements window
bool EnhancementsScreen::inactive(Entry entry) const {
    // The 3D lighting's own options: without it, nothing of them is drawn.
    return ((entry == Entry::LightingQuality || entry == Entry::Smoke || entry == Entry::Flashlight ||
             entry == Entry::CeilingLights || entry == Entry::Ambient) &&
            !config_->lighting) ||
           // The laser sight's colour, without it.
           (entry == Entry::LaserColour && !config_->laser_sight) ||
           // Zoom only applies to full native resolution (not 4:3 640x480 or Android's 16:9 854x480).
           (entry == Entry::Zoom && (!config_->native_resolution || (widescreen_option_ && config_->widescreen_16_9)));
}

// @orig none: port-only enhancements window
int EnhancementsScreen::row_of(Entry entry) const {
    const auto list = entries();
    for (std::size_t i = 0; i < list.size(); ++i)
        if (list[i] == entry) return static_cast<int>(i);
    return -1;
}

EnhancementsScreen::Rect EnhancementsScreen::row_rect(int row) const {
    const int y = kRowY0 + kRowStep * row;
    return {kRowX0, y, kRowX1, y + kRowHeight - 1};
}

// @orig none: port-only enhancements window
void EnhancementsScreen::draw(Surface8& screen) const {
    if (pad_) {
        pad_->draw(screen);
        return;
    }
    if (keys_) {
        keys_->draw(screen);
        return;
    }
    screen.clear(0);
    // The frame ends below the last row (kPanelY1 at the most).
    const int panel_y1 = std::min(kPanelY1, row_rect(static_cast<int>(entries().size()) - 1).y1 + 22);
    draw_rounded_box(screen, kPanelX0, kPanelY0, kPanelX1, panel_y1, -1, kFrameColour);
    draw_rounded_box(screen, kPanelX0 + 3, kPanelY0 + 3, kPanelX1 - 3, panel_y1 - 3, -1, kFrameColour);

    const std::string title = page_ == Page::Main ? tr("ENHANCEMENTS")
                              : page_ == Page::Controls ? button_label(Entry::Controls)
                              : page_ == Page::Display  ? button_label(Entry::Display)
                              : page_ == Page::Effects  ? button_label(Entry::Effects)
                              : page_ == Page::Game     ? button_label(Entry::Game)
                              : page_ == Page::NoRegret ? button_label(Entry::NoRegret)
                                                        : button_label(Entry::Bonus);
    const int title_width = TextWriter(*fonts_, kFont).measure(title).width;
    const int x0 = (screen.width - (kIconSize + kIconGap + title_width)) / 2;
    draw_plus_icon(screen, x0, kTitleY - 12, kIconSize, kGreen);
    print_tinted(screen, *fonts_, x0 + kIconSize + kIconGap, kTitleY, title, kGreen);

    const auto list = entries();
    for (int row = 0; row < static_cast<int>(list.size()); ++row) {
        const Entry entry = list[static_cast<std::size_t>(row)];
        const Rect r = row_rect(row);
        const bool focused = row == focus_;
        const int tint = inactive(entry) ? (focused ? kInactiveFocused : kInactive) : focused ? kGreen : kDimGreen;
        draw_rounded_box(screen, r.x0, r.y0, r.x1, r.y1, -1, static_cast<std::uint8_t>(tint));
        const TextWriter writer(*fonts_, kFont);
        const std::string label = button_label(entry);
        if (!label.empty()) {
            const int width = writer.measure(label).width;
            print_tinted(screen, *fonts_, r.x0 + (r.x1 - r.x0 + 1 - width) / 2, r.y0 + kTextDrop, label, tint);
            continue;
        }
        // An option: its name on the left, its state on the right.
        const std::string name = option_name(entry);
        bool on = false;
        std::string value;
        switch (entry) {
        case Entry::Directional:
            on = config_->directional_move;
            break;
        case Entry::Aim:
            on = config_->directional_aim;
            break;
        case Entry::Draw:
            on = config_->draw_on_aim;
            break;
        case Entry::PreciseAim:
            on = config_->precise_aim;
            break;
        case Entry::Run:
            on = config_->toggle_run;
            break;
        case Entry::Vibration:
            on = config_->vibration;
            break;
        case Entry::VibrationIntensity:
            value = std::to_string(config_->vibration_intensity) + "%";
            break;
        case Entry::Native:
            if (widescreen_option_ && config_->widescreen_16_9) value = "16:9";
            else on = config_->native_resolution;
            break;
        case Entry::Zoom: {
            const int pct = config_->view_zoom_pct;
            if (!pct) value = tr("AUTO");
            else value = "x" + std::to_string(pct / 100) + (pct % 100 == 50 ? ".5" : "");
            break;
        }
        case Entry::Smooth:
            on = config_->smooth_scaling;
            break;
        case Entry::FrameRate:
            value = config_->frame_limit ? std::to_string(config_->frame_limit) : tr("MAX");
            break;
        case Entry::Follow:
            on = config_->follow_player;
            break;
        case Entry::Lighting:
            on = config_->lighting;
            break;
        case Entry::AnalogueMovement:
            on = config_->analogue_movement;
            break;
        case Entry::VoxelSilencer:
            on = config_->voxel_silencer;
            // Its library being generated: how far.
            if (config_->voxel_generation >= 0) value = std::to_string(int(config_->voxel_generation * 100)) + "%";
            break;
        case Entry::LightingQuality:
            value = quality_label(config_->lighting_quality);
            break;
        case Entry::Smoke:
            on = config_->volumetric_smoke;
            break;
        case Entry::Flashlight:
            on = config_->flashlight;
            break;
        case Entry::CeilingLights:
            on = config_->ceiling_lights;
            break;
        case Entry::Ambient:
            value = std::to_string(config_->ambient_light) + "%";
            break;
        case Entry::Impact:
            on = config_->impact_marks;
            break;
        case Entry::Blood:
            if (config_->blood_marks && config_->gore_mode) value = tr("GORE");
            else on = config_->blood_marks;
            break;
        case Entry::Casings:
            on = config_->casings;
            break;
        case Entry::BarrelLeaks:
            on = config_->barrel_leaks;
            break;
        case Entry::Debris:
            on = config_->debris;
            break;
        case Entry::SmoothFalls:
            on = config_->smooth_falls;
            break;
        case Entry::LaserSight:
            on = config_->laser_sight;
            break;
        case Entry::LaserColour:
            switch (config_->laser_colour) {
            case 1: value = tr("GREEN"); break;
            case 2: value = tr("BLUE"); break;
            default: value = tr("RED"); break;
            }
            break;
        case Entry::Autosave:
            on = config_->autosave;
            break;
        case Entry::InstantQuickSave:
            on = config_->instant_quick_save;
            break;
        case Entry::AdvancedAi:
            on = config_->advanced_ai;
            break;
        case Entry::FireOnMove:
            on = config_->fire_on_move;
            break;
        case Entry::RealisticReach:
            on = config_->realistic_reach;
            break;
        case Entry::Keycards:
            on = config_->keycard_display;
            break;
        case Entry::FixBugs:
            on = config_->fix_original_bugs;
            break;
        case Entry::Language:
            value = selected_language().id.empty() ? tr("AUTO") : selected_language().name;
            break;
        case Entry::Updates:
            on = config_->check_updates == 1;
            break;
        case Entry::News:
            on = config_->check_news == 1;
            break;
        case Entry::Christmas:
            on = config_->christmas;
            break;
        case Entry::Minigun:
            on = config_->minigun;
            break;
        case Entry::Railgun:
            on = config_->railgun;
            break;
        case Entry::RemainsLoot:
            on = config_->remains_loot;
            break;
        case Entry::FrontRoll:
            on = config_->front_roll;
            break;
        case Entry::CrouchedSteps:
            on = config_->crouched_steps;
            break;
        default: break;
        }
        if (value.empty()) value = on ? tr("ON") : tr("OFF");
        print_tinted(screen, *fonts_, r.x0 + kRowPad, r.y0 + kTextDrop, name, tint);
        print_tinted(screen, *fonts_, r.x1 + 1 - kRowPad - writer.measure(value).width, r.y0 + kTextDrop, value, tint);
    }
    // The language's data files (pictures, scripts, subtitles...) are read at
    // start-up: under the window, a note when the one picked differs.
    if (page_ == Page::Game && language_needs_restart()) {
        const std::string note = tr("RESTART TO LOAD ITS GAME FILES");
        const int width = TextWriter(*fonts_, kFont).measure(note).width;
        print_tinted(screen, *fonts_, (screen.width - width) / 2, panel_y1 + 24, note, kDimGreen);
    }
    if (page_ == Page::Game && focus_ == row_of(Entry::VoxelSilencer)) {
        // Without its library, the option generates it from the game data
        // (game/voxel_generator.hpp): a bar shows how far it is.
        const bool generating = config_->voxel_generation >= 0;
        const std::string note = generating                          ? tr("GENERATING THE VOXEL MODEL")
                                 : config_->voxel_generation_failed  ? tr("VOXEL MODEL GENERATION FAILED")
                                 : config_->voxel_library_available ? tr("GAMEPAD RECOMMENDED")
                                                                     : tr("GENERATED ON FIRST USE");
        const int width = TextWriter(*fonts_, kFont).measure(note).width;
        const int y = panel_y1 + (language_needs_restart() ? 44 : 30);
        print_tinted(screen, *fonts_, (screen.width - width) / 2, y, note, kDimGreen);
        if (generating) {
            constexpr int kBarWidth = 160, kBarHeight = 6;
            const int x0 = (screen.width - kBarWidth) / 2, y0 = y + 8;
            const int x1 = x0 + kBarWidth - 1, y1 = y0 + kBarHeight - 1;
            hline(screen, x0, y0, x1, kDimGreen);
            hline(screen, x0, y1, x1, kDimGreen);
            vline(screen, x0, y0, y1, kDimGreen);
            vline(screen, x1, y0, y1, kDimGreen);
            const int filled = int(std::clamp(config_->voxel_generation, 0.0f, 1.0f) * float(kBarWidth - 4));
            if (filled > 0) fill_rect(screen, x0 + 2, y0 + 2, x0 + 1 + filled, y1 - 2, kGreen);
        }
    }
    if (focus_ == row_of(Entry::AnalogueMovement)) {
        const std::string note = tr("360 DEGREE MOVEMENT AND WALL SLIDING");
        const int width = TextWriter(*fonts_, kFont).measure(note).width;
        print_tinted(screen, *fonts_, (screen.width - width) / 2, panel_y1 + 30, note, kDimGreen);
    }
    // The No Regret page: the keys of its moves (no_regret_moves.hpp).
    if (page_ == Page::NoRegret) {
        int y = panel_y1 + 30;
        for (const std::string& note : {tr("CTRL + UP: FRONT ROLL"), tr("KNEELING, ALT + ARROWS: STEPS")}) {
            const int width = TextWriter(*fonts_, kFont).measure(note).width;
            print_tinted(screen, *fonts_, (screen.width - width) / 2, y, note, kDimGreen);
            y += 26;
        }
    }
}

// @orig none: port-only enhancements window
void EnhancementsScreen::open(Page page) {
    page_ = page;
    focus_ = 0;
}

// From a page, the first one with that page's row focused; from the first
// one, closed.
// @orig none: port-only enhancements window
void EnhancementsScreen::back() {
    if (page_ == Page::Main) {
        closed_ = true;
        return;
    }
    const Entry from = page_ == Page::Controls ? Entry::Controls
                       : page_ == Page::Display ? Entry::Display
                       : page_ == Page::Effects ? Entry::Effects
                       : page_ == Page::Game    ? Entry::Game
                       : page_ == Page::NoRegret ? Entry::NoRegret
                                                : Entry::Bonus;
    page_ = Page::Main;
    focus_ = std::max(row_of(from), 0);
}

// @orig none: port-only enhancements window
void EnhancementsScreen::activate(int row) {
    const auto list = entries();
    if (row < 0 || row >= static_cast<int>(list.size())) return;
    focus_ = row;
    if (inactive(list[static_cast<std::size_t>(row)])) return;
    switch (list[static_cast<std::size_t>(row)]) {
    case Entry::Controls:
    case Entry::Display:
    case Entry::Effects:
    case Entry::Game:
    case Entry::Bonus:
    case Entry::NoRegret: open(page_of(list[static_cast<std::size_t>(row)])); break;
    case Entry::Keyboard: keys_ = std::make_unique<KeyboardScreen>(*fonts_, *config_, keys_focus_); break;
    case Entry::Pad: pad_ = std::make_unique<GamepadScreen>(*fonts_, *config_, *pad_focus_); break;
    case Entry::Directional: config_->directional_move = !config_->directional_move; break;
    case Entry::Aim: config_->directional_aim = !config_->directional_aim; break;
    case Entry::Draw: config_->draw_on_aim = !config_->draw_on_aim; break;
    case Entry::PreciseAim: config_->precise_aim = !config_->precise_aim; break;
    case Entry::Run: config_->toggle_run = !config_->toggle_run; break;
    case Entry::Vibration: config_->vibration = !config_->vibration; break;
    case Entry::VibrationIntensity:
        config_->vibration_intensity = (config_->vibration_intensity + 10) % 110;
        if (vibration_preview_) vibration_preview_();
        break;
    case Entry::Native:
        if (widescreen_option_) {
            // Off (640x480), 16:9 (854x480), on (native screen), off.
            if (!config_->native_resolution && !config_->widescreen_16_9) {
                config_->widescreen_16_9 = true;
            } else if (config_->widescreen_16_9) {
                config_->widescreen_16_9 = false;
                config_->native_resolution = true;
            } else {
                config_->native_resolution = false;
                config_->widescreen_16_9 = false;
            }
        } else {
            config_->native_resolution = !config_->native_resolution;
        }
        break;
    case Entry::Zoom:
        config_->view_zoom_pct = GameConfig::next_view_zoom(config_->view_zoom_pct, config_->view_zoom_limit_pct);
        break;
    case Entry::Smooth: config_->smooth_scaling = !config_->smooth_scaling; break;
    // No limit, or one frame a tick (GameConfig::frame_limit).
    case Entry::FrameRate: config_->frame_limit = config_->frame_limit ? 0 : 60; break;
    case Entry::Follow: config_->follow_player = !config_->follow_player; break;
    case Entry::Lighting: config_->lighting = !config_->lighting; break;
    case Entry::AnalogueMovement: config_->analogue_movement = !config_->analogue_movement; break;
    case Entry::VoxelSilencer: config_->voxel_silencer = !config_->voxel_silencer; break;
    case Entry::LightingQuality: config_->lighting_quality = (std::clamp(config_->lighting_quality, 0, 2) + 1) % 3; break;
    case Entry::Smoke: config_->volumetric_smoke = !config_->volumetric_smoke; break;
    case Entry::Flashlight: config_->flashlight = !config_->flashlight; break;
    case Entry::CeilingLights: config_->ceiling_lights = !config_->ceiling_lights; break;
    case Entry::Ambient: config_->ambient_light = (config_->ambient_light + 5) % 105; break;
    case Entry::Impact: config_->impact_marks = !config_->impact_marks; break;
    case Entry::Blood:
        // Off, on, gore, off.
        if (!config_->blood_marks) {
            config_->blood_marks = true;
            config_->gore_mode = false;
        } else if (!config_->gore_mode) {
            config_->gore_mode = true;
        } else {
            config_->blood_marks = false;
            config_->gore_mode = false;
        }
        break;
    case Entry::Casings: config_->casings = !config_->casings; break;
    case Entry::BarrelLeaks: config_->barrel_leaks = !config_->barrel_leaks; break;
    case Entry::Debris: config_->debris = !config_->debris; break;
    case Entry::SmoothFalls: config_->smooth_falls = !config_->smooth_falls; break;
    case Entry::LaserSight: config_->laser_sight = !config_->laser_sight; break;
    case Entry::LaserColour: config_->laser_colour = (config_->laser_colour + 1) % 3; break;
    case Entry::Autosave: config_->autosave = !config_->autosave; break;
    case Entry::InstantQuickSave: config_->instant_quick_save = !config_->instant_quick_save; break;
    case Entry::RemainsLoot: config_->remains_loot = !config_->remains_loot; break;
    case Entry::FrontRoll: config_->front_roll = !config_->front_roll; break;
    case Entry::CrouchedSteps: config_->crouched_steps = !config_->crouched_steps; break;
    case Entry::AdvancedAi: config_->advanced_ai = !config_->advanced_ai; break;
    case Entry::FireOnMove: config_->fire_on_move = !config_->fire_on_move; break;
    case Entry::RealisticReach: config_->realistic_reach = !config_->realistic_reach; break;
    case Entry::Keycards: config_->keycard_display = !config_->keycard_display; break;
    case Entry::FixBugs: config_->fix_original_bugs = !config_->fix_original_bugs; break;
    case Entry::Language: {
        // The next language offered, back to the data's after the last.
        const auto choices = language_choices();
        std::size_t i = 0;
        while (i < choices.size() && choices[i].id != selected_language().id) ++i;
        config_->language = choices[i + 1 < choices.size() ? i + 1 : 0].id;
        select_language(config_->language);
        break;
    }
    case Entry::Updates: config_->check_updates = config_->check_updates == 1 ? 0 : 1; break;
    case Entry::News: config_->check_news = config_->check_news == 1 ? 0 : 1; break;
    case Entry::Christmas: config_->christmas = !config_->christmas; break;
    case Entry::Minigun: config_->minigun = !config_->minigun; break;
    case Entry::Railgun: config_->railgun = !config_->railgun; break;
    case Entry::Back: back(); break;
    }
}

// @orig none: port-only enhancements window
void EnhancementsScreen::key(std::uint16_t code) {
    if (pad_) {
        pad_->key(code);
        if (pad_->closed()) pad_.reset();
        return;
    }
    if (keys_) {
        keys_->key(code);
        if (keys_->closed()) keys_.reset();
        return;
    }
    if (closed_) return;
    const bool on_native = widescreen_option_ && row_of(Entry::Native) == focus_;
    const bool on_intensity = row_of(Entry::VibrationIntensity) == focus_;
    const bool on_ambient = row_of(Entry::Ambient) == focus_ && !inactive(Entry::Ambient);
    const bool on_quality = row_of(Entry::LightingQuality) == focus_ && !inactive(Entry::LightingQuality);
    const bool on_laser_colour = row_of(Entry::LaserColour) == focus_ && !inactive(Entry::LaserColour);
    switch (code) {
    case gump_key::kEscape: back(); break;
    case gump_key::kEnter: activate(focus_); break;
    case gump_key::kLeft:
    case '4':
        if (on_intensity && config_->vibration_intensity > 0) {
            config_->vibration_intensity -= 10;
            if (vibration_preview_) vibration_preview_();
        }
        if (on_ambient) config_->ambient_light = std::max(config_->ambient_light - 5, 0);
        if (on_quality) config_->lighting_quality = std::clamp(config_->lighting_quality - 1, 0, 2);
        if (on_laser_colour) config_->laser_colour = (config_->laser_colour + 2) % 3;
        if (on_native) {
            if (config_->widescreen_16_9) {
                config_->widescreen_16_9 = false;
                config_->native_resolution = false;
            } else if (config_->native_resolution) {
                config_->native_resolution = false;
                config_->widescreen_16_9 = true;
            }
        }
        break;
    case gump_key::kRight:
    case '6':
        if (on_intensity && config_->vibration_intensity < 100) {
            config_->vibration_intensity += 10;
            if (vibration_preview_) vibration_preview_();
        }
        if (on_ambient) config_->ambient_light = std::min(config_->ambient_light + 5, 100);
        if (on_quality) config_->lighting_quality = std::clamp(config_->lighting_quality + 1, 0, 2);
        if (on_laser_colour) config_->laser_colour = (config_->laser_colour + 1) % 3;
        if (on_native) {
            if (!config_->native_resolution && !config_->widescreen_16_9) {
                config_->widescreen_16_9 = true;
            } else if (config_->widescreen_16_9) {
                config_->widescreen_16_9 = false;
                config_->native_resolution = true;
            }
        }
        break;
    case gump_key::kUp:
    case '8': focus_ = std::max(focus_ - 1, 0); break;
    case gump_key::kDown:
    case '2': focus_ = std::min(focus_ + 1, static_cast<int>(entries().size()) - 1); break;
    default: break;
    }
}

// @orig none: port-only enhancements window
void EnhancementsScreen::mouse_down(int x, int y) {
    if (pad_) {
        pad_->mouse_down(x, y);
        if (pad_->closed()) pad_.reset();
        return;
    }
    if (keys_) {
        keys_->mouse_down(x, y);
        if (keys_->closed()) keys_.reset();
        return;
    }
    if (closed_) return;
    for (int row = 0; row < static_cast<int>(entries().size()); ++row) {
        if (row_rect(row).contains(x, y)) {
            activate(row);
            return;
        }
    }
}

void EnhancementsScreen::update(std::uint32_t ticks) {
    if (pad_) pad_->update(ticks);
    if (keys_) keys_->update(ticks);
}

}  // namespace crusader
