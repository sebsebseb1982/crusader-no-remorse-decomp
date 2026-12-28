#include "engine/ui/gamepad_screen.hpp"

#include "core/language.hpp"
#include "engine/ui/gump_keys.hpp"

#include <algorithm>

namespace crusader {

namespace {

// As wide as the keyboard screen's: the combinations ("SELECT + STICK L
// RECHTS", 295 pixels in font 14) need the room.
constexpr int kPanelX0 = 8, kPanelY0 = 2, kPanelX1 = 631, kPanelY1 = 477;
constexpr int kTitleY = 21;
constexpr int kRowX0 = 20, kRowX1 = 619, kRowY0 = 30, kRowStep = 14, kRowHeight = 13;
constexpr int kValueX0 = 311;
constexpr int kLabelX = kRowX0 + 8, kTextDrop = 11;  // glyphs hang from their baseline
constexpr int kHintY = 471;
// The buttons of the last line: "par defaut", "gravis gamepad" (the widest
// text, 196 pixels in font 14) and "retour", 8 pixels apart, the whole row wide.
constexpr int kButtonGap = 8;
constexpr int kButtonWidths[3] = {186, 212, 186};
static_assert(kButtonWidths[0] + kButtonWidths[1] + kButtonWidths[2] + 2 * kButtonGap == kRowX1 - kRowX0 + 1);
constexpr int kHintFont = 7;
constexpr std::uint8_t kFrameColour = 0x57, kGreen = 0x0C, kDimGreen = 0x75;
constexpr std::uint16_t kDelete = 0x153;

}  // namespace

GamepadScreen::GamepadScreen(const FontSet& fonts, GameConfig& config, int& focus)
    : fonts_(&fonts), config_(&config), focus_(&focus) {
    *focus_ = std::clamp(*focus_, 0, kRows - 1);
}

// @orig none: port-only gamepad screen
GamepadScreen::Rect GamepadScreen::row_rect(int row) const {
    if (row >= kDefaultRow) {  // a button of the last line
        const int y = kRowY0 + kRowStep * kDefaultRow;
        int x0 = kRowX0;
        for (int b = kDefaultRow; b < row; ++b) x0 += kButtonWidths[b - kDefaultRow] + kButtonGap;
        return {x0, y, x0 + kButtonWidths[row - kDefaultRow] - 1, y + kRowHeight - 1};
    }
    const int y = kRowY0 + kRowStep * row;
    return {kRowX0, y, kRowX1, y + kRowHeight - 1};
}

GamepadScreen::Rect GamepadScreen::value_rect(int row) const {
    const Rect r = row_rect(row);
    return {kValueX0, r.y0, r.x1, r.y1};
}

// "< 3 / 5 >", the value of a stick row.
// @orig none: port-only gamepad screen
std::string GamepadScreen::stick_value(int row) const {
    const PadSettings& pad = config_->pad;
    const int level = row == kAimRow ? pad.aim : pad.dead_zone + 1;
    const int levels = row == kAimRow ? PadSettings::kAimLevels : PadSettings::kDeadZoneLevels;
    return "< " + std::to_string(level) + " / " + std::to_string(levels) + " >";
}

// @orig none: port-only gamepad screen
std::string GamepadScreen::input_name(PadInput input) {
    if (input.button < 0) return tr("NONE");
    if (input.held < 0) return tr(kPadButtonLabels[input.button]);
    const auto part = [](int b) -> std::string { return b == kPadLeftStick ? "L3" : b == kPadRightStick ? "R3" : tr(kPadButtonLabels[b]); };
    return part(input.held) + " + " + part(input.button);
}

// Text in one colour: the font is drawn on a scratch surface, then its
// pixels are copied in `tint`. A negative tint keeps the font's own colours.
// @orig none: port-only gamepad screen

void GamepadScreen::print(Surface8& screen, int x, int y, const std::string& text, int tint) const {
    TextWriter writer(*fonts_, kFont);
    if (tint < 0) {
        writer.print(screen, x, y, text);
        return;
    }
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

// @orig none: port-only gamepad screen

void GamepadScreen::draw(Surface8& screen) const {
    screen.clear(0);
    outline(screen, kPanelX0, kPanelY0, kPanelX1, kPanelY1, kFrameColour);
    outline(screen, kPanelX0 + 2, kPanelY0 + 2, kPanelX1 - 2, kPanelY1 - 2, kFrameColour);
    const std::string title = tr("CONTROLLER");
    const int title_width = TextWriter(*fonts_, kFont).measure(title).width;
    print(screen, (screen.width - title_width) / 2, kTitleY, title, kGreen);

    const PadSettings& pad = config_->pad;
    for (int row = 0; row < kRows; ++row) {
        const Rect r = row_rect(row);
        const bool focused = row == *focus_;
        outline(screen, r.x0, r.y0, r.x1, r.y1, focused ? kGreen : kDimGreen);
        const int y = r.y0 + kTextDrop;
        const int tint = focused ? kGreen : kDimGreen;

        std::string label, value;
        if (row < kActionRows) {
            const int action = action_of(row);
            label = tr(kPadActions[action].label);
            value = waiting_ && focused ? tr("PRESS A KEY...") : input_name(pad.input_of(action));
        } else if (row == kAimRow) {
            label = tr("AIM SPEED");
            value = stick_value(row);
        } else if (row == kDeadZoneRow) {
            label = tr("DEAD ZONE");
            value = stick_value(row);
        } else {
            label = row == kDefaultRow ? tr("DEFAULTS") : row == kGravisRow ? tr("GRAVIS GAMEPAD") : tr("BACK");
            // Centred in its button.
            const int width = TextWriter(*fonts_, kFont).measure(label).width;
            print(screen, r.x0 + (r.x1 - r.x0 + 1 - width) / 2, y, label, tint);
            continue;
        }
        print(screen, kLabelX, y, label, tint);
        if (!value.empty()) print(screen, kValueX0 + 8, y, value, waiting_ && focused ? kGreen : -1);
    }

    // A one-line help under the rows, in the dim green of the labels.
    const std::string hint = waiting_ ? tr("PRESS A BUTTON, OR HOLD ONE + ANOTHER   ESC: CANCEL")
                                      : tr("CLICK: ASSIGN A BUTTON   DEL: CLEAR");
    TextWriter hint_writer(*fonts_, kHintFont);
    constexpr int kPad = 4, kAbove = 32, kHeight = 48;
    const int width = hint_writer.measure(hint).width;
    Surface8 scratch(width + 2 * kPad, kHeight);
    hint_writer.print(scratch, kPad, kAbove, hint);
    const int x0 = (screen.width - width) / 2;
    for (int sy = 0; sy < kHeight; ++sy) {
        for (int sx = 0; sx < scratch.width; ++sx) {
            const int dx = x0 - kPad + sx, dy = kHintY - kAbove + sy;
            if (scratch.row(sy)[sx] && dx >= 0 && dy >= 0 && dx < screen.width && dy < screen.height) {
                screen.row(dy)[dx] = kDimGreen;
            }
        }
    }
}

void GamepadScreen::change(int row, int delta) {
    PadSettings& p = config_->pad;
    if (row == kAimRow) p.aim = std::clamp(p.aim + delta, 1, PadSettings::kAimLevels);
    else if (row == kDeadZoneRow) p.dead_zone = std::clamp(p.dead_zone + delta, 0, PadSettings::kDeadZoneLevels - 1);
}

// @orig none: port-only gamepad screen

void GamepadScreen::activate(int row) {
    if (row < kActionRows) {
        waiting_ = true;
        wait_start_ = now_;
    } else if (row == kDefaultRow) {
        config_->pad = PadSettings{};
    } else if (row == kGravisRow) {
        config_->pad.buttons = PadSettings::gravis_buttons();  // the sticks' speed and dead zone stay
        config_->pad.combos = PadSettings::default_combos();
    } else if (row == kBackRow) {
        closed_ = true;
    } else {
        change(row, 1);
    }
}

// @orig none: port-only gamepad screen
void GamepadScreen::pad_button(PadInput input) {
    if (!waiting_ || input.button < 0 || input.button >= kPadButtonCount) return;
    if (input.held >= 0 && !input.is_combo()) return;
    waiting_ = false;
    config_->pad.assign(input, action_of(*focus_));
}

void GamepadScreen::update(std::uint32_t ticks) {
    now_ = ticks;
    if (waiting_ && now_ - wait_start_ >= kWaitTicks) waiting_ = false;
}

// @orig none: port-only gamepad screen

void GamepadScreen::key(std::uint16_t code) {
    if (closed_) return;
    if (waiting_) {  // only Escape: the buttons come through pad_button()
        if (code == gump_key::kEscape) waiting_ = false;
        return;
    }
    int& focus = *focus_;
    switch (code) {
    case gump_key::kEscape: closed_ = true; break;
    case gump_key::kEnter: activate(focus); break;
    case kDelete:
        if (focus < kActionRows) config_->pad.unbind(action_of(focus));
        break;
    // The last line's buttons: up leaves them for the row above, down stays,
    // left and right go from one to the next.
    case gump_key::kUp:
    case '8': focus = focus >= kDefaultRow ? kDefaultRow - 1 : std::max(focus - 1, 0); break;
    case gump_key::kDown:
    case '2':
        if (focus < kDefaultRow) ++focus;
        break;
    case gump_key::kLeft:
    case '4':
        if (focus >= kDefaultRow) focus = std::max(focus - 1, static_cast<int>(kDefaultRow));
        else change(focus, -1);
        break;
    case gump_key::kRight:
    case '6':
        if (focus >= kDefaultRow) focus = std::min(focus + 1, static_cast<int>(kBackRow));
        else change(focus, 1);
        break;
    default: break;
    }
}

// @orig none: port-only gamepad screen

void GamepadScreen::mouse_down(int x, int y) {
    if (closed_) return;
    waiting_ = false;  // any click cancels the wait
    for (int row = 0; row < kRows; ++row) {
        if (!row_rect(row).contains(x, y)) continue;
        *focus_ = row;
        if (row == kAimRow || row == kDeadZoneRow) {
            if (value_rect(row).contains(x, y)) {
                // The text is left-aligned in the wide value box: the "<" and
                // ">" are told apart by the middle of the text, not of the box.
                const int text_width = TextWriter(*fonts_, kFont).measure(stick_value(row)).width;
                change(row, x < kValueX0 + 8 + text_width / 2 ? -1 : 1);
            }
        } else if (row >= kDefaultRow) {
            activate(row);
        } else if (value_rect(row).contains(x, y)) {
            activate(row);
        }
        return;
    }
}

}  // namespace crusader
