#pragma once
// Port addition, the ADVANCED AI option (World::advanced_ai): how an enemy
// hunts the controlled NPC, and how it fights him.
//
// The original enemy (attack.hpp) always knows where its target is and walks
// straight to it along the walls (pathfind.hpp), 12 steps at a time. With the
// option, an enemy that may move (not activities 9 and 11, not the timed 12):
//   - finds its way: a search (A*) whose every step is a test walk of the
//     engine (test_action), so it only takes the stairs, gaps and edges the
//     real walk can, and goes around what the original gets stuck on; it keeps
//     off the pools and the traps of the base (RouteSearch::find_dangers);
//   - only knows what it saw: it goes where it last saw its target (it still
//     guesses right for kScentTicks after losing sight of it), or where a hit
//     or a shot told it the target was;
//   - in sight of its target but too far below or above it to shoot, where the
//     original paces, steps back to get a shot;
//   - then searches kSearchPoints places around, the first ones the way the
//     target was going, and at last goes back where the fight found it and
//     keeps watch there, until it sees, hears or feels the target again.
// Before the fight (activity.hpp):
//   - an idle armed NPC attacks as soon as the target, in the view, is in its
//     line of fire in front of it (spot_on_screen);
//   - a shot of the target puts the armed NPCs in the view or near on the
//     alert (hear_shot): each turns to where it came from, listens, then goes
//     there and searches around.
// In sight of its target (humans only, the robots press on):
//   - farther than kFarAway, it goes under cover at once, and often again after
//     two bursts;
//   - after a burst, or a hit, it may go to the nearest place the target has no
//     line of fire to, wait there, then come out where it can shoot, not always
//     the same place: the more often the higher the difficulty. Behind a crate
//     it kneels, and only has to stand up again;
//   - between two bursts, or under fire, its weapon kept aimed (Dodge): it
//     kneels where that hides it, or steps aside out of the line of fire and
//     back; in the open it steps aside, or kneels for a moment under the shots
//     (enemy_moves.hpp);
//   - wounded (a third of its hit points left), it falls back once, farther,
//     and waits there for whoever follows.
// Several enemies after the same target fight as a group (hunters_around):
//   - one that has had the target in sight for kShoutTicks tells the others
//     where it is, and calls the armed NPCs around that were not fighting yet;
//   - each finds its way off the ways of the others, so that they come from
//     several sides, and searches where the others did not;
//   - while one holds the target under fire, another from the same side may go
//     round it (Flank), one at a time;
//   - once the fight is on, they never all hide: one goes under cover when
//     another fights.
// The original's data has tactics of the kind (COMBAT.DAT, "StepOutShootNE",
// "EggHopper1"...), never used: they step in fixed directions or run between
// markers (shape 0x6AC) that no level has, so they are not played here.
// Seeing is the original's test: a line of fire, from the combat zone, which is
// then the whole view (World::combat_rect). Firing is the original's too
// (AttackProcess::run).

#include "core/anim_dat.hpp"
#include "engine/kernel.hpp"
#include "engine/world/world.hpp"

#include <cstdint>
#include <optional>
#include <unordered_set>
#include <utility>
#include <vector>

namespace crusader {

// The way from where an NPC stands to a goal, searched a few places at a time.
// A place is where a half stride ends; the search never leaves the fast area
// (no floor is known out of it).
class RouteSearch {
public:
    struct Step {
        int dir;             // 0..15, even
        World::Point from;   // where the half stride starts
        World::Point to;     // and ends
    };
    struct Place {
        World::Point at;
        int parent;          // index of the place before, -1 for the first
        int dir;
        int cost;
        bool second_half;    // the half stride that starts there
    };

    // Within `stop_distance` of `goal` in x and y, on its floor, is there.
    // `target` (or 0) is the item at the goal: touching it is there too.
    // Two places closer than 2^grain units are the same. A negative
    // `stop_distance`: no goal, the places all around.
    RouteSearch(const World& world, const AnimDat& anims, ObjId npc, std::uint16_t action, World::Point goal,
                int stop_distance, int max_places, ObjId target = 0, int grain = 5);

    // Looks at `places` more places. True once the search is over.
    bool advance(int places);
    bool over() const { return over_; }
    bool reached() const { return reached_ >= 0; }
    // The steps to the goal, or to the nearest place to it when it was not
    // reached. Empty when the NPC is already there.
    std::vector<Step> route() const { return route_to(reached() ? reached_ : nearest_); }
    std::vector<Step> route_to(int place) const;
    const std::vector<Place>& places() const { return places_; }
    // Whether `p` is in something deadly (find_dangers).
    bool deadly(const World::Point& p) const { return danger_at(p) < 0; }
    // The ways of the others, to be called before the search starts: walking
    // along them costs more, except near the goal.
    void keep_off(const std::vector<World::Point>& ways);
    // Whether `p` is in something that hurts, deadly or not.
    bool dangerous(const World::Point& p) const { return danger_at(p) != 0; }

private:
    // A thing of the level that hurts whoever walks there.
    struct Danger {
        int x0, y0, z0, x1, y1, z1;
        bool deadly;  // never walked on; else only when there is no other way
    };
    void find_dangers();
    // The cost of standing at `p`, -1 for never.
    int danger_at(const World::Point& p) const;
    int remaining(const World::Point& p) const;
    bool there(const World::Point& p) const;
    void push(int place);

