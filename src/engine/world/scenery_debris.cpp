#include "engine/world/scenery_debris.hpp"

#include "core/dtable.hpp"
#include "engine/world/damage_marks.hpp"
#include "engine/world/projectile.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <initializer_list>

namespace crusader {

using debris::footprint;
using debris::Footprint;
using debris::mix;
using Bit = SceneryDebris::Bit;
using Recipe = SceneryDebris::Recipe;

namespace {

constexpr int kMaxCatchUp = 240;  // ticks moved at most in one advance
constexpr int kHitTicks = 4;      // a hit that long before the break tells its way
constexpr std::uint32_t kWatchTicks = 90;  // a hit item its usecode may break that long after
constexpr double kPi = 3.14159265358979;
constexpr std::size_t kMaxLights = 10;  // burning pieces lighting what is round them

// Whether a piece of `bit` catches fire in a blast, and how likely.
// @orig none: port-only scenery debris
double fire_chance(Bit bit) {
    switch (bit) {
        case Bit::Fragment: return 0.65;
        case Bit::Splinter:
        case Bit::Paper:
        case Bit::Stuffing:
        case Bit::Leaf: return 0.6;
        case Bit::Wire:
        case Bit::Circuit: return 0.3;
        default: return 0;
    }
}

// How each kind flies, bounces and slides.
// @orig none: port-only scenery debris
const debris::Material& material(Bit bit) {
    using M = debris::Material;
    // gravity, drag, bounce, slide_brake, slide_drag, flutter, lightness
    static const M kFragment{};
    static const M kRolls{0.34, 0.992, 0.45, 0.07, 0.93, 0, 1.2};      // cans, bottles
    static const M kCasing{0.34, 0.99, 0.40, 0.14, 0.86, 0, 0.9};      // casings, shells
    static const M kSmall{0.34, 0.99, 0.30, 0.14, 0.86, 0, 1.25};      // circuit boards, chips, keys, bolts
    static const M kWire{0.30, 0.98, 0.12, 0.20, 0.80, 0.04, 1.3};
    static const M kPlate{0.34, 0.99, 0.25, 0.12, 0.90, 0, 1.0};
    static const M kFloats{0.07, 0.93, 0.02, 0.22, 0.70, 0.30, 1.7};   // papers, leaves, stuffing
    static const M kWood{0.34, 0.99, 0.30, 0.16, 0.82, 0, 1.0};
    static const M kHeavy{0.36, 0.99, 0.12, 0.30, 0.65, 0, 0.75};      // soil, stone, shards of pot
    static const M kGlass{0.34, 0.992, 0.32, 0.16, 0.88, 0, 1.2};
    switch (bit) {
        case Bit::Can:
        case Bit::Bottle: return kRolls;
        case Bit::Casing:
        case Bit::Shell: return kCasing;
        case Bit::Circuit:
        case Bit::Chip:
        case Bit::Key:
        case Bit::Bolt: return kSmall;
        case Bit::Wire: return kWire;
        case Bit::Plate: return kPlate;
        case Bit::Paper:
        case Bit::Leaf:
        case Bit::Stuffing: return kFloats;
        case Bit::Splinter: return kWood;
        case Bit::Soil:
        case Bit::Pot:
        case Bit::Stone:
        case Bit::Porcelain: return kHeavy;
        case Bit::Glass: return kGlass;
        default: return kFragment;
    }
}

// The colours of the little sprites, by letter.
struct Ink {
    char key;
    std::uint8_t r, g, b;
};
constexpr Ink kInks[] = {
    {'l', 205, 205, 215}, {'m', 150, 150, 160}, {'d', 90, 90, 100},   {'k', 30, 30, 35},    {'R', 195, 35, 35},
    {'r', 120, 20, 20},   {'B', 45, 75, 185},   {'b', 25, 40, 110},   {'W', 238, 238, 238}, {'w', 200, 200, 195},
    {'G', 75, 165, 80},   {'g', 30, 105, 45},   {'h', 15, 60, 25},    {'y', 215, 180, 50},  {'o', 190, 100, 55},
    {'n', 130, 60, 35},   {'T', 195, 145, 85},  {'t', 145, 95, 50},   {'u', 90, 58, 30},    {'S', 100, 72, 44},
    {'s', 60, 42, 25},    {'p', 240, 238, 228}, {'q', 160, 160, 172}, {'Y', 232, 222, 160}, {'c', 175, 220, 235},
    {'C', 242, 250, 255}, {'e', 100, 150, 172}, {'f', 232, 226, 200}, {'F', 180, 175, 160}, {'i', 188, 178, 158},
    {'j', 140, 132, 115}, {'v', 100, 94, 82},   {'K', 208, 198, 168}, {'Z', 150, 140, 115}, {'a', 150, 90, 30},
    {'A', 205, 145, 65},  {'x', 222, 202, 45},  {'H', 235, 200, 95},  {'N', 190, 148, 58},  {'E', 120, 90, 35},
    {'P', 175, 32, 26},   {'Q', 95, 22, 16},
};

struct Drawing {
    Bit bit;
    std::initializer_list<const char*> rows;
};
// The little sprites, a few of each kind. '.' is transparent.
const Drawing kDrawings[] = {
    {Bit::Can, {"lll", "RRR", "WWW", "RRR", "ddd"}},
    {Bit::Can, {"lll", "BBB", "WWW", "BBB", "ddd"}},
    {Bit::Can, {"lRWRd", "mrWrd"}},
    {Bit::Can, {"lBWBd", "mbWbd"}},
    {Bit::Can, {"RWR", "rdr"}},
    {Bit::Bottle, {"G.", "gG", "gG", "hg"}},
    {Bit::Bottle, {"A.", "aA", "aA", "ua"}},
    {Bit::Bottle, {"ggGG.", "hgggg"}},
    {Bit::Circuit, {"gGgygg", "yggGgg", "ggygyg", "hhhhhh"}},
    {Bit::Circuit, {"gyGg", "gGgy", "hhhh"}},
    {Bit::Circuit, {"Ggyk", "gkkg", "yggG"}},
    {Bit::Chip, {"m.m.", "kkkk", "m.m."}},
    {Bit::Chip, {"l.l", "kkk", "kkk", "l.l"}},
    {Bit::Chip, {"mkm", "kkk"}},
    {Bit::Wire, {"R....", ".R...", "..RR.", "....R"}},
    {Bit::Wire, {"B...", "B...", ".B..", "..BB"}},
    {Bit::Wire, {"x....", ".xx..", "...xx"}},
    {Bit::Wire, {"G...", ".GG.", "...G"}},
    {Bit::Key, {"KK", "ZZ"}},
    {Bit::Key, {"KKK", "ZZZ"}},
    {Bit::Key, {"dd", "kk"}},
    {Bit::Bolt, {"lm", "md"}},
    {Bit::Bolt, {"lmd"}},
    {Bit::Bolt, {"l.", "md"}},
    {Bit::Plate, {"lll.", "lmmd", ".mdd"}},
    {Bit::Plate, {"llmm", "mmdd"}},
    {Bit::Plate, {"l...", "lm..", ".mmd", "..dd"}},
    {Bit::Paper, {"pppp", "pqpp", "pppq"}},
    {Bit::Paper, {"ppppp", "pqqqp", "ppppp"}},
    {Bit::Paper, {"YYY", "YqY", "YYY"}},
    {Bit::Paper, {".pp", "pqp", "pp."}},
    {Bit::Splinter, {"Tt...", "utTt.", "...ut"}},
    {Bit::Splinter, {"T.", "tT", "ut", ".u"}},
    {Bit::Splinter, {"TTtt", "uutt"}},
    {Bit::Splinter, {"Ttttu"}},
    {Bit::Leaf, {".G", "GG", "g."}},
    {Bit::Leaf, {"GGg", ".gh"}},
    {Bit::Leaf, {".Gg", "Ggh"}},
    {Bit::Soil, {"SS", "sS"}},
    {Bit::Soil, {"SSs"}},
    {Bit::Soil, {".S.", "SSs"}},
    {Bit::Pot, {"oon", "nn."}},
    {Bit::Pot, {"oo", "on"}},
    {Bit::Pot, {"ono"}},
    {Bit::Stuffing, {".f.", "ffF", ".F."}},
    {Bit::Stuffing, {"ff", "fF"}},
    {Bit::Stuffing, {"Wf.", ".fF"}},
    {Bit::Glass, {"Cc", "ce"}},
    {Bit::Glass, {"C..", "cc.", ".ce"}},
    {Bit::Glass, {"cC"}},
    {Bit::Glass, {".C", "ce", "e."}},
    {Bit::Porcelain, {"WWw", "ww."}},
    {Bit::Porcelain, {"Ww", "wq"}},
    {Bit::Porcelain, {"W.", "Ww"}},
    {Bit::Stone, {"iij", "jjv"}},
    {Bit::Stone, {".i.", "ijj", "jvv"}},
    {Bit::Stone, {"ij", "jv"}},
    {Bit::Casing, {"HN"}},
    {Bit::Casing, {"H.", ".N"}},
    {Bit::Casing, {"H", "E"}},
    {Bit::Shell, {"QPN"}},
    {Bit::Shell, {"Q..", ".P.", "..N"}},
    {Bit::Shell, {"Q", "P", "N"}},
};

// The catalogue, from the shapes of every mission (STATIC/DAMAGE.FLX and
// their sprites).
// @orig none: port-only scenery debris
constexpr Recipe recipe(float fragments, std::initializer_list<SceneryDebris::Content> contents) {
    Recipe r{fragments, {}};
    std::size_t k = 0;
    for (const auto& c : contents)
        if (k < r.contents.size()) r.contents[k++] = c;
    return r;
}

const Recipe kPlain = recipe(1, {});
// Drinks machines (PEPSIEW, PEPSINS): cans behind a glass front.
const Recipe kVending = recipe(1, {{Bit::Can, 16}, {Bit::Glass, 6}, {Bit::Plate, 3}, {Bit::Circuit, 1}});
// Drinks fridges with a glass door.
const Recipe kFridge = recipe(1, {{Bit::Bottle, 8}, {Bit::Can, 6}, {Bit::Glass, 10}, {Bit::Plate, 2}});
// Wooden crates: splinters, and the electronics they held.
const Recipe kCrate = recipe(1.2f, {{Bit::Splinter, 16}, {Bit::Circuit, 3}, {Bit::Chip, 3}, {Bit::Wire, 3}});
const Recipe kSplinters = recipe(1, {{Bit::Splinter, 10}});
const Recipe kBoxes = recipe(1, {{Bit::Splinter, 4}, {Bit::Paper, 2}});
// Computers, cabinets, servers, generators, machines.
const Recipe kComputer = recipe(1, {{Bit::Circuit, 6}, {Bit::Chip, 6}, {Bit::Wire, 5}, {Bit::Bolt, 3}});
// Consoles and keyboards.
const Recipe kConsole = recipe(1, {{Bit::Key, 8}, {Bit::Circuit, 4}, {Bit::Chip, 4}, {Bit::Wire, 4}});
// Monitors, televisions, screens.
const Recipe kScreen = recipe(1, {{Bit::Glass, 10}, {Bit::Circuit, 3}, {Bit::Chip, 3}, {Bit::Wire, 3}});
// Wall panels, dials and indicators.
const Recipe kPanel = recipe(1, {{Bit::Wire, 4}, {Bit::Chip, 3}, {Bit::Glass, 3}, {Bit::Bolt, 2}});
const Recipe kGenerator = recipe(1, {{Bit::Wire, 8}, {Bit::Bolt, 4}, {Bit::Plate, 4}, {Bit::Circuit, 2}});
// Desks: the papers on them.
const Recipe kDesk = recipe(1, {{Bit::Paper, 12}, {Bit::Plate, 3}, {Bit::Bolt, 2}});
const Recipe kBoard = recipe(1, {{Bit::Paper, 10}, {Bit::Plate, 2}});
const Recipe kPapers = recipe(1, {{Bit::Paper, 12}});
const Recipe kPicture = recipe(1, {{Bit::Paper, 8}, {Bit::Splinter, 3}, {Bit::Glass, 4}});
const Recipe kPlant = recipe(0.6f, {{Bit::Leaf, 12}, {Bit::Soil, 10}, {Bit::Pot, 6}});
// Seats, couches, beds.
const Recipe kSeat = recipe(1, {{Bit::Stuffing, 12}, {Bit::Plate, 2}});
const Recipe kToilet = recipe(0.6f, {{Bit::Porcelain, 12}});
const Recipe kStone = recipe(1, {{Bit::Stone, 12}});
const Recipe kGlassware = recipe(0.6f, {{Bit::Glass, 12}});
const Recipe kLamp = recipe(1, {{Bit::Glass, 6}, {Bit::Wire, 2}, {Bit::Bolt, 1}});
const Recipe kTrash = recipe(1, {{Bit::Paper, 8}, {Bit::Can, 5}, {Bit::Plate, 2}});
const Recipe kFan = recipe(1, {{Bit::Plate, 8}, {Bit::Bolt, 4}, {Bit::Wire, 2}});
const Recipe kVent = recipe(1, {{Bit::Plate, 6}, {Bit::Bolt, 3}});
const Recipe kMetal = recipe(1, {{Bit::Bolt, 4}, {Bit::Plate, 3}});
const Recipe kCage = recipe(1, {{Bit::Bolt, 4}, {Bit::Plate, 2}, {Bit::Circuit, 2}, {Bit::Wire, 2}});
const Recipe kBarrel = recipe(1, {{Bit::Plate, 4}, {Bit::Bolt, 2}});
// Luggage (LUGGAGE, DAMNLUGG): clothes, papers, its frame, a gadget.
const Recipe kLuggage = recipe(1, {{Bit::Stuffing, 10}, {Bit::Paper, 6}, {Bit::Plate, 3}, {Bit::Circuit, 2}});
// Metal crates (MCRATE): plates, bolts, and the electronics they held.
const Recipe kMetalCrate = recipe(1.2f, {{Bit::Plate, 8}, {Bit::Bolt, 5}, {Bit::Circuit, 4}, {Bit::Wire, 4}});
// Robots that blow up or die.
const Recipe kRobot = recipe(0.6f, {{Bit::Bolt, 6}, {Bit::Plate, 5}, {Bit::Wire, 4}, {Bit::Circuit, 3}});

struct Entry {
    std::uint16_t shape;
    const Recipe* recipe;
};
const Entry kCatalogue[] = {
    {0x094, &kVending}, {0x09A, &kVending},
    {0x40A, &kFridge},  {0x40B, &kFridge},
    {0x1FD, &kCrate},   {0x1FE, &kCrate},   {0x568, &kSplinters}, {0x569, &kSplinters},
    {0x1E4, &kBoxes},   {0x1E3, &kBarrel},  {0x22B, &kBarrel},
    {0x3BF, &kComputer}, {0x3C0, &kComputer}, {0x3C2, &kComputer}, {0x3C3, &kComputer}, {0x131, &kComputer},
    {0x13A, &kComputer}, {0x182, &kComputer}, {0x3D4, &kComputer}, {0x533, &kComputer}, {0x25D, &kComputer},
    {0x25E, &kComputer}, {0x454, &kComputer}, {0x455, &kComputer}, {0x409, &kComputer}, {0x2A5, &kComputer},
    {0x2A7, &kComputer}, {0x2A9, &kComputer}, {0x0C8, &kComputer}, {0x0FF, &kComputer}, {0x073, &kComputer},
    {0x25B, &kComputer}, {0x25C, &kComputer}, {0x299, &kComputer},
    {0x257, &kConsole}, {0x258, &kConsole}, {0x1B0, &kConsole}, {0x1B1, &kConsole}, {0x1B2, &kConsole},
    {0x1B3, &kConsole}, {0x37B, &kConsole}, {0x37C, &kConsole}, {0x380, &kConsole}, {0x381, &kConsole},
    {0x26A, &kConsole}, {0x26B, &kConsole}, {0x19D, &kConsole}, {0x19E, &kConsole}, {0x0E8, &kConsole},
    {0x185, &kConsole}, {0x3D9, &kConsole}, {0x446, &kConsole}, {0x583, &kConsole}, {0x3E6, &kConsole},
    {0x3E4, &kScreen},  {0x3E5, &kScreen},  {0x370, &kScreen},  {0x2ED, &kScreen},  {0x2EE, &kScreen},
    {0x3DE, &kScreen},  {0x3DF, &kScreen},  {0x3E0, &kScreen},  {0x130, &kScreen},  {0x1A3, &kScreen},
    {0x19B, &kPanel},   {0x19C, &kPanel},   {0x34C, &kPanel},   {0x39D, &kPanel},   {0x19F, &kPanel},
    {0x1A0, &kPanel},   {0x1A9, &kPanel},   {0x1AA, &kPanel},   {0x379, &kPanel},   {0x37E, &kPanel},
    {0x261, &kPanel},
    {0x3C1, &kGenerator},
    {0x1D4, &kDesk},    {0x1DC, &kDesk},    {0x20E, &kDesk},    {0x20F, &kDesk},
    {0x02D, &kSplinters}, {0x345, &kSplinters}, {0x34A, &kSplinters}, {0x06D, &kSplinters}, {0x2EB, &kSplinters},
    {0x2DC, &kSplinters}, {0x402, &kSplinters}, {0x404, &kSplinters}, {0x3F9, &kSplinters}, {0x3FA, &kSplinters},
    {0x2CE, &kSplinters}, {0x2CF, &kSplinters}, {0x2D0, &kSplinters}, {0x2D1, &kSplinters},
    {0x3DB, &kBoard},   {0x3DC, &kBoard},   {0x3E2, &kBoard},   {0x3E3, &kBoard},
    {0x47E, &kPapers},  {0x47F, &kPapers},  {0x480, &kPapers},
    {0x2A6, &kPicture}, {0x2A8, &kPicture},
    {0x32B, &kPlant},   {0x372, &kPlant},
    {0x2FE, &kSeat},    {0x2FF, &kSeat},    {0x22E, &kSeat},    {0x22F, &kSeat},    {0x29D, &kSeat},
    {0x2E9, &kSeat},    {0x272, &kSeat},    {0x273, &kSeat},
    {0x1AD, &kToilet},
    {0x295, &kStone},   {0x2AC, &kStone},
    {0x275, &kGlassware}, {0x29A, &kGlassware}, {0x270, &kGlassware}, {0x3B8, &kGlassware}, {0x2E4, &kGlassware},
    {0x21C, &kGlassware},
    {0x405, &kLamp},    {0x406, &kLamp},    {0x414, &kLamp},    {0x2A0, &kLamp},    {0x407, &kLamp},
    {0x1DA, &kLamp},
    {0x313, &kTrash},
    {0x05E, &kFan},     {0x0BD, &kFan},     {0x1FF, &kFan},     {0x200, &kFan},
    {0x3E7, &kVent},    {0x3E8, &kVent},
    {0x0F6, &kMetal},   {0x0F7, &kMetal},   {0x0FB, &kMetal},   {0x0FC, &kMetal},   {0x0FD, &kMetal},
    {0x0FE, &kMetal},   {0x160, &kMetal},   {0x161, &kMetal},   {0x162, &kMetal},   {0x163, &kMetal},
    {0x164, &kMetal},   {0x166, &kMetal},   {0x169, &kMetal},   {0x16A, &kMetal},   {0x16B, &kMetal},
    {0x039, &kMetal},   {0x03A, &kMetal},   {0x1EF, &kMetal},   {0x1F0, &kMetal},   {0x1F1, &kMetal},
    {0x1F8, &kMetal},   {0x1F9, &kMetal},   {0x1FA, &kMetal},   {0x211, &kMetal},   {0x20C, &kMetal},
    {0x15C, &kMetal},   {0x197, &kMetal},   {0x520, &kMetal},   {0x521, &kMetal},   {0x522, &kMetal},
    {0x089, &kMetal},   {0x265, &kMetal},   {0x176, &kMetal},   {0x431, &kMetal},   {0x4F3, &kMetal},
    {0x551, &kMetal},   {0x4EB, &kMetal},   {0x519, &kMetal},   {0x1BB, &kMetal},   {0x141, &kMetal},
    {0x183, &kMetal},   {0x1C0, &kMetal},   {0x203, &kMetal},   {0x204, &kMetal},   {0x205, &kMetal},
    {0x206, &kMetal},   {0x207, &kMetal},   {0x208, &kMetal},   {0x209, &kMetal},   {0x2B8, &kMetal},
    {0x2B9, &kMetal},   {0x57B, &kMetal},   {0x57D, &kMetal},
    {0x4F6, &kCage},    {0x55C, &kCage},
    {0x08F, &kLuggage}, {0x59F, &kLuggage}, {0x509, &kLuggage}, {0x4ED, &kLuggage},
    {0x432, &kMetalCrate},
    // Weapons and mines that blow up, and what is not scenery: nothing.
    {0x000, nullptr},   {0x100, nullptr},   {0x343, nullptr},   {0x29E, nullptr},   {0x3A5, nullptr},
    {0x38E, nullptr},   {0x229, nullptr},   {0x29C, nullptr},   {0x347, nullptr},   {0x279, nullptr},
    {0x579, nullptr},
};

}  // namespace

// @orig none: port-only scenery debris
const Recipe* SceneryDebris::recipe_of(std::uint16_t shape) {
    for (const Entry& e : kCatalogue)
        if (e.shape == shape) return e.recipe;
    return &kPlain;
}

namespace {
// In the catalogue, as scenery (not only plain).
// @orig none: port-only scenery debris
bool catalogued(std::uint16_t shape) {
    return std::any_of(std::begin(kCatalogue), std::end(kCatalogue),
                       [&](const Entry& e) { return e.shape == shape && e.recipe; });
}
}  // namespace

// @orig none: port-only scenery debris
double SceneryDebris::unit() {
    next_seed_ = mix(next_seed_);
    return (next_seed_ & 0xFFFF) / 65535.0;
}

// The nearest colour of the palette to each ink, but for the entries that
// cycle (1..14) and the transparent one.
// @orig none: port-only scenery debris
void SceneryDebris::set_palette(const Palette& palette) {
    art_.clear();
    cut_.clear();
    pieces_.clear();
    cut_small_.clear();
    charred_.clear();
    flat_.clear();
    for (auto& b : bits_) b.clear();
    // A break's edge, darkened and dusty; the row in from it; burnt; the
    // flames, white at their heart, then yellow, orange, red, a see-through
    // dark red and a wisp of smoke at their tips (as the barrels' fires).
    edge_ = shade_table(palette, 45);
    inner_ = shade_table(palette, 72);
    scorched_ = tint_table(palette, {60, 40, 24}, 45);
    burnt_ = tint_table(palette, {24, 20, 18}, 78);
    flame_[0] = tint_table(palette, {255, 248, 204}, 100);
    flame_[1] = tint_table(palette, {255, 214, 84}, 100);
    flame_[2] = tint_table(palette, {250, 150, 40}, 100);
    flame_[3] = tint_table(palette, {228, 94, 22}, 92);
    flame_[4] = tint_table(palette, {176, 42, 10}, 75);
    flame_[5] = tint_table(palette, {110, 24, 6}, 50);
    flame_[6] = tint_table(palette, {36, 28, 24}, 28);
    palette_ready_ = true;
    const auto nearest = [&](const Ink& ink) {
        int best = 15;
        long best_d = -1;
        for (int i = 15; i < 255; ++i) {
            const Rgb& c = palette.colors[static_cast<std::size_t>(i)];
            const long dr = c.r - ink.r, dg = c.g - ink.g, db = c.b - ink.b;
            const long d = 3 * dr * dr + 4 * dg * dg + 2 * db * db;
            if (best_d < 0 || d < best_d) {
                best_d = d;
                best = i;
            }
        }
        return best;
    };
    int index[128];
    std::fill(std::begin(index), std::end(index), -1);
    for (const Ink& ink : kInks) index[static_cast<unsigned char>(ink.key)] = nearest(ink);
    for (const Drawing& d : kDrawings) {
        const int h = static_cast<int>(d.rows.size());
        int w = 0;
        for (const char* row : d.rows) w = std::max(w, static_cast<int>(std::char_traits<char>::length(row)));
        std::vector<int> grid(static_cast<std::size_t>(w) * h, -1);
        int y = 0;
        for (const char* row : d.rows) {
            for (int x = 0; row[x]; ++x) {
                const auto c = static_cast<unsigned char>(row[x]);
                grid[static_cast<std::size_t>(y) * w + x] = c < 128 ? index[c] : -1;
            }
            ++y;
        }
        debris::Art& a = art_.emplace_back();
        a.shape = 0xFFFF;
        a.source_frame = static_cast<std::uint16_t>(d.bit);
        debris::make_frame(a, w, h, grid, w / 2, h - 1);
        bits_[static_cast<std::size_t>(d.bit)].push_back(&a);
    }
}

// @orig none: port-only scenery debris
void SceneryDebris::clear() {
    pieces_.clear();
    hits_.clear();
    watches_.clear();
    broken_.clear();
    tick_ = 0;
    last_blast_tick_ = 0xFFFFFFFFu;
}

// @orig none: port-only scenery debris
void SceneryDebris::new_map(const World& world) {
    if (world.current_map() == map_) return;
    clear();
    map_ = world.current_map();
}

// @orig none: port-only scenery debris
std::size_t SceneryDebris::moving() const {
    return static_cast<std::size_t>(std::count_if(pieces_.begin(), pieces_.end(), [](const Piece& p) { return !p.resting; }));
}

// The pieces of a frame's sprite, cut once.
// @orig none: port-only scenery debris
const std::vector<const debris::Art*>& SceneryDebris::sprite_pieces(ShapeCache& shapes, std::uint16_t shape,
                                                                    std::uint16_t frame, bool small) {
    auto& cache = small ? cut_small_ : cut_;
    const std::uint32_t key = std::uint32_t{shape} << 16 | frame;
    if (const auto it = cache.find(key); it != cache.end()) return it->second;
    std::vector<const debris::Art*>& out = cache[key];
    const Shape* s = shapes.get(shape);
    if (!s || frame >= s->frames().size()) return out;
    const ShapeFrame& f = s->frames()[frame];
    int opaque = 0;
    for (int y = 0; y < f.height; ++y)
        for (int x = 0; x < f.width; ++x) opaque += f.pixel(x, y) >= 0;
    // Chunks big enough to tell what they were; for what only breaks (it
    // stays, broken), smaller bits of it.
    const int n = small ? std::clamp(opaque / 90, 6, 24) : std::clamp(opaque / kChunkPixels, kMinChunks, kMaxChunks);
    const std::size_t first = art_.size();
    debris::break_frame(f, shape, frame, mix(0x5CE4Eu + key + (small ? 1u : 0u)), n, edge_, inner_, small ? 10 : 24,
                        art_);
    for (std::size_t k = first; k < art_.size(); ++k) out.push_back(&art_[k]);
    return out;
}

// The copy of `art` burnt black, made once.
// @orig none: port-only scenery debris
const debris::Art* SceneryDebris::charred(const debris::Art* art) {
    if (const auto it = charred_.find(art); it != charred_.end()) return it->second;
    debris::Art& c = art_.emplace_back();
    debris::recolour(*art, scorched_, burnt_, mix(static_cast<std::uint32_t>(art_.size()) * 2654435761u), c);
    charred_[art] = &c;
    return &c;
}

// The copy of `art` lying flat, made once.
// @orig none: port-only scenery debris
const debris::Art* SceneryDebris::flat(const debris::Art* art) {
    if (const auto it = flat_.find(art); it != flat_.end()) return it->second;
    debris::Art& c = art_.emplace_back();
    debris::flatten(*art, c);
    flat_[art] = &c;
    return &c;
}

// @orig none: port-only scenery debris
void SceneryDebris::hit(const World& world, const ItemHit& h, std::uint32_t now) {
    new_map(world);
    const dtable::FireType* ft = dtable::fire_type(h.fire_type);
    const bool explosive = ft && ft->splash() > 0;
    const double reach = blast_reach(h.fire_type);
    const World::Point from{h.from_x, h.from_y, h.from_z};
    if (h.blast) blast(from, reach, now);
    const Item* item = world.get(h.item);
    if (!item || item->parent != 0 || item->off_map) return;
    // The way it went, for the item if it breaks.
    const Footprint f = footprint(world, *item);
    const double cx = item->x - f.w / 2.0, cy = item->y - f.d / 2.0;
    const double dx = h.blast ? cx - h.from_x : h.to_x - h.from_x, dy = h.blast ? cy - h.from_y : h.to_y - h.from_y;
    const double d = std::hypot(dx, dy);
    LastHit last;
    last.item = h.item;
    if (d > 1) {
        last.ux = dx / d;
        last.uy = dy / d;
    }
    last.strength = h.blast ? 1.2 + 0.9 * std::clamp(1.0 - d / (reach + 128), 0.0, 1.0) : explosive ? 2.0 : 1.0;
    last.fiery = h.blast || explosive;
    last.tick = now;
    std::erase_if(hits_, [&](const LastHit& l) { return l.item == h.item || now - l.tick > kHitTicks; });
    if (hits_.size() >= 64) hits_.erase(hits_.begin());
    hits_.push_back(last);
    // No DAMAGE.FLX record: its usecode breaks it, if anything (watch()).
    if (!is_npc_id(h.item) && !(item->flags & (kItemInvisible | kItemContained)) &&
        world.damage_record(item->shape).empty() && catalogued(item->shape)) {
        std::erase_if(watches_, [&](const Watch& w) { return w.id == h.item; });
        if (watches_.size() >= 64) watches_.erase(watches_.begin());
        watches_.push_back({h.item, *item, last});
    }
}

// @orig none: port-only scenery debris
void SceneryDebris::blast(const World::Point& at, double reach, std::uint32_t now) {
    // Once per blast, not per item it reaches.
    if (now == last_blast_tick_ && at.x == last_blast_.x && at.y == last_blast_.y && at.z == last_blast_.z) return;
    last_blast_ = at;
    last_blast_tick_ = now;
    blow(at, reach, now);
}

// The pieces within `reach` of a blast at `at` fly up and away from it.
// @orig none: port-only scenery debris
void SceneryDebris::blow(const World::Point& at, double reach, std::uint32_t now) {
    for (Piece& p : pieces_) {
        if (p.born == now) continue;  // thrown by its break already
        const double dx = p.x - at.x, dy = p.y - at.y, d = std::hypot(dx, dy);
        if (d >= reach || std::abs(p.z - at.z) > 64) continue;
        const double k = 1.0 - d / reach;
        double ux = 0, uy = 0;
        if (d > 1) {
            ux = dx / d;
            uy = dy / d;
        } else {
            const double a = unit() * 2 * kPi;
            ux = std::cos(a);
            uy = std::sin(a);
        }
        const double light = material(p.bit).lightness *
                             (p.bit == Bit::Fragment ? std::clamp(30.0 / std::max(8, p.art->pixels), 0.7, 1.5) : 1.0);
        const double speed = (1.5 + 7.0 * k) * (0.6 + 0.7 * unit()) * light;
        const double side = (unit() - 0.5) * 0.6;
        debris::launch(p, (ux - uy * side) * speed, (uy + ux * side) * speed,
                       (1.2 + (2.0 + 4.0 * k) * unit()) * std::min(light, 1.3));
        p.from_x1 = p.from_x0;  // out of its box by now
    }
}

// @orig none: port-only scenery debris
void SceneryDebris::shot_landed(const World::Point& at, int fire_type) {
    const dtable::FireType* ft = dtable::fire_type(fire_type);
    if (ft && ft->splash() > 0) return;  // its blast throws them
    for (Piece& p : pieces_) {
        const double dx = p.x - at.x, dy = p.y - at.y, d = std::hypot(dx, dy);
        if (d > 20 || std::abs(p.z - at.z) > 16) continue;
        double ux = 0, uy = 0;
        if (d > 0.5) {
            ux = dx / d;
            uy = dy / d;
        } else {
            const double a = unit() * 2 * kPi;
            ux = std::cos(a);
            uy = std::sin(a);
        }
        const double speed = (1.0 - d / 20) * (1.0 + 2.0 * unit()) * material(p.bit).lightness;
        debris::launch(p, ux * speed, uy * speed, 0.6 + 1.6 * unit());
    }
}

// @orig none: port-only scenery debris
void SceneryDebris::breaking(const World& world, ShapeCache& shapes, ObjId id, std::uint32_t now, bool blown_up) {
    new_map(world);
    const Item* item = world.get(id);
    if (!item || item->parent != 0 || item->off_map || (item->flags & (kItemInvisible | kItemContained))) return;
    burst(world, shapes, *item, id, now, blown_up, -1, nullptr);
}

// @orig none: port-only scenery debris
void SceneryDebris::watch(const World& world, ShapeCache& shapes, std::uint32_t now) {
    new_map(world);
    if (watches_.empty()) return;
    std::vector<std::pair<Watch, bool>> broke;  // and whether it stays
    std::erase_if(watches_, [&](const Watch& w) {
        if (now < w.hit.tick) return true;  // a load
        const Item* item = world.get(w.id);
        const bool gone = !item || item->parent != 0 || (item->flags & (kItemInvisible | kItemContained));
        if (!gone && item->shape == w.item.shape) return now - w.hit.tick > kWatchTicks;
        bool stays = !gone;
        // Gone, and another item where it stood: what it became.
        if (!stays)
            world.for_each([&](const Item& i) {
                stays = stays || (i.parent == 0 && i.id != w.id && i.shape != w.item.shape && i.x == w.item.x &&
                                  i.y == w.item.y && i.z == w.item.z);
            });
        broke.emplace_back(w, stays);
        return true;
    });
    for (const auto& [w, stays] : broke) burst(world, shapes, w.item, w.id, now, false, stays ? 1 : 0, &w.hit);
}

// @orig none: port-only scenery debris
void SceneryDebris::burst(const World& world, ShapeCache& shapes, const Item& snap, ObjId id, std::uint32_t now,
                          bool blown_up, int stays, const LastHit* given) {
    const Item* item = &snap;
    const bool robot = stays < 0 && is_npc_id(id);
    if (robot) {
        // Only the robots, once (a robot that dies, then blows up).
        if (takes_full_bullet_damage(item->shape)) return;
        std::erase_if(robots_, [&](const auto& r) { return now < r.second || now - r.second > 600; });
        if (std::any_of(robots_.begin(), robots_.end(), [&](const auto& r) { return r.first == id; })) return;
        robots_.emplace_back(id, now);
    }
    const Recipe* rec = robot ? &kRobot : recipe_of(item->shape);
    if (!rec || art_.empty() || !palette_ready_) return;
    // Once per break (damage_item, then its explosion).
    if (now != broken_tick_) {
        broken_.clear();
        broken_tick_ = now;
    }
    if (std::find(broken_.begin(), broken_.end(), id) != broken_.end()) return;
    broken_.push_back(id);

    // What becomes of it (DAMAGE.FLX, item_damage.hpp): blown up, gone or
    // only broken.
    // Broken by its usecode (watch()): it goes, or stays as another shape.
    const auto record = robot || stays >= 0 ? std::span<const std::uint8_t>{} : world.damage_record(item->shape);
    const bool explodes = !record.empty() && ((record[0] >> 1) & 3) != 0;
    const bool goes = stays == 0 || (stays < 0 && (record.empty() || (explodes && (record[0] & 0x20)) ||
                                                   (!(record[0] & 0xC0) && record[2] == 0 && record[3] == 0 &&
                                                    record[4] == 0)));
    const int size = explodes ? ((record[0] >> 1) & 3) : 0;

    const Footprint f = footprint(world, *item);
    const double bx = item->x, by = item->y, bz = item->z & 0xFF;
    const double cx = bx - f.w / 2.0, cy = by - f.d / 2.0;
    const bool flipped = item->flags & kItemFlipped;
    double ux = 0, uy = 0, strength = 0;
    bool fiery = blown_up || explodes;
    const auto take = [&](const LastHit& l) {
        ux = l.ux;
        uy = l.uy;
        strength = l.strength;
        fiery = fiery || l.fiery;
    };
    if (given) take(*given);
    else
        for (const LastHit& l : hits_)
            if (l.item == id && now - l.tick <= kHitTicks) take(l);
    const double burst = explodes ? 1.6 + 0.4 * size : 1.0;
    const std::uint32_t burst_id = ++bursts_;

    const auto launch_piece = [&](Piece& p) {
        double rx = p.x - cx, ry = p.y - cy;
        const double rl = std::hypot(rx, ry);
        if (rl > 1) {
            rx /= rl;
            ry /= rl;
        } else {
            const double a = unit() * 2 * kPi;
            rx = std::cos(a);
            ry = std::sin(a);
        }
        const debris::Material& m = material(p.bit);
        const double light =
            m.lightness * (p.bit == Bit::Fragment ? std::clamp(30.0 / std::max(8, p.art->pixels), 0.7, 1.4) : 1.0);
        const double out = (0.4 + 1.5 * unit()) * burst;
        const double along = strength * (0.3 + 2.6 * unit());
        const double side = (unit() - 0.5) * 0.8;
        const double vx = rx * out + (ux - uy * side) * along, vy = ry * out + (uy + ux * side) * along;
        debris::launch(p, vx * light, vy * light, (0.4 + 2.0 * unit()) * std::min(1.8, burst) * std::min(light, 1.3));
        p.spin = 2 + static_cast<int>(unit() * 6);
        p.from_x0 = static_cast<std::int32_t>(bx) - f.w;
        p.from_y0 = static_cast<std::int32_t>(by) - f.d;
        p.from_z0 = static_cast<std::int32_t>(bz);
        p.from_x1 = static_cast<std::int32_t>(bx);
        p.from_y1 = static_cast<std::int32_t>(by);
        p.from_z1 = static_cast<std::int32_t>(bz) + std::max(f.h, 8);
    };
    const auto add = [&](Bit bit, const debris::Art* art, double x, double y, double z, bool mirrored) {
        Piece& p = pieces_.emplace_back();
        p.bit = bit;
        p.art = art;
        p.source = item->shape;
        p.burst = burst_id;
        p.born = now;
        p.x = x;
        p.y = y;
        p.z = z;
        p.mirrored = mirrored;
        p.proxy.shape = item->shape;
        p.seed = mix(burst_id * 7919u + static_cast<std::uint32_t>(pieces_.size()));
        // A blast sets it alight, for a few seconds, then it smokes.
        if (fiery && unit() < fire_chance(bit)) {
            const bool chunk = bit == Bit::Fragment;
            p.burn_until = now + static_cast<std::uint32_t>(chunk ? 150 + 570 * unit() : 90 + 270 * unit());
            p.smoke_until = p.burn_until + static_cast<std::uint32_t>(120 + 180 * unit());
        }
        launch_piece(p);
    };

    // Pieces of its sprite, from where they show on it: on the front of its
    // box, seen along the view. What goes leaves all its chunks; what blows
    // up and stays (another shape, broken) half of them; what only breaks
    // (another frame) two or three smaller bits; a robot that dies, the
    // same, that blows up, all.
    const bool whole = robot ? blown_up : goes;
    const bool half = !whole && !robot && (explodes || stays == 1);
    const auto& cut = sprite_pieces(shapes, item->shape, item->frame, !whole && !half);
    if (!cut.empty() && rec->fragments > 0) {
        const int all = static_cast<int>(cut.size());
        const int want = whole  ? std::max(std::min(2, all), static_cast<int>(std::lround(all * std::min(1.0f, rec->fragments))))
                         : half ? std::max(std::min(3, all), (all * 2 + 2) / 3)
                                : std::min(all, 3 + static_cast<int>(unit() * 3));
        std::vector<const debris::Art*> pick(cut.begin(), cut.end());
        for (int k = 0; k < want && k < static_cast<int>(pick.size()); ++k) {
            const auto j = k + static_cast<std::size_t>(unit() * (pick.size() - k - 1) + 0.5);
            std::swap(pick[static_cast<std::size_t>(k)], pick[std::min(j, pick.size() - 1)]);
            const debris::Art* a = pick[static_cast<std::size_t>(k)];
            const double sx = flipped ? -a->dx : a->dx, sy = a->dy;
            double s = -2 * std::abs(sx);
            double z = s / 4 - sy;
            if (z > f.h) {
                z = f.h;
                s = 4 * (z + sy);
            }
            s = std::max(s, -static_cast<double>(f.w + f.d));
            const double ox = std::clamp((s + 2 * sx) / 2, -f.w + 1.0, -1.0);
            const double oy = std::clamp((s - 2 * sx) / 2, -f.d + 1.0, -1.0);
            add(Bit::Fragment, a, bx + ox, by + oy, bz + std::clamp(z, 0.0, static_cast<double>(f.h)), flipped);
        }
    }
    // What it was made of or held, from anywhere inside it.
    for (const Content& c : rec->contents) {
        const auto& arts = bits_[static_cast<std::size_t>(c.bit)];
        if (c.count == 0 || arts.empty()) continue;
        const int count = std::max(1, static_cast<int>(std::lround(c.count * kContentShare)));
        for (int k = 0; k < count; ++k) {
            const debris::Art* a = arts[std::min(arts.size() - 1, static_cast<std::size_t>(unit() * arts.size()))];
            const double x = bx - f.w * (0.15 + 0.7 * unit()), y = by - f.d * (0.15 + 0.7 * unit());
            const double z = bz + std::max(f.h, 4) * (0.2 + 0.6 * unit());
            add(c.bit, a, x, y, z, unit() < 0.5);
        }
    }
    // Too many: the oldest at rest go.
    while (pieces_.size() > kMaxPieces) {
        const auto it = std::find_if(pieces_.begin(), pieces_.end(), [](const Piece& p) { return p.resting; });
        if (it == pieces_.end()) break;
        pieces_.erase(it);
    }
}

// @orig none: port-only scenery debris
double SceneryDebris::blast_reach(int fire_type) {
    const dtable::FireType* ft = dtable::fire_type(fire_type);
    return std::max(96, ft ? ft->splash() * 16 : 0);
}

// @orig none: port-only scenery debris
void SceneryDebris::add_casing(const World& world, const World::Point& at, bool shell) {
    new_map(world);
    const auto& arts = bits_[static_cast<std::size_t>(shell ? Bit::Shell : Bit::Casing)];
    if (arts.empty()) return;
    Piece& p = pieces_.emplace_back();
    p.bit = shell ? Bit::Shell : Bit::Casing;
    p.art = arts[std::min(arts.size() - 1, static_cast<std::size_t>(unit() * arts.size()))];
    p.x = at.x;
    p.y = at.y;
    p.z = at.z;
    p.ground = at.z;
    p.ground_known = true;
    p.gx = p.x;
    p.gy = p.y;
    p.resting = true;
    p.mirrored = unit() < 0.5;
    p.spin = 2 + static_cast<int>(unit() * 4);
    while (pieces_.size() > kMaxPieces) {
        const auto it = std::find_if(pieces_.begin(), pieces_.end(), [](const Piece& q) { return q.resting; });
        if (it == pieces_.end()) break;
        pieces_.erase(it);
    }
}

// @orig none: port-only scenery debris
void SceneryDebris::keep(bool scenery, bool casings) {
    std::erase_if(pieces_, [&](const Piece& p) {
        const bool casing = p.bit == Bit::Casing || p.bit == Bit::Shell;
        return casing ? !casings : !scenery;
    });
}

// @orig none: port-only scenery debris
void SceneryDebris::advance(const World& world, std::uint32_t now) {
    new_map(world);
    if (now < tick_) clear();  // time went back: a load
    if (tick_ == 0 || now - tick_ > kMaxCatchUp) tick_ = now > 0 ? now - 1 : 0;
    const std::function<double()> rnd = [this] { return unit(); };
    while (tick_ < now) {
        ++tick_;
        for (Piece& p : pieces_)
            if (!p.resting) debris::step(world, p, material(p.bit), rnd);
    }
    // Sunk in a liquid: gone.
    std::erase_if(pieces_, [](const Piece& p) { return p.sunk; });
    for (Piece& p : pieces_) {
        // The liquid puts its fire out at once.
        if (p.sinking && p.burn_until > now) p.burn_until = p.smoke_until = now;
        // Burnt out: charred.
        if (p.burn_until && !p.charred && now >= p.burn_until) {
            p.art = charred(p.art);
            p.charred = true;
            p.lying = nullptr;
        }
        // A chunk at rest lies flat; thrown again, it stands up to fly.
        if (p.bit == Bit::Fragment && p.art->frame.height >= 6) {
            if (!p.resting) p.lying = nullptr;
            else if (!p.lying) p.lying = flat(p.art);
        }
    }
    std::erase_if(hits_, [&](const LastHit& l) { return now - l.tick > kHitTicks; });
}

// @orig none: port-only scenery debris
void SceneryDebris::extras(DisplayExtras& out) const {
    burning_.clear();
    glowing_.clear();
    for (const Piece& p : pieces_) {
        if (fire_strength(p, tick_) > 0) burning_.emplace_back(&p.proxy, &p);
        Item& proxy = p.proxy;
        proxy.x = static_cast<std::int32_t>(std::lround(p.x));
        proxy.y = static_cast<std::int32_t>(std::lround(p.y));
        proxy.z = static_cast<std::int32_t>(std::lround(p.z));
        ExtraSprite e;
        e.proxy = &p.proxy;
        e.frame = p.lying && p.resting ? &p.lying->frame : &p.art->frame;
        e.mirrored = p.mirrored;
        // A small box round the piece, in world units (2 x usecode).
        e.x = static_cast<std::int32_t>(std::lround(p.x * 2));
        e.y = static_cast<std::int32_t>(std::lround(p.y * 2));
        e.z = static_cast<std::int32_t>(std::lround(p.z));
        // A chunk of a sprite: a box about its size, low.
        const int side = p.bit == Bit::Fragment ? std::clamp(p.art->frame.width * 2, 8, 48) : 8;
        e.x_left = e.x - side;
        e.y_far = e.y - side;
        e.z_top = e.z + (p.bit == Bit::Fragment ? std::clamp(p.art->frame.height / 3, 1, 12) : 1);
        out.sprites.push_back(e);
    }
    std::sort(burning_.begin(), burning_.end());
}

// Catches fire at once, burns its time, dying down over its last third.
// @orig none: port-only scenery debris
float SceneryDebris::fire_strength(const Piece& p, std::uint32_t now) {
    if (p.burn_until == 0 || now >= p.burn_until || now < p.born) return 0;
    const float life = static_cast<float>(p.burn_until - p.born);
    const float age = static_cast<float>(now - p.born), left = static_cast<float>(p.burn_until - now);
    return std::min(1.0f, age / 10.0f) * std::min(1.0f, left / (0.35f * life));
}

// Flames over the piece's pixels, here and there (patches that drift with
// time), rising off them and losing heat as they go up, broken by noise
// rising faster: the hotter, the whiter (as the barrels' fires).
// @orig none: port-only scenery debris
void SceneryDebris::draw_fire(Surface8& screen, const DrawItem& d) const {
    if (burning_.empty() || d.item->id != 0 || !palette_ready_) return;
    const auto it = std::lower_bound(burning_.begin(), burning_.end(), std::pair<const Item*, const Piece*>{d.item, nullptr});
    if (it == burning_.end() || it->first != d.item) return;
    const Piece& p = *it->second;
    const float s = fire_strength(p, tick_);
    if (s <= 0) return;
    const ShapeFrame& f = *d.frame;
    const float size = std::clamp(std::sqrt(static_cast<float>(p.art->pixels)) / 14.0f, 0.5f, 1.4f);
    const float height = (4 + 8 * s) * size;  // pixels the flames rise
    const float decay = 1.0f / height;
    const double t = static_cast<double>(tick_);
    for (int c = 0; c < f.width; ++c) {
        const int px = d.left + c;
        if (px < 0 || px >= screen.width) continue;
        const int fx = d.mirrored ? f.width - 1 - c : c;
        float m = 0;
        for (int fy = f.height - 1;; --fy) {
            float b = 0;
            if (fy >= 0 && f.pixel(fx, fy) >= 0 &&
                debris::lattice_noise(c / 3.0, (fy + t * 0.5) / 3.0, p.seed) > 0.42)
                b = 0.95f * s;
            m = std::max(b, m - decay);
            if (m <= 0) {
                if (fy < 0) break;
                continue;
            }
            const int py = d.top + fy;
            if (py < 0) break;
            if (py >= screen.height) continue;
            const double n1 = debris::lattice_noise(c / 2.2, (fy + t * 1.9) / 6.0, p.seed + 11);
            const double n2 = debris::lattice_noise(c / 1.3, (fy + t * 3.1) / 3.0, p.seed + 101);
            const float v = m * static_cast<float>(0.05 + 1.45 * (0.6 * n1 + 0.4 * n2));
            if (v < 0.12f) continue;
            const int tone = v > 1.0f ? 0 : v > 0.8f ? 1 : v > 0.62f ? 2 : v > 0.46f ? 3 : v > 0.32f ? 4 : v > 0.2f ? 5 : 6;
            std::uint8_t& pixel = screen.row(py)[px];
            pixel = flame_[static_cast<std::size_t>(tone)][pixel];
            if (v > 0.32f)
                glowing_.emplace_back(static_cast<std::uint32_t>(py) * static_cast<std::uint32_t>(screen.width) + px, pixel);
        }
    }
}

// @orig none: port-only scenery debris
std::vector<PointLight> SceneryDebris::lights() const {
    std::vector<std::pair<float, const Piece*>> lit;
    for (const Piece& p : pieces_) {
        const float s = fire_strength(p, tick_);
        if (s > 0) lit.emplace_back(s * std::sqrt(static_cast<float>(p.art->pixels)), &p);
    }
    std::sort(lit.begin(), lit.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    if (lit.size() > kMaxLights) lit.resize(kMaxLights);
    std::vector<PointLight> out;
    const float t = static_cast<float>(tick_);
    for (const auto& [weight, p] : lit) {
        const float s = fire_strength(*p, tick_);
        const float flicker = 0.8f + 0.2f * std::sin(t * 0.7f + static_cast<float>(p->seed % 97));
        const float k = 0.75f * s * flicker;
        PointLight l;
        l.pos = {static_cast<float>(p->x * 2), static_cast<float>(p->y * 2), static_cast<float>((p->z + 8) * kLightZScale)};
        l.color = Vec3{1.0f * k, 0.5f * k, 0.16f * k};
        l.radius = 160 + 4 * std::min(weight, 25.0f);
        out.push_back(l);
    }
    return out;
}

// @orig none: port-only scenery debris
std::vector<std::pair<Vec3, bool>> SceneryDebris::smoke_since(std::uint32_t since) const {
    std::vector<std::pair<Vec3, bool>> out;
    const std::uint32_t now = tick_;
    if (now - since > 60) since = now - 60;
    for (const Piece& p : pieces_) {
        if (p.burn_until == 0 || now >= p.smoke_until) continue;
        for (std::uint32_t t = since + 1; t <= now && t != 0 && out.size() < 12; ++t) {
            const bool flames = t < p.burn_until;
            if ((t + p.seed % 61) % (flames ? 26 : 34) != 0) continue;
            if (flames && fire_strength(p, t) < 0.3f) continue;
            if (!flames && t >= p.smoke_until) continue;
            out.emplace_back(Vec3{static_cast<float>(p.x * 2), static_cast<float>(p.y * 2),
                                  static_cast<float>((p.z + 6) * kLightZScale)},
                             flames);
        }
    }
    return out;
}

}  // namespace crusader
