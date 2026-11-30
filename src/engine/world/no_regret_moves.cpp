#include "engine/world/no_regret_moves.hpp"

#include "core/flex.hpp"

#include <map>
#include <set>
#include <utility>

namespace crusader {

namespace {

// The same picture at the same place (pixel by pixel: the RLE may differ).
// @orig none: port addition (GitHub issue #25)
bool same_frame(const ShapeFrame& a, const ShapeFrame& b) {
    if (a.width != b.width || a.height != b.height || a.xoff != b.xoff || a.yoff != b.yoff) return false;
    for (int y = 0; y < a.height; ++y) {
        for (int x = 0; x < a.width; ++x) {
            if (a.pixel(x, y) != b.pixel(x, y)) return false;
        }
    }
    return true;
}

constexpr std::uint16_t kMoves[] = {NoRegretMoves::kFrontRoll, NoRegretMoves::kStepForward, NoRegretMoves::kStepBack,
                                    NoRegretMoves::kStepLeft, NoRegretMoves::kStepRight};

}  // namespace

// @orig none: port addition (GitHub issue #25)
bool NoRegretMoves::install(NoRegretFiles files, ShapeCache& shapes, const AnimDat& anims,
                            const WeaponOverlay& overlay) {
    if (installed_) return true;
    try {
        const AnimDat regret = AnimDat::parse(files.anim_dat);
        const FlexArchive regret_overlay = FlexArchive::from_bytes(std::move(files.weapon_overlay), "WPNOVLAY.DAT");
        silencer_ = std::move(files.silencer);
        const Shape regret_shape = Shape::parse(silencer_, ShapeLayout::World);
        const Shape* remorse_shape = shapes.get(kSilencerShape);
        if (!remorse_shape) return false;
        const std::size_t remorse_frames = remorse_shape->frames().size();

        // The frames of the moves, and those that differ from No Remorse's.
        std::vector<Move> moves;
        std::set<std::uint16_t> used;
        for (const std::uint16_t a : kMoves) {
            const AnimAction* act = regret.action(kSilencerShape, a);
            if (!act || act->frames.empty() || a >= regret_overlay.count()) return false;
            Move m;
            m.action = a;
            m.roll = a == kFrontRoll;
            m.regret = *act;
            const auto e = regret_overlay.entry(a);
            m.regret_overlay.assign(e.begin(), e.end());
            if (const AnimAction* own = anims.action(kSilencerShape, a)) m.remorse = *own;
            m.remorse_overlay = overlay.entry(a);
            for (const AnimFrame& f : act->frames) {
                if (f.frame >= regret_shape.frames().size()) return false;
                used.insert(f.frame);
            }
            moves.push_back(std::move(m));
        }
        std::map<std::uint16_t, std::uint16_t> renumber;
        std::vector<ShapeFrame> added;
        for (const std::uint16_t f : used) {
            const ShapeFrame& theirs = regret_shape.frames()[f];
            if (f < remorse_frames && same_frame(theirs, remorse_shape->frames()[f])) continue;
            renumber[f] = static_cast<std::uint16_t>(remorse_frames + added.size());
            added.push_back(theirs);
        }
        if (remorse_frames + added.size() > 0xFFFF) return false;
        for (Move& m : moves) {
            for (AnimFrame& f : m.regret.frames) {
                if (const auto it = renumber.find(f.frame); it != renumber.end()) f.frame = it->second;
            }
        }
        if (shapes.append_frames(kSilencerShape, added) != static_cast<int>(remorse_frames)) return false;
        moves_ = std::move(moves);
        added_frames_ = added.size();
        installed_ = true;
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

// @orig none: port addition (GitHub issue #25)
void NoRegretMoves::apply(AnimDat& anims, WeaponOverlay& overlay, bool front_roll, bool crouched_steps) {
    if (!installed_) return;
    if (roll_on_ == front_roll && steps_on_ == crouched_steps) return;
    for (const Move& m : moves_) {
        const bool on = m.roll ? front_roll : crouched_steps;
        const std::optional<bool>& was = m.roll ? roll_on_ : steps_on_;
        if (was == on) continue;
        anims.set_action(kSilencerShape, m.action, on ? std::optional<AnimAction>(m.regret) : m.remorse);
        overlay.set_entry(m.action, on ? m.regret_overlay : m.remorse_overlay);
    }
    roll_on_ = front_roll;
    steps_on_ = crouched_steps;
}

// @orig none: port addition (GitHub issue #25)
bool is_no_regret_move(const World& world, ObjId actor, std::uint16_t action) {
    if (action == NoRegretMoves::kFrontRoll) {
        if (!world.front_roll()) return false;
    } else if (action == NoRegretMoves::kStepForward || action == NoRegretMoves::kStepBack ||
               action == NoRegretMoves::kStepLeft || action == NoRegretMoves::kStepRight) {
        if (!world.crouched_steps()) return false;
    } else {
        return false;
    }
    const Item* item = world.get(actor);
    return item && item->shape == NoRegretMoves::kSilencerShape;
}

}  // namespace crusader