    const World& world_;
    const AnimDat& anims_;
    ObjId npc_;
    std::uint16_t action_;
    World::Point goal_;
    int stop_distance_, max_places_, grain_;
    ObjId target_;
    int half_x_ = 0, half_y_ = 0;  // the NPC's footprint, in units
    std::vector<Danger> dangers_;
    std::unordered_set<std::uint64_t> crowded_;  // cells the others walk through
    std::vector<Place> places_;
    std::vector<std::pair<int, int>> open_;  // a heap of (estimated length, place)
    std::unordered_set<std::uint64_t> seen_;
    int reached_ = -1, nearest_ = 0, nearest_left_ = 0, looked_at_ = 0;
    bool over_ = false;
};

// True when `npc`, in the combat zone, has a line of fire to `target`.
bool sees_target(const World& world, const AnimDat& anims, ObjId npc, ObjId target);

// Whether `npc`, standing or kneeling at `at`, and its target standing at
// `target_at` have a line of fire. `to_shoot`: from its muzzle only; else from
// its chest too, as what sticks out can be hit.
bool in_line_of_fire(const World& world, const AnimDat& anims, ObjId npc, const World::Point& at,
                     const World::Point& target_at, bool kneeling, bool to_shoot);

// Walks `npc` along a searched route. It takes the place of the original's
// path finder: its type, and the one-per-NPC bit (record +0x59 bit 5).
class HuntWalk : public Process {
public:
    // What it ends with (Process::wake_result of the one waiting for it).
    enum Result : std::uint32_t {
        kBlocked = 0,  // no way, or something stands in it
        kArrived = 1,  // at the goal, or as near as the NPC can go
        kStopped = 2,  // after `max_steps`
        kSaw = 3,      // the target came in sight
    };
    enum class Aim : std::uint8_t {
        Reach,    // to `goal`
        Explore,  // to the best place to search around `goal`, far from those
                  // `searched`, rather the way of (heading_x, heading_y)
        Cover,    // to a near place out of the line of fire of a target at `goal`
        Retreat,  // the same, as far from it as can be
        Expose,   // to a near place with a line of fire to a target at `goal`
        Flank,    // the same, on another side of it than the others that see it
    };
    struct Order {
        Aim aim = Aim::Reach;
        World::Point goal{};
        int max_steps = 0;       // 0: no limit
        std::vector<World::Point> searched;
        int heading_x = 0, heading_y = 0;
        bool stop_on_sight = true;
    };

    HuntWalk(World& world, const AnimDat& anims, ObjId npc, Order order);

protected:
    void run() override;
    void on_terminate() override;

private:
    void plan();
    int best_place_to_search() const;
    // Cover, Retreat and Expose: the places worth a look, best first, then
    // the first of them that will do, a few lines of fire at a time (-1: none).
    void sort_candidates();
    bool find_candidate();
    bool exposed(const World::Point& at) const;
    // Out of the line of fire there, if need be on its knees.
    bool hidden(const World::Point& at) const;
    // Where the others stand or go to, and those of them that fire at the target.
    void look_at_others();

    World& world_;
    const AnimDat& anims_;
    Order order_;
    std::optional<RouteSearch> search_;  // from the first slice the NPC is idle
    std::vector<RouteSearch::Step> route_;
    std::size_t next_ = 0;
    std::vector<int> candidates_;  // places of search_
    std::size_t tried_ = 0;
    std::vector<World::Point> others_, firing_;
    bool sorted_ = false;
    int chosen_ = -1;
    int steps_ = 0, plans_ = 1;
    bool planned_ = false;
};

// Starts a HuntWalk, ending the walk the NPC may be on. Returns its pid.
Pid hunt_walk(Kernel& kernel, World& world, const AnimDat& anims, ObjId npc, HuntWalk::Order order);

// What an enemy knows of its target (AttackProcess).
struct Hunt {
    static constexpr std::uint32_t kReactionTicks = 45;  // before it moves after the target it lost
    static constexpr std::uint32_t kScentTicks = 150;    // it still knows where the target is
    static constexpr int kChaseSteps = 4;                // half strides before it thinks again
    static constexpr int kSearchPoints = 5;
    static constexpr std::uint32_t kHideTicks = 45;      // at least, and up to kHideMore more
    static constexpr int kHideMore = 60;
    static constexpr std::uint32_t kAmbushTicks = 180;   // after falling back
    static constexpr int kAmbushMore = 120;
    static constexpr int kCoverTries = 4;
    static constexpr std::uint32_t kShoutTicks = 40;     // in sight before it tells the others
    static constexpr std::uint32_t kShoutAgain = 60;
    static constexpr int kShoutRadius = 0x300;           // heard by those that fight already
    static constexpr int kCallRadius = 0x200;            // and by those that do not
    static constexpr std::uint32_t kPinTicks = 90;       // it fires at the target: seen that lately
    static constexpr std::uint32_t kFlankAgain = 480;
    static constexpr int kFarAway = 0x140;               // it fights from cover beyond
    static constexpr int kFarCoverChance = 60;           // there, after a burst,
    static constexpr int kFarBursts = 2;                 // from this one on
    static constexpr std::uint32_t kListenTicks = 20;    // on the alert, before it goes and looks
    static constexpr int kListenMore = 40;
    static constexpr std::uint32_t kWayTicks = 240;      // how long its way counts for the others

