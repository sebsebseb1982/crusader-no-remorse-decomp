#include "engine/ui/shape_dialog.hpp"

#include "core/language.hpp"
#include "engine/ui/gump_keys.hpp"

#include <algorithm>

namespace crusader {

namespace {

constexpr std::uint16_t kYesShape = 0x13, kNoShape = 0x14, kOkShape = 0x50;
constexpr int kOkX = 91, kButtonY = 47;

// The caption: the shapes' background, and the face and the rounded edges of
// their letters (GAMEPAL.PAL); font 14 has its face in 13. The first line of
// two is at y 8, one line at 18, as in the French and the US shapes.
constexpr std::uint8_t kDialogBlack = 31, kLetterFace = 68, kLetterEdge = 69, kFontFace = 13, kFontEdge = 253;
constexpr int kCaptionY = 8, kCaptionStep = 15, kSingleCaptionY = 18, kFrameWidth = 3;

struct YesNo {
    int yes_x, no_x;
};

// World_on_key gives the places: in the French executable the quit question
// has its own (13E8:159A), the quick load and save ones share theirs
// (13E8:1ACD, 1BAB); the US one uses the same for the three. The German one
// keeps the French quit question and moves the two others for its shapes.
// @orig 13E8:159A 13E8:1ACD 13E8:1BAB
YesNo yes_no_places(std::uint16_t shape) {
    if (us_version()) return {55, 135};
    if (shape == ShapeDialog::kQuitQuestion) return {57, 125};
    if (german_version()) return {52, 116};
    return {49, 121};
}

const ShapeFrame* first_frame(ShapeCache& gumps, std::uint16_t shape, std::size_t frame = 0) {
    const Shape* s = gumps.get(shape);
    return s && frame < s->frames().size() ? &s->frames()[frame] : nullptr;
}

}  // namespace

// @orig 1378:0000
ShapeButton::ShapeButton(ShapeCache& g, std::uint16_t s, int i, int x, int y) : gumps(&g), shape(s), id(i) {
    const ShapeFrame* f = first_frame(g, s);
    const int w = f ? f->width : 1;
    const int h = f ? f->height : 1;
    rect = {x, y, x + w - 1, y + h - 1};
}

bool ShapeButton::contains(int x, int y) const {
    if (!rect.contains(x, y)) return false;
    const ShapeFrame* f = first_frame(*gumps, shape, selected ? 1 : 0);
    return f && f->pixel(x - rect.x0, y - rect.y0) >= 0;
}

void ShapeButton::draw(Surface8& screen) const {
    if (const ShapeFrame* f = first_frame(*gumps, shape, selected ? 1 : 0)) f->draw(screen, rect.x0, rect.y0);
}

// @orig 1310:001D
void ShapeButtons::mouse_down(int x, int y) {
    if (captured_ >= 0) return;
    for (std::size_t i = 0; i < buttons.size(); ++i) {
        if (buttons[i].contains(x, y)) {
            captured_ = static_cast<int>(i);
            buttons[i].selected = true;
            return;
        }
    }
}

void ShapeButtons::mouse_move(int x, int y) {
    if (captured_ < 0) return;
    ShapeButton& b = buttons[captured_];
    b.selected = b.contains(x, y);
}

// @orig 1310:001D
int ShapeButtons::mouse_up(int x, int y) {
    // 1310:001D: the capture ends; the button is not deselected.
    if (captured_ < 0) return -1;
    const ShapeButton& b = buttons[captured_];
    captured_ = -1;
    return b.contains(x, y) ? b.id : -1;
}

void ShapeButtons::draw(Surface8& screen) const {
    for (const ShapeButton& b : buttons) b.draw(screen);
}

// @orig 13F8:0000 13F8:0383
ShapeDialog::ShapeDialog(ShapeCache& gumps, std::uint16_t shape, bool question)
    : gumps_(&gumps), shape_(shape), question_(question) {
    const ShapeFrame* f = first_frame(gumps, shape);
    const int w = f ? f->width : 1;
    const int h = f ? f->height : 1;
    const int x = (640 - w) >> 1;
    const int y = (479 - h) >> 1;
    rect_ = {x, y, x + w - 1, y + h - 1};
    if (question) {
        const YesNo p = yes_no_places(shape);
        buttons_.buttons.emplace_back(gumps, kYesShape, 1, x + p.yes_x, y + kButtonY);
        buttons_.buttons.emplace_back(gumps, kNoShape, 0, x + p.no_x, y + kButtonY);
    } else {
        buttons_.buttons.emplace_back(gumps, kOkShape, 1, x + kOkX, y + kButtonY);
    }
}

ShapeDialog ShapeDialog::question(ShapeCache& gumps, std::uint16_t shape) { return {gumps, shape, true}; }

ShapeDialog ShapeDialog::notice(ShapeCache& gumps, std::uint16_t shape) { return {gumps, shape, false}; }

void ShapeDialog::draw(Surface8& screen) const {
    if (const ShapeFrame* f = first_frame(*gumps_, shape_)) f->draw(screen, rect_.x0, rect_.y0);
    if (!caption_.empty()) draw_caption(screen);
    buttons_.draw(screen);
}

// @orig none: the port's text in a question
void ShapeDialog::set_caption(const FontSet& fonts, const std::string& text) {
    fonts_ = &fonts;
    caption_.clear();
    const TextWriter writer(fonts, kCaptionFont);
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t end = std::min(text.find(' ', at), text.size());
        const std::string word = text.substr(at, end - at);
        at = end + 1;
        if (word.empty()) continue;
        if (!caption_.empty() && writer.measure(caption_.back() + ' ' + word).width <= kCaptionWidth) {
            caption_.back() += ' ' + word;
        } else {
            caption_.push_back(word);
        }
    }
}

