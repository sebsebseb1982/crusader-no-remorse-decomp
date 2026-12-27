#include "editor/generator/district.hpp"

#include "editor/generator/campaign.hpp"
#include "editor/generator/pieces.hpp"
#include "editor/item_semantics.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <limits>
#include <map>

namespace crusader::editor::gen {

namespace {

constexpr std::int32_t kCell = 16;
constexpr int kPlayer = 3;            // cells
constexpr std::uint16_t kShapeRelay = 0x4B1;
constexpr std::int32_t kTall = 80;    // the player's height
constexpr std::uint16_t kShapeLiftPlate = 0x12F;  // ELEVPLAT
constexpr std::uint16_t kShapeLiftPad = 0x4CD;    // TRIGPAD
constexpr std::int32_t kDoorEggRange = 320;       // DOOREGG's search
constexpr std::int32_t kTriggerRange = 3200;      // TRIGGER's search

bool starts(const std::string& s, const char* with) { return s.rfind(with, 0) == 0; }

std::uint64_t key_of(const NavSpot& s) {
    return static_cast<std::uint64_t>(s.x) << 32 | static_cast<std::uint64_t>(s.y) << 8 | static_cast<std::uint64_t>(s.z & 0xFF);
}

struct Names {
    const GameData& data;
    const std::string& operator()(std::uint16_t s) const {
        static const std::string none;
        return s < data.class_names.size() && data.scripted[s] ? data.class_names[s] : none;
    }
};

bool is_door(const std::string& n) {
    return starts(n, "MDOOR") || starts(n, "RDOOR") || starts(n, "SDOOR") || starts(n, "GDOOR");
}
bool is_energy_wall(const std::string& n) { return starts(n, "EWALL") || starts(n, "ETWALL"); }
// Used, stepped on or passed a card through, they act by TRIGGER.
bool is_control(const std::string& n) {
    return starts(n, "SWITCH") || starts(n, "SSWITCH") || starts(n, "PANEL") || starts(n, "SPANEL") || starts(n, "BOX_") ||
           starts(n, "GBOX") || starts(n, "SSBOX") || starts(n, "CARD_") || starts(n, "TRIGPAD") || starts(n, "PPLATE") ||
           starts(n, "LWPLATE") || starts(n, "UPPLATE");
}

}  // namespace

std::string District::name() const {
    return "map " + std::to_string(map) + " district " + std::to_string(index) + " (" + std::to_string(x0) + ".." +
           std::to_string(x1) + ", " + std::to_string(y0) + ".." + std::to_string(y1) + ")";
}

std::vector<District> extract_districts(const GameData& data, int map, double min_squares, std::vector<LevelItem>* strays) {
    std::vector<District> out;
    if (map <= 0 || static_cast<std::size_t>(map) >= data.maps.size()) return out;
    const std::vector<LevelItem> items = flatten(data.maps[static_cast<std::size_t>(map)], data);
    constexpr int N = kMapSize / kCell;
    std::vector<std::uint8_t> floor(static_cast<std::size_t>(N) * N);
    const auto info = [&](std::uint16_t s) -> const ShapeInfo* { return s < data.shapes.size() ? &data.shapes[s] : nullptr; };
    const auto cells = [&](const LevelItem& i, const ShapeInfo& s, int grow, auto&& f) {
        const bool m = i.flags & kFlagMirrored;
        const int fx = std::max<int>(1, m ? s.footpad_y : s.footpad_x), fy = std::max<int>(1, m ? s.footpad_x : s.footpad_y);
        for (int r = std::max(0, i.y / kCell - fy + 1 - grow); r <= std::min(N - 1, i.y / kCell + grow); ++r) {
            for (int c = std::max(0, i.x / kCell - fx + 1 - grow); c <= std::min(N - 1, i.x / kCell + grow); ++c) {
                if (!f(static_cast<std::size_t>(r) * N + static_cast<std::size_t>(c))) return;
            }
        }
    };
    const auto is_void = [&](const LevelItem& i) {
        return i.shape == 0x003 || i.shape == 0x00F || i.shape == 0x21A || data.black_floors.count({i.shape, i.frame}) != 0;
    };
    const auto is_floor = [&](const LevelItem& i, const ShapeInfo& s) {
        return s.footpad_z == 0 && s.footpad_x >= 4 && s.footpad_y >= 4 && s.is(ShapeInfo::kSolid) && !s.is(ShapeInfo::kEditor) &&
               !is_void(i);
    };
    for (const LevelItem& i : items) {
        const ShapeInfo* s = info(i.shape);
        if (s && is_floor(i, *s)) cells(i, *s, 0, [&](std::size_t k) { return floor[k] = 1, true; });
    }
    // One island: floors 5 cells apart at most.
    std::vector<std::int16_t> label(floor.size(), -1);
    std::vector<District> all;
    std::deque<std::size_t> queue;
    for (std::size_t k = 0; k < floor.size(); ++k) {
        if (!floor[k] || label[k] >= 0) continue;
        const auto id = static_cast<std::int16_t>(all.size());
        District d;
        d.map = map;
        d.x0 = d.y0 = kMapSize;
        label[k] = id;
        queue.push_back(k);
        while (!queue.empty()) {
            const std::size_t at = queue.front();
            queue.pop_front();
            const int r = static_cast<int>(at / N), c = static_cast<int>(at % N);
            ++d.cells;
            d.x0 = std::min(d.x0, c * kCell), d.x1 = std::max(d.x1, (c + 1) * kCell);
            d.y0 = std::min(d.y0, r * kCell), d.y1 = std::max(d.y1, (r + 1) * kCell);
            // Inside an island every neighbour is a floor: only an edge looks further.
            const bool edge = r == 0 || c == 0 || r == N - 1 || c == N - 1 || !floor[at - 1] || !floor[at + 1] ||
                              !floor[at - N] || !floor[at + N];
            const int reach = edge ? 5 : 1;
            for (int rr = std::max(0, r - reach); rr <= std::min(N - 1, r + reach); ++rr) {
                for (int cc = std::max(0, c - reach); cc <= std::min(N - 1, c + reach); ++cc) {
                    const std::size_t n = static_cast<std::size_t>(rr) * N + static_cast<std::size_t>(cc);
                    if (floor[n] && label[n] < 0) label[n] = id, queue.push_back(n);
                }
            }
        }
        all.push_back(std::move(d));
        if (all.size() > 30000) break;
    }
    // Its things: what stands on it or by it.
    std::vector<std::map<int, int>> heights(all.size());
    for (const LevelItem& i : items) {
        const ShapeInfo* s = info(i.shape);
        if (!s) continue;
        int id = -1;
        for (int grow : {0, 3, is_void(i) ? 12 : 6}) {
            cells(i, *s, grow, [&](std::size_t k) { return id = label[k], id < 0; });
            if (id >= 0) break;
        }
        if (id < 0) {
            if (strays) strays->push_back(i);
            continue;
        }
        District& d = all[static_cast<std::size_t>(id)];
        if (is_floor(i, *s)) heights[static_cast<std::size_t>(id)][(i.z + 24) / 48] += s->footpad_x * s->footpad_y;
        if (i.shape == kShapeMonster && i.frame == 0) ++d.npcs;
        if (s->footpad_z > 1 && s->footpad_z != 12 && !s->is(ShapeInfo::kEditor)) ++d.furniture;
        d.items.push_back(i);
    }
    for (std::size_t k = 0; k < all.size(); ++k) {
        for (const auto& [h, n] : heights[k]) all[k].storeys += n * 20 >= all[k].cells;
        if (all[k].squares() >= min_squares) out.push_back(std::move(all[k]));
        else if (strays) strays->insert(strays->end(), all[k].items.begin(), all[k].items.end());
    }
    std::stable_sort(out.begin(), out.end(), [](const District& a, const District& b) { return a.cells > b.cells; });
    for (std::size_t k = 0; k < out.size(); ++k) out[k].index = static_cast<int>(k);
    return out;
}

DistrictNav::DistrictNav(const GameData& data, const std::vector<LevelItem>& items) : data_(data), items_(items) {
    const Names name{data};
    int c1 = 0, r1 = 0;
    c0_ = r0_ = std::numeric_limits<int>::max();
    for (const LevelItem& i : items) {
        c0_ = std::min(c0_, i.x / kCell - 32), r0_ = std::min(r0_, i.y / kCell - 32);
        c1 = std::max(c1, i.x / kCell + 4), r1 = std::max(r1, i.y / kCell + 4);
    }
    c0_ = std::max(c0_, 0), r0_ = std::max(r0_, 0);
    w_ = std::max(0, c1 - c0_), h_ = std::max(0, r1 - r0_);
    solids_.resize(static_cast<std::size_t>(w_) * static_cast<std::size_t>(h_));
    barred_.resize(solids_.size());
    const auto each_cell = [&](std::int32_t x0, std::int32_t y0, std::int32_t x1, std::int32_t y1, auto&& f) {
        for (int r = std::max(0, y0 / kCell - r0_); r <= std::min(h_ - 1, (y1 - 1) / kCell - r0_); ++r) {
            for (int c = std::max(0, x0 / kCell - c0_); c <= std::min(w_ - 1, (x1 - 1) / kCell - c0_); ++c) {
                f(static_cast<std::size_t>(r) * static_cast<std::size_t>(w_) + static_cast<std::size_t>(c));
            }
        }
    };
    for (std::size_t k = 0; k < items.size(); ++k) {
        const LevelItem& i = items[k];
        if (i.shape >= data.shapes.size()) continue;
        const ShapeInfo& s = data.shapes[i.shape];
        const std::string& n = name(i.shape);
        const bool m = i.flags & kFlagMirrored;
        const std::int32_t w = std::max<int>(1, (m ? s.footpad_y : s.footpad_x) * kCell);
        const std::int32_t d = std::max<int>(1, (m ? s.footpad_x : s.footpad_y) * kCell);
        const std::int32_t x0 = i.x - w + 1, y0 = i.y - d + 1, x1 = i.x + 1, y1 = i.y + 1;
        if (is_door(n) || is_energy_wall(n)) {
            Barrier b;
            b.item = k;
            b.wall = is_energy_wall(n);
            b.x0 = x0, b.y0 = y0, b.x1 = x1, b.y1 = y1, b.z = i.z;
            b.link = i.quality_low();
            // An energy wall that is off (its other frames) bars nothing.
            each_cell(x0, y0, x1, y1, [&](std::size_t c) { barred_[c].push_back(static_cast<int>(barriers_.size())); });
            barriers_.push_back(b);
            continue;
        }
        const bool hurts = s.is(ShapeInfo::kDamaging) || starts(n, "DEATHFL") || starts(n, "FLORMINE") || starts(n, "STEAM2");
        if (!s.is(ShapeInfo::kSolid) && !hurts) continue;
        if (i.shape == kShapeMonster) continue;  // (a body or a robot at rest, an NPC's shape on the map, does block)
        Solid o;
        o.item = static_cast<std::int32_t>(k);
        o.z0 = static_cast<std::int16_t>(i.z);
        o.z1 = static_cast<std::int16_t>(i.z + s.footpad_z * 8 + (s.footpad_z == 0 && !s.is(ShapeInfo::kFixed) ? 1 : 0));
        o.stand = s.is(ShapeInfo::kSolid) && !hurts && !starts(n, "ROLL") && !starts(n, "CONV");
        o.block = true;
        if (i.shape == 0x003 || i.shape == 0x00F || i.shape == 0x21A || data.black_floors.count({i.shape, i.frame})) o.stand = false;
        // The tops of walls, of columns and tall machines are no floors.
        if (s.footpad_z >= 8) o.stand = false;
        if (hurts) o.z1 = std::max<std::int16_t>(o.z1, static_cast<std::int16_t>(i.z + 2)), o.z0 = static_cast<std::int16_t>(i.z + 1);
        // (A mine is not stepped over either: 8 high, it would be a stair.)
        if (starts(n, "FLORMINE")) o.z1 = static_cast<std::int16_t>(i.z + 24);
        each_cell(x0, y0, x1, y1, [&](std::size_t c) { solids_[c].push_back(o); });
        if (i.shape != kShapeLiftPlate) continue;
        // A lift: the pad on it sends it to its other end, between z 1 and
        // 88 when its argument is 0 (ELEVPLAT equip), else to the argument.
        for (const LevelItem& pad : items) {
            if (pad.shape != kShapeLiftPad || pad.quality_low() != i.quality_low() || i.quality_low() == 0) continue;
            if (pad.x < x0 || pad.x >= x1 || pad.y < y0 || pad.y >= y1 || trigger_target(pad) != kShapeLiftPlate) continue;
            if ((pad.map_number & 0x07) != 0x06) continue;
            const int arg = pad.quality_high();
            int other = arg == 0 ? (i.z > 44 ? 1 : 88) : arg;
            if (arg != 0 && i.z == arg) other = i.quality_high() && i.quality_high() != arg ? i.quality_high() : i.npc_number;
            if (other == i.z || other <= 0) break;
            Lift l;
            l.item = k;
            l.x0 = x0, l.y0 = y0, l.x1 = x1, l.y1 = y1;
            l.z[0] = i.z + 8, l.z[1] = other + 8;
            for (const LevelItem& box : items) {
                if (box.quality_low() != i.quality_low() || box.shape == kShapeLiftPad || trigger_target(box) != kShapeLiftPlate) continue;
                if (!is_control(name(box.shape))) continue;
                if (std::abs(box.x - i.x) < 512 && std::abs(box.y - i.y) < 512 && box.z >= l.z[1] - 16 && box.z < l.z[1] + 90) l.callable = true;
            }
            lifts_.push_back(l);
            Solid v = o;
            v.z0 = static_cast<std::int16_t>(other), v.z1 = static_cast<std::int16_t>(other + 8);
            v.block = false;
            v.stand = l.callable;
            each_cell(x0, y0, x1, y1, [&](std::size_t c) { solids_[c].push_back(v); });
            break;
        }
    }
    for (Barrier& b : barriers_) {
        if (b.link == 0) continue;
        const LevelItem& it = items[b.item];
        for (std::size_t k = 0; k < items.size(); ++k) {
            const LevelItem& i = items[k];
            if (!b.wall && is_door_egg(i) && i.map_number == b.link && std::abs(i.x - it.x) <= kDoorEggRange &&
                std::abs(i.y - it.y) <= kDoorEggRange) {
                b.automatic = true;
            }
            // (Not the pads by a door: most act once, the door shut behind who
            // came the other way.)
            // (Nor an UPPLATE: it holds the door open for as long as somebody
            // stands on it.)
            if (starts(name(i.shape), "UPPLATE") || (!b.wall && starts(name(i.shape), "TRIGPAD"))) continue;
            if (i.quality_low() == b.link && is_control(name(i.shape)) && trigger_target(i) == it.shape &&
                std::abs(i.x - it.x) <= kTriggerRange && std::abs(i.y - it.y) <= kTriggerRange) {
                b.controls.push_back(k);
            }
            // A switch that takes away walls of the other direction too: a relay
            // beside it has their shape.
            if (b.wall && i.shape == kShapeRelay && i.quality_low() == b.link && trigger_target(i) == it.shape && (i.map_number & 7) == 7) {
                for (std::size_t c = 0; c < items.size(); ++c) {
                    const LevelItem& by = items[c];
                    if (by.quality_low() == b.link && is_control(name(by.shape)) && is_energy_wall(name(trigger_target(by))) && std::abs(by.x - i.x) <= 160 && std::abs(by.y - i.y) <= 160 &&
                        std::abs(by.x - it.x) <= kTriggerRange && std::abs(by.y - it.y) <= kTriggerRange && std::find(b.controls.begin(), b.controls.end(), c) == b.controls.end()) b.controls.push_back(c);
                }
            }
        }
    }
}

bool DistrictNav::blocked(int c, int r, int z) const {
    for (int rr = r - kPlayer + 1; rr <= r; ++rr) {
        for (int cc = c - kPlayer + 1; cc <= c; ++cc) {
            if (rr < 0 || cc < 0 || rr >= h_ || cc >= w_) return true;
            for (const Solid& s : solids_[static_cast<std::size_t>(rr * w_ + cc)]) {
                if (s.block && s.z1 > z && s.z0 < z + kTall) return true;
            }
        }
    }
    return false;
}

int DistrictNav::ground(int c, int r, int z) const {
    int best = -1;
    for (int rr = r - kPlayer + 1; rr <= r; ++rr) {
        for (int cc = c - kPlayer + 1; cc <= c; ++cc) {
            if (rr < 0 || cc < 0 || rr >= h_ || cc >= w_) continue;
            for (const Solid& s : solids_[static_cast<std::size_t>(rr * w_ + cc)]) {
                const int gap = z - s.z1;
                if (s.stand && gap >= 0 && gap <= 9 && (best < 0 || gap < best)) best = gap;
            }
        }
    }
    return best;
}

int DistrictNav::step(int c, int r, int z, int dc, int dr) const {
    const int cc = c + dc, rr = r + dr;
    if (cc < kPlayer || rr < kPlayer || cc >= w_ || rr >= h_) return -1;
    if (!blocked(cc, rr, z)) {
        const int gap = ground(cc, rr, z);
        if (gap >= 0) return gap == 0 || !blocked(cc, rr, z - gap) ? z - gap : z;
    }
    for (int up : {8, 9}) {
        if (z + up > 250 || blocked(c, r, z + up) || blocked(cc, rr, z + up)) continue;
        const int gap = ground(cc, rr, z + up);
        if (gap >= 0) return z + up - (up == 8 ? gap : 0);
    }
    return -1;
}

bool DistrictNav::free_at(const NavSpot& s) const {
    const int c = s.x / kCell - c0_, r = s.y / kCell - r0_;
    return c >= kPlayer && r >= kPlayer && c < w_ && r < h_ && !blocked(c, r, s.z) && ground(c, r, s.z) == 0;
}

std::vector<DistrictNav::Reach> DistrictNav::zones(double min_squares) const {
    // One light flood for the whole district (its barriers are not solid),
    // then the full walk of each zone that is large enough.
    std::vector<std::vector<std::uint8_t>> seen(solids_.size());
    const auto visit = [&](int c, int r, int z) {
        auto& here = seen[static_cast<std::size_t>(r * w_ + c)];
        if (std::find(here.begin(), here.end(), static_cast<std::uint8_t>(z)) != here.end()) return false;
        here.push_back(static_cast<std::uint8_t>(z));
        return true;
    };
    std::set<int> all;
    for (std::size_t b = 0; b < barriers_.size(); ++b) all.insert(static_cast<int>(b));
    std::vector<Reach> out;
    struct At { int c, r, z; };
    std::vector<At> queue;
    for (int r = kPlayer; r < h_; r += 4) {
        for (int c = kPlayer; c < w_; c += 4) {
            for (const Solid& s : solids_[static_cast<std::size_t>(r * w_ + c)]) {
                if (!s.stand || !s.block || blocked(c, r, s.z1) || !visit(c, r, s.z1)) continue;
                queue.assign(1, {c, r, s.z1});
                for (std::size_t q = 0; q < queue.size(); ++q) {
                    const At at = queue[q];
                    for (const auto& d : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
                        const int z = step(at.c, at.r, at.z, d.first, d.second);
                        if (z >= 0 && visit(at.c + d.first, at.r + d.second, z)) queue.push_back({at.c + d.first, at.r + d.second, z});
                    }
                    const std::int32_t x = (at.c + c0_) * kCell + 15, y = (at.r + r0_) * kCell + 15;
                    for (const Lift& l : lifts_) {
                        if (x - 47 < l.x0 || x >= l.x1 || y - 47 < l.y0 || y >= l.y1) continue;
                        for (int end : {0, 1}) {
                            const int z = l.z[1 - end];
                            if (at.z == l.z[end] && !blocked(at.c, at.r, z) && visit(at.c, at.r, z)) queue.push_back({at.c, at.r, z});
                        }
                    }
                }
                if (static_cast<double>(queue.size()) < min_squares * 1024.0) continue;
                Reach z = reach({(c + c0_) * kCell + 15, (r + r0_) * kCell + 15, s.z1}, all);
                if (z.squares() >= min_squares) out.push_back(std::move(z));
            }
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const Reach& a, const Reach& b) { return a.spots.size() > b.spots.size(); });
    return out;
}

double DistrictNav::Reach::squares() const {
    std::set<std::pair<std::int32_t, std::int32_t>> c;
    for (const auto& [k, id] : index) c.insert({spots[static_cast<std::size_t>(id)].x, spots[static_cast<std::size_t>(id)].y});
    return static_cast<double>(c.size()) / 1024.0;
}

std::vector<int> DistrictNav::across(const NavSpot& s) const {
    std::vector<int> out;
    const int c = s.x / kCell - c0_, r = s.y / kCell - r0_;
    for (int rr = r - kPlayer + 1; rr <= r; ++rr) {
        for (int cc = c - kPlayer + 1; cc <= c; ++cc) {
            if (rr < 0 || cc < 0 || rr >= h_ || cc >= w_) continue;
            for (int b : barred_[static_cast<std::size_t>(rr * w_ + cc)]) {
                const Barrier& v = barriers_[static_cast<std::size_t>(b)];
                if (v.z < s.z + kTall && v.z + 88 > s.z && std::find(out.begin(), out.end(), b) == out.end()) out.push_back(b);
            }
        }
    }
    return out;
}

bool DistrictNav::clear(const NavSpot& s, std::int32_t half) const {
    const std::int32_t mx = s.x - 23, my = s.y - 23;
    for (std::int32_t y = my - half; y < my + half; y += kCell) {
        for (std::int32_t x = mx - half; x < mx + half; x += kCell) {
            const int c = x / kCell - c0_, r = y / kCell - r0_;
            if (c < 0 || r < 0 || c >= w_ || r >= h_) return false;
            const std::size_t k = static_cast<std::size_t>(r * w_ + c);
            if (!barred_[k].empty()) return false;
            bool floor = false;
            for (const Solid& o : solids_[k]) {
                if (o.block && o.z1 > s.z && o.z0 < s.z + 96) return false;
                floor = floor || (o.stand && o.block && o.z1 == s.z);
            }
            if (!floor) return false;
        }
    }
    return true;
}

bool DistrictNav::stand(std::int32_t x, std::int32_t y, std::int32_t z, std::int32_t range, NavSpot& out) const {
    std::int64_t best = std::numeric_limits<std::int64_t>::max();
    const int c = x / kCell - c0_, r = y / kCell - r0_, n = range / kCell;
    for (int rr = std::max(kPlayer, r - n); rr <= std::min(h_ - 1, r + n); ++rr) {
        for (int cc = std::max(kPlayer, c - n); cc <= std::min(w_ - 1, c + n); ++cc) {
            std::set<int> tops;
            for (int a = 0; a < 9; ++a) {
                for (const Solid& s : solids_[static_cast<std::size_t>((rr - a / 3) * w_ + cc - a % 3)]) {
                    if (s.stand && s.block) tops.insert(s.z1);
                }
            }
            for (int t : tops) {
                if (std::abs(t - z) > 40 || blocked(cc, rr, t)) continue;
                const std::int64_t dx = (cc - c) * kCell, dy = (rr - r) * kCell, dz = 2 * (t - z);
                const std::int64_t d = dx * dx + dy * dy + dz * dz;
                if (d < best) best = d, out = {(cc + c0_) * kCell + 15, (rr + r0_) * kCell + 15, t};
            }
        }
    }
    return best != std::numeric_limits<std::int64_t>::max();
}

int DistrictNav::Reach::find(const NavSpot& s) const {
    const auto it = std::lower_bound(index.begin(), index.end(), std::pair{key_of(s), -1});
    return it != index.end() && it->first == key_of(s) ? it->second : -1;
}

bool DistrictNav::clear_way(const NavSpot& s, std::size_t item, const Reach* r, bool shot) const {
    struct Box {
        double lo[3], hi[3];
    };
    const auto box_of = [&](const LevelItem& i) {
        const ShapeInfo& b = data_.shapes[i.shape];
        const bool m = i.flags & kFlagMirrored;
        const int w = std::max(1, (m ? b.footpad_y : b.footpad_x) * kCell), d = std::max(1, (m ? b.footpad_x : b.footpad_y) * kCell);
        return Box{{i.x - w + 0.5, i.y - d + 0.5, i.z - 0.5}, {i.x + 0.5, i.y + 0.5, i.z + std::max(b.footpad_z * 8, 1) - 0.5}};
    };
    const Box goal = box_of(items_[item]);
    const double x = s.x - 24, y = s.y - 24;
    // What stands in between.
    std::vector<Box> solid;
    std::vector<std::int32_t> had;
    const auto cell = [&](double v, int c0, int n) { return std::clamp(static_cast<int>(v) / kCell - c0, 0, n - 1); };
    for (int rr = cell(std::min(y, goal.lo[1]), r0_, h_); rr <= cell(std::max(y, goal.hi[1]), r0_, h_); ++rr) {
        for (int cc = cell(std::min(x, goal.lo[0]), c0_, w_); cc <= cell(std::max(x, goal.hi[0]), c0_, w_); ++cc) {
            const auto k = static_cast<std::size_t>(rr * w_ + cc);
            for (const Solid& o : solids_[k]) {
                if (!o.block || o.item == static_cast<std::int32_t>(item) || std::find(had.begin(), had.end(), o.item) != had.end()) continue;
                had.push_back(o.item);
                solid.push_back(box_of(items_[static_cast<std::size_t>(o.item)]));
            }
            for (int b : barred_[k]) {
                const auto at = static_cast<std::int32_t>(barriers_[static_cast<std::size_t>(b)].item);
                if ((r && r->opened_in[static_cast<std::size_t>(b)] >= 0) || std::find(had.begin(), had.end(), at) != had.end()) continue;
                had.push_back(at);
                solid.push_back(box_of(items_[static_cast<std::size_t>(at)]));
            }
        }
    }
    const auto entry = [](const Box& b, const double (&a)[3], const double (&e)[3]) {
        double from = 0, to = 1;
        for (int k = 0; k < 3; ++k) {
            const double run = e[k] - a[k];
            if (run == 0) {
                if (a[k] < b.lo[k] || a[k] > b.hi[k]) return 2.0;
                continue;
            }
            double t0 = (b.lo[k] - a[k]) / run, t1 = (b.hi[k] - a[k]) / run;
            if (t0 > t1) std::swap(t0, t1);
            from = std::max(from, t0), to = std::min(to, t1);
            if (from > to) return 2.0;
        }
        return from;
    };
    const auto mid = [&](int k) { return std::round((goal.lo[k] + goal.hi[k]) / 2); };
    const double nx = std::clamp(x, goal.lo[0] + 0.5, goal.hi[0] - 0.5), ny = std::clamp(y, goal.lo[1] + 0.5, goal.hi[1] - 0.5), top = goal.hi[2] - 0.5;
    if (shot) {
        // (Not skimming the top of a railing: a unit too low stops it.)
        for (Box& b : solid) b.hi[2] += 4;
        // (Straight towards its middle, at the height of the muzzle, or down to
        // a lower thing.)
        for (int up : {kTall / 2, kTall * 5 / 16}) {
            const double from[3] = {x, y, static_cast<double>(s.z + up)};
            const double to[3] = {mid(0), mid(1), std::clamp(from[2], goal.lo[2] + 0.5, top)};
            const double at = entry(goal, from, to);
            if (std::none_of(solid.begin(), solid.end(), [&](const Box& b) { return entry(b, from, to) < at; })) return true;
        }
        return false;
    }
    const double ends[4][3] = {{mid(0), mid(1), mid(2)}, {mid(0), mid(1), top}, {nx, ny, mid(2)}, {nx, ny, top}};
    for (int up : {kTall * 5 / 8, kTall - 4}) {
        const double from[3] = {x, y, static_cast<double>(s.z + up)};
        for (const auto& to : ends) {
            const double at = entry(goal, from, to);
            if (std::none_of(solid.begin(), solid.end(), [&](const Box& b) { return entry(b, from, to) < at; })) return true;
        }
    }
    return false;
}

bool DistrictNav::ever_clear(std::size_t item) const {
    const LevelItem& i = items_[item];
    const auto [it, first] = ever_clear_.insert({{i.shape, i.x, i.y, i.z}, false});
    if (!first) return it->second;
    const ShapeInfo& s = data_.shapes[i.shape];
    const int c = (i.x - s.footpad_x * 8 + 24) / kCell - c0_, r = (i.y - s.footpad_y * 8 + 24) / kCell - r0_;
    for (int rr = std::max(kPlayer, r - 7); rr <= std::min(h_ - 1, r + 7); ++rr) {
        for (int cc = std::max(kPlayer, c - 7); cc <= std::min(w_ - 1, c + 7); ++cc) {
            std::set<int> tops;
            for (int a = 0; a < 9; ++a) {
                for (const Solid& o : solids_[static_cast<std::size_t>((rr - a / 3) * w_ + cc - a % 3)]) if (o.block) tops.insert(o.z1);
            }
            for (int t : tops) {
                if (t < i.z - 0x4F || t > i.z + 0x17 || blocked(cc, rr, t)) continue;
                if (clear_way({(cc + c0_) * kCell + 15, (rr + r0_) * kCell + 15, t}, item, nullptr)) return it->second = true;
            }
        }
    }
    return false;
}

bool DistrictNav::touches(const Reach& r, std::size_t item, int* spot) const {
    const LevelItem& i = items_[item];
    const ShapeInfo& s = data_.shapes[i.shape];
    const std::string& n = Names{data_}(i.shape);
    if (starts(n, "TRIGPAD") || starts(n, "PPLATE") || starts(n, "LWPLATE") || starts(n, "UPPLATE")) {
        // Plates and pads: stood on, as near their middle as can be.
        std::int64_t best = -1;
        for (std::int32_t y = i.y - s.footpad_y * kCell + 1; y < i.y + 47; y += kCell) {
            for (std::int32_t x = i.x - s.footpad_x * kCell + 1; x < i.x + 47; x += kCell) {
                const NavSpot base{x / kCell * kCell + 15, y / kCell * kCell + 15, 0};
                if (base.x - 47 > i.x || base.y - 47 > i.y) continue;
                const std::uint64_t low = key_of(base);
                for (auto it = std::lower_bound(r.index.begin(), r.index.end(), std::pair{low, -1}); it != r.index.end() && it->first < low + 256; ++it) {
                    if (std::abs(r.spots[static_cast<std::size_t>(it->second)].z - i.z) > 9) continue;
                    const std::int64_t dx = 2 * base.x - 47 - (2 * i.x - s.footpad_x * kCell), dy = 2 * base.y - 47 - (2 * i.y - s.footpad_y * kCell);
                    if (best >= 0 && dx * dx + dy * dy >= best) continue;
                    best = dx * dx + dy * dy;
                    if (spot) *spot = it->second;
                }
            }
        }
        return best >= 0;
    }
    // The others: from the side the player faces, and not through a wall nor a
    // shut door, unless they are hidden from everywhere.
    const bool used = i.shape == 0x111 || is_control(n);
    int through = -1;
    for (int d = 0; d <= 5; ++d) {
        for (std::int32_t y = i.y - s.footpad_y * kCell - d * kCell; y <= i.y + 48 + d * kCell; y += kCell) {
            const std::int32_t left = i.x - s.footpad_x * kCell - d * kCell, right = i.x + 48 + d * kCell;
            const bool rim = d == 0 || y == i.y - s.footpad_y * kCell - d * kCell || y + kCell > i.y + 48 + d * kCell;
            for (std::int32_t x = left; x <= right; x += rim || x + kCell > right ? kCell : (right - left) / kCell * kCell) {
                const NavSpot base{x / kCell * kCell + 15, y / kCell * kCell + 15, 0};
                const std::uint64_t low = key_of(base);
                for (auto it = std::lower_bound(r.index.begin(), r.index.end(), std::pair{low, -1});
                     it != r.index.end() && it->first < low + 256; ++it) {
                    const int z = r.spots[static_cast<std::size_t>(it->second)].z;
                    if (i.z < z - 10 || i.z > z + 88) continue;
                    if (used && !clear_way(r.spots[static_cast<std::size_t>(it->second)], item, &r)) {
                        if (through < 0) through = it->second;
                        continue;
                    }
                    if (spot) *spot = it->second;
                    return true;
                }
            }
        }
    }
    if (through < 0 || ever_clear(item)) return false;
    if (spot) *spot = through;
    return true;
}

bool DistrictNav::solid_at(std::int32_t x, std::int32_t y, std::int32_t z) const {
    const int c = x / kCell - c0_, r = y / kCell - r0_;
    if (c < 0 || r < 0 || c >= w_ || r >= h_) return false;
    const auto& here = solids_[static_cast<std::size_t>(r * w_ + c)];
    return std::any_of(here.begin(), here.end(), [&](const Solid& s) { return s.block && s.z0 <= z && s.z1 > z; });
}

bool DistrictNav::on_lift(const NavSpot& s) const {
    return std::any_of(lifts_.begin(), lifts_.end(), [&](const Lift& l) { return s.x >= l.x0 && s.x - 47 < l.x1 && s.y >= l.y0 && s.y - 47 < l.y1; });
}

bool DistrictNav::in_view(const NavSpot& s) const {
    // On the screen a point 4 units further south and east is two units lower:
    // the line from the floor to the camera climbs as much. (One until version
    // 42: cards lay under catwalks.) Walls, and the floors over his head.
    const std::int32_t mx = s.x - 23, my = s.y - 23;
    for (std::int32_t d = 24; d < 2 * 200; d += kCell / 2) {
        const int c = (mx + d) / kCell - c0_, r = (my + d) / kCell - r0_, z = s.z + d / 2;
        if (c < 0 || r < 0 || c >= w_ || r >= h_) break;
        const auto& here = solids_[static_cast<std::size_t>(r * w_ + c)];
        if (std::any_of(here.begin(), here.end(), [&](const Solid& o) { return o.z0 <= z && std::max(o.z1, o.z0) > z - 4 && o.z0 >= s.z - 4 && (o.z0 > s.z + 4 || o.z1 > s.z + 8); })) return false;
    }
    return true;
}

DistrictNav::Reach DistrictNav::reach(const NavSpot& start, const std::set<int>& opened, bool use, bool strict) const {
    Reach r;
    const Names name{data_};
    r.opened_in.assign(barriers_.size(), -1);
    r.opened_by.assign(barriers_.size(), -1);
    for (std::size_t b = 0; b < barriers_.size(); ++b) {
        if ((barriers_[b].automatic && !strict) || opened.count(static_cast<int>(b))) r.opened_in[b] = 0;
    }
    const std::size_t cells = solids_.size();
    std::vector<std::vector<std::pair<std::uint8_t, int>>> at(cells);
    if (cells == 0) return r;
    std::deque<int> queue;
    std::vector<int> waiting;  // spots reached, but across a shut barrier
    std::vector<std::uint8_t> waits;
    int turn = 0;
    const auto add = [&](int c, int rr, int z, int from) {
        auto& here = at[static_cast<std::size_t>(rr * w_ + c)];
        for (const auto& [hz, id] : here) if (hz == z) return;
        const int id = static_cast<int>(r.spots.size());
        here.push_back({static_cast<std::uint8_t>(z), id});
        r.spots.push_back({(c + c0_) * kCell + 15, (rr + r0_) * kCell + 15, z});
        r.steps.push_back(from < 0 ? 0 : r.steps[static_cast<std::size_t>(from)] + 1);
        r.from.push_back(from);
        r.turn.push_back(turn);
        bool shut = false;
        for (int b : across(r.spots.back())) shut = shut || r.opened_in[static_cast<std::size_t>(b)] < 0;
        waits.push_back(shut);
        if (shut) waiting.push_back(id);
        else queue.push_back(id);
    };
    add(start.x / kCell - c0_, start.y / kCell - r0_, start.z, -1);
    for (;;) {
        while (!queue.empty()) {
            const int id = queue.front();
            queue.pop_front();
            const NavSpot s = r.spots[static_cast<std::size_t>(id)];
            const int c = s.x / kCell - c0_, rr = s.y / kCell - r0_;
            constexpr int kDirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
            for (const auto& d : kDirs) {
                const int z = step(c, rr, s.z, d[0], d[1]);
                if (z >= 0) add(c + d[0], rr + d[1], z, id);
            }
            for (const Lift& l : lifts_) {
                if (s.x - 47 < l.x0 || s.x >= l.x1 || s.y - 47 < l.y0 || s.y >= l.y1) continue;
                for (int end : {0, 1}) {
                    if (s.z == l.z[end] && !blocked(c, rr, l.z[1 - end])) add(c, rr, l.z[1 - end], id);
                }
            }
        }
        r.index.clear();
        for (std::size_t k = 0; k < r.spots.size(); ++k) if (!waits[k]) r.index.push_back({key_of(r.spots[k]), static_cast<int>(k)});
        std::sort(r.index.begin(), r.index.end());
        // What the player can use now opens what it opens.
        ++turn;
        bool more = false;
        for (std::size_t b = 0; b < barriers_.size(); ++b) {
            if (!use || r.opened_in[b] >= 0) continue;
            for (std::size_t k : barriers_[b].controls) {
                if (!touches(r, k)) continue;
                if (starts(name(items_[k].shape), "CARD_")) {
                    bool card = false;
                    for (std::size_t q = 0; q < items_.size() && !card; ++q) {
                        card = items_[q].shape == 0x111 && items_[q].quality_low() == items_[k].quality_low() && touches(r, q);
                    }
                    if (!card) continue;
                }
                r.opened_in[b] = turn;
                r.opened_by[b] = static_cast<int>(k);
                more = true;
                break;
            }
        }
        if (!more) break;
        std::vector<int> still;
        for (int id : waiting) {
            bool shut = false;
            for (int b : across(r.spots[static_cast<std::size_t>(id)])) shut = shut || r.opened_in[static_cast<std::size_t>(b)] < 0;
            if (shut) still.push_back(id);
            else waits[static_cast<std::size_t>(id)] = 0, r.turn[static_cast<std::size_t>(id)] = turn, queue.push_back(id);
        }
        waiting = std::move(still);
    }
    return r;
}

}  // namespace crusader::editor::gen