    static constexpr std::uint32_t kLowTicks = 30;       // kneeling or aside, out of the line of fire,
    static constexpr int kLowMore = 40;
    static constexpr std::uint32_t kDuckTicks = 25;      // and kneeling in the open
    static constexpr int kDuckMore = 25;
    static constexpr std::uint32_t kDodgeAgain = 60;     // between two dodges that no burst of its own parts
    static constexpr int kDodgeMore = 60;
    static constexpr int kHiddenDodgeChance = 45;        // when it can hide on the spot,
    static constexpr int kStayChance = 65;               // or else it stays there

    enum class Stage : std::uint8_t { Chase, Search, Return, Watch, Cover, Hide, Peek, Flank, Low, Aside };

    bool started = false;
    Stage stage = Stage::Chase;
    World::Point home{};              // where the fight found it
    World::Point known{};             // where it thinks the target is
    std::uint32_t seen_at = 0;        // when it last saw it, 0: never, it only heard it
    bool startled = false;            // a noise it has not turned to yet
    bool fresh = true;                // the target was not in sight in this fight yet
    World::Point sample{};            // an earlier place of the target,
    std::uint32_t sample_at = 0;      // at least half a second older
    int heading_x = 0, heading_y = 0; // the way it was going
    std::vector<World::Point> searched;
    int blocked = 0;                  // walks blocked in a row
    bool walking = false;             // the process wakes from a HuntWalk
    World::Point goal{};              // the last chase's,
    bool went = false;                // which ended there, or as near as it could
    int full_hp = 0;                  // the most hit points it had
    bool fell_back = false;           // it only does once
    std::uint32_t decided_at = 0;     // when it last thought of taking cover
    std::uint32_t next_cover = 0;     // not before
    std::uint32_t burst_seen = 0;     // the last burst counted
    int bursts = 0;                   // fired since it last took cover
    std::uint32_t no_cover_until = 0; // there was nowhere to hide
    std::uint32_t hidden_at = 0, hide_until = 0;
    bool retreating = false;          // the cover it goes to is the fall back's
    int cover_tries = 0;              // walks to it that a hit cut short
    int covers = 0;                   // how many times it took cover (tests)
    std::uint32_t sight_since = 0;    // in sight without a break since, 0: not in sight
    std::uint32_t next_shout = 0;
    std::uint32_t flank_decided = 0, next_flank = 0;
    int flank_tries = 0, flanks = 0;  // as for the cover
    std::uint32_t dodge_decided = 0, next_dodge = 0;
    std::uint32_t under_fire = 0;     // the target's last shot its way
    int side = 0;                     // the step aside: 1 right, -1 left,
    int aside_dir = 0;                // facing that way, from there
    World::Point aside_from{};
    bool aside_hidden = false;        // it waits there, and steps back
    bool stepping = false;            // the process wakes from the steps
    int kneels = 0, side_steps = 0;   // how many times (tests)
    std::vector<World::Point> way;    // its last walk, kept for the others
    std::uint32_t way_at = 0;

    // The target is known to be at `at`.
    void learn(const World::Point& at, std::uint32_t now);
    // It fights with the target in sight.
    bool pins(std::uint32_t now) const {
        return (stage == Stage::Chase || stage == Stage::Low || stage == Stage::Aside) && seen_at != 0 &&
               now <= seen_at + kPinTicks;
    }
    bool hiding() const { return stage == Stage::Cover || stage == Stage::Hide || stage == Stage::Peek; }
};

class AttackProcess;
// The other enemies that hunt the same target near `npc`.
std::vector<const AttackProcess*> hunters_around(const Kernel& kernel, const World& world, ObjId npc);
// True when, seen from `target`, `a` and `b` are on the same side (within 45 degrees).
bool same_side(const World::Point& target, const World::Point& a, const World::Point& b);

}  // namespace crusader