// @orig none: the port's text in a question
void ShapeDialog::draw_caption(Surface8& screen) const {
    const auto plot = [&](int x, int y, std::uint8_t colour) {
        if (x >= 0 && y >= 0 && x < screen.width && y < screen.height) screen.row(y)[x] = colour;
    };
    for (int y = rect_.y0 + kFrameWidth; y < rect_.y0 + kButtonY; ++y) {
        for (int x = rect_.x0 + kFrameWidth; x <= rect_.x1 - kFrameWidth; ++x) plot(x, y, kDialogBlack);
    }
    const TextWriter writer(*fonts_, kCaptionFont);
    int y = rect_.y0 + (caption_.size() == 1 ? kSingleCaptionY : kCaptionY);
    for (const std::string& line : caption_) {
        int x = rect_.x0 + (rect_.x1 - rect_.x0 + 1 - writer.measure(line).width) / 2;
        for (const char c : line) {
            const auto code = static_cast<unsigned char>(c);
            if (const ShapeFrame* g = fonts_->glyph(kCaptionFont, code)) {
                // From the top of a line of capitals to that of this glyph.
                const int top = y + writer.baseline() - g->yoff;
                for (int gy = 0; gy < g->height; ++gy) {
                    for (int gx = 0; gx < g->width; ++gx) {
                        const int colour = g->pixel(gx, gy);
                        if (colour == kFontFace) plot(x + gx, top + gy, kLetterFace);
                        else if (colour == kFontEdge) plot(x + gx, top + gy, kLetterEdge);
                    }
                }
            }
            x += writer.char_width(code);
        }
        y += kCaptionStep;
    }
}

// @orig 13F8:0299 13F8:0575
void ShapeDialog::key(std::uint16_t code) {
    if (closed_) return;
    if (question_) {
        switch (code) {
        case 'y': case 'Y': case 'j': case 'J': case 'o': case 'O':
            close(1);
            break;
        case 'n': case 'N': case 's': case 'S': case gump_key::kEscape:
            close(0);
            break;
        default:
            break;  // not given to the dialog
        }
    } else if (code == gump_key::kEnter || code == gump_key::kEscape) {
        close(0);
    }
}

void ShapeDialog::mouse_up(int x, int y) {
    if (closed_) return;
    const int id = buttons_.mouse_up(x, y);
    if (id >= 0) close(id);
}

void ShapeDialog::close(int result) {
    closed_ = true;
    result_ = result;
}

}  // namespace crusader
