#include "engine/ui/keyboard_screen.hpp"

#include "core/language.hpp"
#include "engine/ui/enhancements_screen.hpp"
#include "engine/ui/gump_keys.hpp"

#include <algorithm>

namespace crusader {

namespace {

// The controller screen's layout (gamepad_screen.cpp), wider: the German
// names and the combinations ("CTRL + FLECHE GAUCHE") need the room.
constexpr int kPanelX0 = 8, kPanelY0 = 10, kPanelX1 = 631, kPanelY1 = 477;
constexpr int kTitleY = 34;
constexpr int kRowX0 = 20, kRowX1 = 619, kRowY0 = 44, kRowStep = 14, kRowHeight = 13;
constexpr int kValueX0 = 326;
constexpr int kLabelX = kRowX0 + 8, kTextDrop = 11;  // glyphs hang from their baseline
constexpr int kHintY = 471;
constexpr int kHintFont = 7;
constexpr std::uint8_t kFrameColour = 0x57, kGreen = 0x0C, kDimGreen = 0x75;
constexpr std::uint16_t kDelete = 0x153;

}  // namespace

KeyboardScreen::KeyboardScreen(const FontSet& fonts, GameConfig& config, int& focus)
    : fonts_(&fonts), config_(&config), focus_(&focus) {
    *focus_ = std::clamp(*focus_, 0, kRows - 1);
}

KeyboardScreen::Rect KeyboardScreen::row_rect(int row) const {
    const int y = kRowY0 + kRowStep * row;
    return {kRowX0, y, kRowX1, y + kRowHeight - 1};
}

KeyboardScreen::Rect KeyboardScreen::value_rect(int row) const {
    const Rect r = row_rect(row);
    return {kValueX0, r.y0, r.x1, r.y1};
}

// A combination left on nothing is still done by the keys of its parts.
// @orig none: port-only keyboard screen
std::string KeyboardScreen::value_of(int action) const {
    const KeySettings& keys = config_->keys;
    const int input = keys.inputs[static_cast<std::size_t>(action)];
    if (input != kInputNone) return input_label(input);
    const PadAction& k = kKeyActions[static_cast<std::size_t>(action)];
    const int modifier = modifier_action(k.modifier);
    const int plain = plain_action(k.scancode, k.extended);
    if (modifier < 0) return tr("NONE");
    // A key that is no action's (D of "drop weapon") is its own while no action has it.
    const int own = crusader::key_input(k.scancode, k.extended);
    const int a = keys.inputs[static_cast<std::size_t>(modifier)];
    const int b = plain >= 0 ? keys.inputs[static_cast<std::size_t>(plain)] : keys.action_of(own) < 0 ? own : kInputNone;
    if (a == kInputNone || b == kInputNone) return tr("NONE");
    // The modifier on its own key is named short ("CTRL", not "CTRL GAUCHE"), for room.
    const PadAction& m = kKeyActions[static_cast<std::size_t>(modifier)];
    const std::string first = a == crusader::key_input(m.scancode, m.extended) ? tr(m.label) : input_label(a);
    return first + " + " + input_label(b);
}

// @orig none: port-only keyboard screen
void KeyboardScreen::draw(Surface8& screen) const {
    screen.clear(0);
    outline(screen, kPanelX0, kPanelY0, kPanelX1, kPanelY1, kFrameColour);
    outline(screen, kPanelX0 + 2, kPanelY0 + 2, kPanelX1 - 2, kPanelY1 - 2, kFrameColour);
    const std::string title = tr("KEYBOARD AND MOUSE");
    const int title_width = TextWriter(*fonts_, kFont).measure(title).width;
    print_tinted(screen, *fonts_, kFont, (screen.width - title_width) / 2, kTitleY, title, kGreen);

    for (int row = 0; row < kRows; ++row) {
        const Rect r = row_rect(row);
        const bool focused = row == *focus_;
        outline(screen, r.x0, r.y0, r.x1, r.y1, focused ? kGreen : kDimGreen);
        const int y = r.y0 + kTextDrop;
        const int tint = focused ? kGreen : kDimGreen;
        if (row >= kActionRows) {
            print_tinted(screen, *fonts_, kFont, kLabelX, y, row == kDefaultRow ? tr("DEFAULTS") : tr("BACK"), tint);
            continue;
        }
        print_tinted(screen, *fonts_, kFont, kLabelX, y, tr(kKeyActions[static_cast<std::size_t>(row)].label), tint);
        if (waiting_ && focused) {
            print_tinted(screen, *fonts_, kFont, kValueX0 + 8, y, tr("PRESS A KEY..."), kGreen);
        } else {
            TextWriter(*fonts_, kFont).print(screen, kValueX0 + 8, y, value_of(row));
        }
    }

    // A one-line help under the rows, in the dim green of the labels.
    const std::string hint = waiting_ ? tr("PRESS A KEY OR A MOUSE BUTTON   ESC: CANCEL")
                                      : tr("CLICK: ASSIGN A KEY   DEL: CLEAR");
    const int width = TextWriter(*fonts_, kHintFont).measure(hint).width;
    print_tinted(screen, *fonts_, kHintFont, (screen.width - width) / 2, kHintY, hint, kDimGreen);
}

// @orig none: port-only keyboard screen
void KeyboardScreen::activate(int row) {
    if (row < kActionRows) {
        waiting_ = true;
        wait_start_ = now_;
    } else if (row == kDefaultRow) {
        config_->keys = KeySettings{};
    } else {
        closed_ = true;
    }
}

// @orig none: port-only keyboard screen
void KeyboardScreen::key_input(int input) {
    if (!waiting_ || !(is_key_input(input) || is_mouse_input(input))) return;
    waiting_ = false;
    config_->keys.assign(*focus_, input);
}

void KeyboardScreen::update(std::uint32_t ticks) {
    now_ = ticks;
    if (waiting_ && now_ - wait_start_ >= kWaitTicks) waiting_ = false;
}

// @orig none: port-only keyboard screen
void KeyboardScreen::key(std::uint16_t code) {
    if (closed_) return;
    if (waiting_) {  // only Escape: the keys come through key_input()
        if (code == gump_key::kEscape) waiting_ = false;
        return;
    }
    int& focus = *focus_;
    switch (code) {
    case gump_key::kEscape: closed_ = true; break;
    case gump_key::kEnter: activate(focus); break;
    case kDelete:
        if (focus < kActionRows) config_->keys.unbind(focus);
        break;
    case gump_key::kUp:
    case '8': focus = std::max(focus - 1, 0); break;
    case gump_key::kDown:
    case '2': focus = std::min(focus + 1, kRows - 1); break;
    default: break;
    }
}

// @orig none: port-only keyboard screen
void KeyboardScreen::mouse_down(int x, int y) {
    if (closed_) return;
    waiting_ = false;  // the platform layer binds the clicks made while waiting
    for (int row = 0; row < kRows; ++row) {
        if (!row_rect(row).contains(x, y)) continue;
        *focus_ = row;
        if (row >= kActionRows || value_rect(row).contains(x, y)) activate(row);
        return;
    }
}

}  // namespace crusader
