// Items, maps and item intrinsics on synthetic worlds (no game data).
#include "core/language.hpp"
#include "core/shape.hpp"
#include "core/typeflags.hpp"
#include "core/xform.hpp"
#include "engine/audio/audio.hpp"
#include "engine/kernel.hpp"
#include "engine/usecode/item_intrinsics.hpp"
#include "engine/usecode/uc_machine.hpp"
#include "engine/usecode/uc_process.hpp"
#include "engine/usecode/world_intrinsics.hpp"
#include "engine/world/actor_anim.hpp"
#include "engine/world/attack.hpp"
#include "engine/world/casings.hpp"
#include "engine/world/ceiling_lights.hpp"
#include "engine/world/christmas_rockets.hpp"
#include "engine/world/christmas_snow.hpp"
#include "engine/world/christmas_trees.hpp"
#include "engine/world/collision.hpp"
#include "engine/world/damage_marks.hpp"
#include "engine/world/gravity.hpp"
#include "engine/world/lighting.hpp"
#include "engine/world/pathfind.hpp"
#include "engine/world/projectile.hpp"
#include "engine/world/rail_beam.hpp"
#include "engine/world/render.hpp"
#include "engine/world/world.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <optional>
#include <set>
#include <tuple>
#include <filesystem>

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

void test_typeflag_decode() {
    // family 6 (container): byte1 high nibble 6, byte2 bit0 0; footpad 3x4x4;
    // weight 7, volume 9; NPC flag.
    const std::uint8_t rec[9] = {0x03, 0x61, 0x60, 0x10, 0x02, 0x00, 0x20, 7, 9};
    const ShapeInfo s = ShapeInfo::decode(rec);
    CHECK(s.is(ShapeInfo::kFixed) && s.is(ShapeInfo::kSolid) && s.is(ShapeInfo::kDraw));
    CHECK(s.family == 6);
    CHECK(s.footpad_x == 3 && s.footpad_y == 4 && s.footpad_z == 4);
    CHECK(s.is(ShapeInfo::kNpc));
    CHECK(s.weight == 7 && s.volume == 9);
}

void test_world_ids() {
    World w;
    auto& a = w.add(Item{});
    auto& b = w.add(Item{});
    CHECK(a.id == kFirstItemId && b.id == kFirstItemId + 1);
    w.destroy(kFirstItemId);
    CHECK(w.add(Item{}).id == kFirstItemId);
}

// Runs `code` as event 0 of class 0 on `item`, returns the process result.
std::uint32_t run_on_item(World& w, ObjId item, const std::vector<std::uint8_t>& code) {
    const auto file = UsecodeFile::from_classes({UsecodeFile::make_class({1}, code)});
    Kernel k;
    UCMachine m(k, file);
    register_item_intrinsics(m, w);
    std::uint32_t result = 0xDEADBEEF;
    struct Watcher : Process {
        std::uint32_t& out;
        explicit Watcher(std::uint32_t& o) : out(o) {}
        void run() override { out = wake_result(); terminate(); }
    };
    const Pid pid = m.start_event(0, 0, item);
    auto watcher = std::make_unique<Watcher>(result);
    Watcher& ref = *watcher;
    k.add(std::move(watcher));
    ref.wait_for(pid);
    for (int i = 0; i < 10 && k.process_count(); ++i) k.run_slice();
    CHECK(m.faults().empty());
    return result;
}

// Item::I_cast passes its value to usecode event 0x11 (10A8:2F3E). The event
// body stores the argument it receives in the item's quality (I_setQ, 0x0F5).
void test_item_cast_argument() {
    World w;
    Item it;
    it.shape = 0x123;
    const ObjId id = w.add(it).id;

    // Caller (event 0): push 0x1234; push this; cast(this, 0x1234); add_sp 6;
    // ret.
    const std::vector<std::uint8_t> caller = {0x0B, 0x34, 0x12, 0x40, 0x06, 0x0F,
                                              0x06, 0xE8, 0x00, 0x6E, 0xFA, 0x50};
    // Event 0x11: push word bp+0x0A (the cast value); push this; setQ(this,
    // value); add_sp 6; ret.
    const std::vector<std::uint8_t> handler = {0x3F, 0x0A, 0x40, 0x06, 0x0F,
                                               0x06, 0xF5, 0x00, 0x6E, 0xFA, 0x50};
    std::vector<std::uint32_t> offsets(0x12, 0);
    offsets[0] = 1;
    offsets[0x11] = 1 + static_cast<std::uint32_t>(caller.size());
    std::vector<std::uint8_t> code(caller);
    code.insert(code.end(), handler.begin(), handler.end());

    // The item's usecode class is its shape (0x123).
    std::vector<std::vector<std::uint8_t>> classes(0x124);
    classes[0x123] = UsecodeFile::make_class(offsets, code);
    const auto file = UsecodeFile::from_classes(std::move(classes));
    Kernel k;
    UCMachine m(k, file);
    register_item_intrinsics(m, w);
    const Pid pid = m.start_event(0x123, 0, id);
    for (int i = 0; i < 10 && k.get(pid); ++i) k.run_slice();
    for (int i = 0; i < 10; ++i) k.run_slice();  // the cast event it spawned
    CHECK(m.faults().empty());
    CHECK(w.get(id) != nullptr && w.get(id)->quality == 0x1234);
}

// Ultima8Engine::I_setAvatarInStasis (10F0:3696): setting stasis on a living
// player who is in combat takes him out of it (NPC_10f0_32a0).
void test_stasis_leaves_combat() {
    constexpr std::size_t table = AnimDat::kShapes * 4, action = table + AnimDat::kActions * 4;
    std::vector<std::uint8_t> bytes(action + 4 + 8 * 4 * 8);
    auto u32 = [&](std::size_t at, std::size_t value) {
        for (int k = 0; k < 4; ++k) bytes[at + k] = static_cast<std::uint8_t>(value >> (k * 8));
    };
    u32(4, table);
    u32(table + 4, action);
    bytes[action] = 4;
    const AnimDat anims = AnimDat::parse(bytes);

    World w;
    Item player;
    player.id = 1;
    player.shape = 1;
    w.add_with_id(player);
    w.npc_record(1)[npc::kCombatFlags] = 0x08;
    CHECK(in_combat(w, 1));

    // setAvatarInStasis(1)
    const std::vector<std::uint8_t> code = {0x0B, 0x01, 0x00, 0x0F, 0x02, 0x0C, 0x00, 0x6E, 0xFE, 0x50};
    const auto file = UsecodeFile::from_classes({UsecodeFile::make_class({1}, code)});
    Kernel k;
    UCMachine m(k, file);
    register_world_intrinsics(m, w, &anims);
    const Pid pid = m.start_event(0, 0, 1);
    for (int i = 0; i < 10 && k.get(pid); ++i) k.run_slice();
    CHECK(m.faults().empty());
    CHECK(w.state.avatar_in_stasis);
    CHECK(!in_combat(w, 1));
}

void test_item_intrinsics() {
    World w;
    Item it;
    it.shape = 0x123;
    it.frame = 4;
    it.quality = 0x1234;
    it.flags = 0x00F0;
    const ObjId id = w.add(it).id;

    // push_dword bp 6 (this); calli 4, 0x001 (getFrame); add_sp 4;
    // push_retval; word_to_dword; pop_res; ret
    CHECK(run_on_item(w, id, {0x40, 0x06, 0x0F, 0x04, 0x01, 0x00, 0x6E, 0xFC, 0x5E, 0x60, 0x08, 0x50}) == 4);

    // setFrame(this, 9): push 9; push this; calli 6, 0x002; add_sp 6; ret
    run_on_item(w, id, {0x0A, 0x09, 0x40, 0x06, 0x0F, 0x06, 0x02, 0x00, 0x6E, 0xFA, 0x50});
    CHECK(w.get(id)->frame == 9);

    // getQHi -> 0x12, getQLo -> 0x34
    CHECK(run_on_item(w, id, {0x40, 0x06, 0x0F, 0x04, 0x26, 0x00, 0x6E, 0xFC, 0x5E, 0x60, 0x08, 0x50}) == 0x12);
    CHECK(run_on_item(w, id, {0x40, 0x06, 0x0F, 0x04, 0x10, 0x00, 0x6E, 0xFC, 0x5E, 0x60, 0x08, 0x50}) == 0x34);

    // andStatus(this, 0x0030) then getStatus
    run_on_item(w, id, {0x0A, 0x30, 0x40, 0x06, 0x0F, 0x06, 0x1A, 0x00, 0x6E, 0xFA, 0x50});
    CHECK(w.get(id)->flags == 0x0030);

    // destroy(this)
    run_on_item(w, id, {0x40, 0x06, 0x0F, 0x04, 0x0A, 0x00, 0x6E, 0xFC, 0x50});
    CHECK(w.get(id) == nullptr);

    // getShape (0x016) still reads the free slot's shape (10A8:068F).
    CHECK(run_on_item(w, id, {0x40, 0x06, 0x0F, 0x04, 0x16, 0x00, 0x6E, 0xFC, 0x5E, 0x60, 0x08, 0x50}) == 0x123);
}

// Typeflags with a container (shape 6, family 6, footpad 2x3x4) and a
// family-7 shape 7; other shapes are plain.
std::vector<ShapeInfo> test_typeflags() {
    std::vector<ShapeInfo> tf(16);
    tf[6].family = 6;
    tf[6].footpad_x = 2;
    tf[6].footpad_y = 3;
    tf[6].footpad_z = 4;
    tf[7].family = 7;
    return tf;
}

// No free NPC slot: create_npc takes the slot of an NPC outside the fast
// area, which must have status bit 0x0002 for the French executable; the US
// one takes any.
void test_create_npc_reuses_a_slot() {
    const auto fill = [](World& w) {
        for (ObjId id = 2; id < kNpcSlots; ++id) {
            Item npc;
            npc.id = id;
            npc.shape = 0x3A0;
            npc.flags = id == 2 ? kItemFastArea : 0;  // NPC 2 is in the fast area
            w.add_with_id(npc);
        }
    };
    {
        World w(test_typeflags());
        fill(w);
        CHECK(w.create_npc(0x3A1, 0) == 0);  // none has the bit
        w.get(9)->flags |= 0x0002;
        CHECK(w.create_npc(0x3A1, 0) == 9 && w.get(9)->shape == 0x3A1);
    }
    set_text_language(Language::English);
    {
        World w(test_typeflags());
        fill(w);
        CHECK(w.create_npc(0x3A1, 0) == 3 && w.get(3)->shape == 0x3A1);
    }
    set_text_language(Language::French);
}

void test_created_npc_teleport() {
    // Mission 2 creates an NPC, aligns it with the teleporter, then destroys
    // it. Its map must agree with the grid from birth; otherwise teleport
    // skips unlinking and leaves a freed id in the cell. Also cover leaving
    // the map, returning, and reusing the freed slot.
    World w(test_typeflags());
    w.load_map(3);
    w.set_camera(5000, 5000, 0);
    for (int reuse = 0; reuse < 2; ++reuse) {
        const ObjId npc = w.create_npc(3, 0);
        w.pop_to_coords(5000, 5000, 0);
        CHECK(w.get(npc)->map_number == 3 && w.cells_consistent());
        w.teleport(npc, 5500, 5000, 0, 3);
        CHECK(w.cells_consistent());
        w.teleport(npc, 5510, 5010, 0, 0);
        CHECK(w.get(npc)->off_map && w.cells_consistent());
        CHECK(w.cell(5500 >> World::kCellShift, 5000 >> World::kCellShift).empty());
        w.teleport(npc, 0, 0, 0, 3);
        CHECK(!w.get(npc)->off_map && w.cells_consistent());
        w.destroy(npc);
        CHECK(!w.get(npc) && w.cells_consistent());
    }
}

// Issue #45: an NPC whose map number is not the current map's (usecode
// I_setMapNum, REB_EGG's hidden rebels) is teleported out of its cell
// without being unlinked, as in the original. Destroyed, it must leave its
// cell all the same; otherwise its slot, reused by an NPC on the pending
// stack, headed the cell's saved chain, and the load dropped the whole cell
// out of every chain: walls of map 19 then stood in map 25.
void test_stale_npc_cell_chain() {
    World w(test_typeflags());
    w.load_map(3);
    w.set_camera(5000, 5000, 0);
    for (int i = 0; i < 3; ++i) {
        Item wall;
        wall.shape = 0x30;
        wall.x = 4900 + 32 * i;
        wall.y = 4900;
        w.add(std::move(wall));
    }
    const int cx = 5000 >> World::kCellShift, cy = 4900 >> World::kCellShift;
    const ObjId npc = w.create_npc(3, 0);
    w.pop_to_coords(5000, 4950, 0);
    CHECK(w.cell(cx, cy).size() == 4 && w.cell(cx, cy).front() == npc);
    w.get(npc)->map_number = 0;
    w.teleport(npc, 0, 0, 0, 0);
    w.destroy(npc);
    CHECK(w.cell(cx, cy).size() == 3 && w.cells_consistent());
    const ObjId reused = w.create_npc(3, 0);  // on the pending stack
    CHECK(reused == npc && w.cells_consistent());

    const auto path = std::filesystem::temp_directory_path() / "crusader_stale_npc.flx";
    FlexWriter out(2);
    out.add(0, w.saved_item_table());
    out.add(1, w.saved_item_lists());
    out.write(path);
    World loaded(test_typeflags());
    loaded.load_saved_items(FlexArchive::open(path));
    std::filesystem::remove(path);
    std::printf("stale NPC: %zu items in the cell after reloading\n", loaded.cell(cx, cy).size());
    CHECK(loaded.cell(cx, cy).size() == 3 && loaded.cells_consistent());
}

void test_pending_stack() {
    World w(test_typeflags());
    // DAMAGE.FLX layout: shape 3 has 50 hit points; absent entries give 1.
    std::vector<std::uint8_t> damage(16 * 6);
    damage[3 * 6] = 1;
    damage[3 * 6 + 5] = 50;
    w.set_damage_table(damage);

    CHECK(w.create(0x800, 0) == 0);
    const ObjId a = w.create(3, 2);
    CHECK(a != 0 && w.pending_top() == a);
    CHECK(w.get(a)->flags & kItemEthereal);
    CHECK(w.get(a)->hit_points == 50);
    CHECK(w.pop_to_coords(100, 200, 300) == a);
    CHECK(w.pending_count() == 0);
    CHECK(w.get(a)->x == 100 && w.get(a)->y == 200 && w.get(a)->z == 250);  // z capped
    CHECK(!(w.get(a)->flags & kItemEthereal));

    // Conveyor passengers are pushed before their successful legal move.
    // Finishing it must put the passenger back, leaving older pending items.
    const ObjId waiting = w.create(5, 0);
    w.push(a);
    SweepResult moved;
    moved.end = {120, 220, 24};
    finish_move(w, a, moved);
    CHECK(w.get(a)->x == 120 && w.get(a)->y == 220 && w.get(a)->z == 24);
    CHECK(!(w.get(a)->flags & kItemEthereal));
    CHECK(w.pending_count() == 1 && w.pending_top() == waiting && w.cells_consistent());
    // An ethereal item below the top must not pop a different item.
    w.push(a);
    w.move_item(waiting, 300, 400, 0);
    CHECK(w.pending_count() == 2 && w.pending_top() == a);
    CHECK(w.pop() == a);
    w.destroy(waiting);

    Item box;
    box.shape = 6;
    box.x = 1000;
    box.y = 2000;
    box.z = 16;
    const ObjId c = w.add(box).id;
    const ObjId b = w.create(4, 0);
    CHECK(w.get(b)->hit_points == 1);
    w.push(a);
    CHECK(w.pending_count() == 2 && w.pending_top() == a);
    CHECK(w.pop_to_container(c) == a);
    CHECK(w.pop_to_container(c) == b);  // goes first
    CHECK((w.get(c)->contents == std::vector<ObjId>{b, a}));
    CHECK(w.get(a)->parent == c && w.get(a)->x == c && (w.get(a)->flags & kItemContained));
    const auto loc = w.location(*w.get(a));
    CHECK(loc.x == 1000 && loc.y == 2000 && loc.z == 16);

    // push/pop puts a contained item back into its container.
    w.push(b);
    CHECK(w.get(c)->contents == std::vector<ObjId>{a});
    CHECK(w.pop() == b);
    CHECK((w.get(c)->contents == std::vector<ObjId>{b, a}));
    w.push(b);
    CHECK(w.pop_to_end(c) == b);
    CHECK((w.get(c)->contents == std::vector<ObjId>{a, b}));

    // Not a container: popped where it is.
    const ObjId d = w.create(5, 0);
    CHECK(w.pop_to_container(a) == d);
    CHECK(w.get(d)->parent == 0 && w.get(d)->x == 1000 && w.get(d)->z == 16);

    // Destroying a pending item removes it from the stack.
    const ObjId e = w.create(5, 0);
    w.destroy(e);
    CHECK(w.pending_count() == 0 && w.pop() == 0);
}

void test_position_intrinsics() {
    World w(test_typeflags());
    Item box;
    box.shape = 6;
    box.x = 1000;
    box.y = 2000;
    box.z = 16;
    const ObjId c = w.add(box).id;
    const ObjId a = w.create(5, 0);
    w.pop_to_container(c);
    // push this; calli 4, n; add_sp 4; push_retval; word_to_dword; pop_res; ret
    auto get = [&](ObjId id, std::uint16_t n) {
        return run_on_item(w, id, {0x40, 0x06, 0x0F, 0x04, static_cast<std::uint8_t>(n),
                                   static_cast<std::uint8_t>(n >> 8), 0x6E, 0xFC, 0x5E, 0x60, 0x08, 0x50});
    };
    CHECK(get(a, 0x013) == 1000 && get(a, 0x014) == 2000 && get(a, 0x009) == 16);  // outermost container
    CHECK(get(c, 0x120) == 1000 - 16);  // getCX: x - footpad_x * 8
    CHECK(get(c, 0x11E) == 2000 - 24);  // getCY
    CHECK(get(c, 0x11F) == 16 + 16);    // getCZ: z + footpad_z * 4
}

void test_fast_area() {
    // Camera in cell (10, 4): s = 14, d = 6.
    const FastArea area = FastArea::around(10 * 512 + 100, 4 * 512 + 7);
    CHECK((area == FastArea{9, 19, 3, 9}));
    CHECK(area.contains_cell(10, 4) && area.contains_cell(13, 4) && area.contains_cell(10, 1));
    CHECK(!area.contains_cell(16, 4) && !area.contains_cell(10, 0) && !area.contains_cell(-1, 0));

    std::vector<ShapeInfo> tf = test_typeflags();
    tf[8].flags = ShapeInfo::kNoisy;  // has fast-area usecode events
    World w(tf);
    std::vector<std::pair<ObjId, std::uint16_t>> events;
    std::vector<ObjId> failed;
    WorldHooks hooks;
    hooks.start_event = [&](ObjId id, std::uint16_t ev) -> std::uint16_t {
        events.emplace_back(id, ev);
        return 0;
    };
    hooks.fail_processes = [&](ObjId id) { failed.push_back(id); };
    w.set_hooks(hooks);
    auto place = [&](std::uint16_t shape, std::int32_t cx, std::int32_t cy, std::uint16_t flags = 0) {
        Item i;
        i.shape = shape;
        i.x = cx * 512 + 10;
        i.y = cy * 512 + 10;
        i.flags = flags;
        return w.add(i).id;
    };
    const ObjId near_item = place(8, 10, 4);
    const ObjId plain = place(5, 11, 4);
    const ObjId far_item = place(8, 30, 4);
    const ObjId disposable = place(5, 10, 4, kItemDisposable);

    w.update_fast_area(10 * 512, 4 * 512);
    CHECK(w.get(near_item)->flags & kItemFastArea);
    CHECK(w.get(plain)->flags & kItemFastArea);
    CHECK(!(w.get(far_item)->flags & kItemFastArea));
    CHECK(!(w.get(disposable)->flags & kItemFastArea));  // glob items never enter
    CHECK((events == std::vector<std::pair<ObjId, std::uint16_t>>{{near_item, std::uint16_t{0x0F}}}));

    // Moving far away: items leave, disposable ones are destroyed.
    events.clear();
    w.update_fast_area(30 * 512, 4 * 512);
    CHECK(!(w.get(near_item)->flags & kItemFastArea) && !(w.get(plain)->flags & kItemFastArea));
    CHECK(w.get(disposable) == nullptr);
    CHECK(w.get(far_item)->flags & kItemFastArea);
    CHECK(std::ranges::count(failed, near_item) == 1 && std::ranges::count(failed, plain) == 1);
    // Item_forget: the destroyed glob item's processes end with it; the next
    // item created takes its slot and must not inherit them.
    CHECK(std::ranges::count(failed, disposable) == 1);
    CHECK(std::ranges::count(events, std::pair<ObjId, std::uint16_t>{near_item, std::uint16_t{0x10}}) == 1);
    CHECK(std::ranges::count(events, std::pair<ObjId, std::uint16_t>{far_item, std::uint16_t{0x0F}}) == 1);

    // Popping into the fast area enters it.
    const ObjId created = w.create(5, 0);
    w.pop_to_coords(30 * 512, 4 * 512, 0);
    CHECK(w.get(created)->flags & kItemFastArea);

    // Native resolution: a 1146 x 600 view (21:9 at x3, taller too) shows
    // 253 more pixels on each side and 60 above and below: one more cell of d
    // and one of s, so items there are active before they come into view.
    const ObjId wide = place(5, 34, 4);  // camera cell (30, 4): d + 4
    CHECK(!(w.get(wide)->flags & kItemFastArea));
    w.state.camera_x = 30 * 512;
    w.state.camera_y = 4 * 512;
    w.set_view_size(1146, 600);
    CHECK((w.fast_area() == FastArea::around(30 * 512, 4 * 512, 6, 4)));
    CHECK(w.get(wide)->flags & kItemFastArea);
    // Back to 640 x 480: the original area.
    w.set_view_size(640, 480);
    CHECK((w.fast_area() == FastArea::around(30 * 512, 4 * 512)));
    CHECK(!(w.get(wide)->flags & kItemFastArea));
}

void test_item_search() {
    std::vector<ShapeInfo> tf = test_typeflags();
    tf[9].family = 3;
    World w(tf);
    auto place = [&](std::uint16_t shape, std::int32_t x, std::int32_t y, std::uint8_t frame = 0) {
        const ObjId id = w.create(shape, frame);
        w.pop_to_coords(x, y, 0);
        return id;
    };
    // Cells are 512 units: (700, 700) is in cell (1, 1).
    const ObjId centre = place(5, 700, 700);
    const ObjId a = place(9, 800, 700, 2);  // same cell as the centre
    const ObjId b = place(5, 700, 750, 3);  // same cell, popped later: chain head
    const ObjId c = place(9, 1600, 700);    // cell (3, 1)
    const ObjId d = place(9, 600, 1600);    // cell (1, 3)
    place(9, 2000, 700);                    // out of range (x > 700 + 1000)
    CHECK(w.cells_consistent());
    CHECK((std::vector<ObjId>(w.cell(1, 1).begin(), w.cell(1, 1).end()) == std::vector<ObjId>{b, a, centre}));

    // "$": everything in range, cell by cell (x inner, y outer), chain order.
    const std::uint8_t all[] = {'$'};
    CHECK((w.area_search(centre, 1000, all) == std::vector<ObjId>{b, a, centre, c, d}));
    // "@ %9 = $": shape == 9.
    const std::uint8_t shape9[] = {'@', '%', 9, 0, '=', '$'};
    CHECK((w.area_search(centre, 1000, shape9) == std::vector<ObjId>{a, c, d}));
    // ": %3 = ` %2 = & $": family 3 and frame 2.
    const std::uint8_t fam_frame[] = {':', '%', 3, 0, '=', '`', '%', 2, 0, '=', '&', '$'};
    CHECK((w.area_search(centre, 1000, fam_frame) == std::vector<ObjId>{a}));
    // "B 5 9 $": shape in {5, 9}; "! $" on true gives ~1 (still true).
    const std::uint8_t list[] = {'B', 5, 0, 9, 0, '$'};
    CHECK(w.matches_loop_script(*w.get(a), list) && w.matches_loop_script(*w.get(b), list));
    const std::uint8_t not_true[] = {0x01, '!', '$'};
    CHECK(w.matches_loop_script(*w.get(a), not_true));
    const std::uint8_t less[] = {'`', '%', 3, 0, '<', '$'};  // frame < 3
    CHECK(w.matches_loop_script(*w.get(a), less) && !w.matches_loop_script(*w.get(b), less));

    // Moving items keeps the cells right.
    w.push(a);
    CHECK(w.cells_consistent());
    w.destroy(c);
    CHECK(w.cells_consistent());
    CHECK((w.area_search(centre, 1000, all) == std::vector<ObjId>{b, centre, d}));
    // A destroyed centre: its free slot keeps its x/y, which the original
    // searches around (MISS5's egg, issue #16).
    w.destroy(centre);
    CHECK((w.area_search(centre, 1000, all) == std::vector<ObjId>{b, d}));

    // Container search: contents in order.
    Item box;
    box.shape = 6;
    box.x = 1000;
    box.y = 1000;
    const ObjId container = w.add(box).id;
    w.pop_to_container(container);  // a
    CHECK((w.container_search(container, all) == std::vector<ObjId>{a}));
}

void test_surface_search() {
    std::vector<ShapeInfo> tf = test_typeflags();
    // Shape 10: 4 x 4 footprint, 2 high (16 z units). Shape 11: 2 x 2, flat, not fixed (height 1).
    tf[10].footpad_x = 4;
    tf[10].footpad_y = 4;
    tf[10].footpad_z = 2;
    tf[11].footpad_x = 2;
    tf[11].footpad_y = 2;
    World w(tf);
    auto place = [&](std::uint16_t shape, std::int32_t x, std::int32_t y, std::int32_t z) {
        const ObjId id = w.create(shape, 0);
        w.pop_to_coords(x, y, z);
        return id;
    };
    const ObjId table = place(10, 1000, 1000, 8);       // x 937..1000, z 8..24
    const ObjId on_top = place(11, 990, 990, 24);       // rests on it
    const ObjId beside = place(11, 1100, 1000, 24);     // same height, footprint apart
    const ObjId floor = place(11, 1000, 1000, 7);       // its top (7 + 1) is the table's bottom
    const ObjId far_below = place(11, 1000, 1000, 0);
    const std::uint8_t all[] = {'$'};
    const std::uint8_t any_shape11[] = {'@', '%', 11, 0, '=', '$', 0};  // 7 bytes: not a fast path
    CHECK((w.surface_search(table, 1, all) == std::vector<ObjId>{on_top}));
    CHECK((w.surface_search(table, 2, all) == std::vector<ObjId>{floor}));
    CHECK((w.surface_search(table, 3, any_shape11) == std::vector<ObjId>{floor, on_top}));
    (void)beside;
    (void)far_below;
}

// Intrinsic `n` on item `a` with the object id `b`: push b; push this;
// calli 6, n; add_sp 6; push_retval; word_to_dword; pop_res; ret
std::uint32_t pair_intrinsic(World& w, std::uint16_t n, ObjId a, ObjId b) {
    return run_on_item(w, a, {0x0B, static_cast<std::uint8_t>(b), static_cast<std::uint8_t>(b >> 8), 0x40, 0x06, 0x0F,
                              0x06, static_cast<std::uint8_t>(n), static_cast<std::uint8_t>(n >> 8), 0x6E, 0xFA, 0x5E,
                              0x60, 0x08, 0x50});
}

// Footprint tests (Item::I_isOn and its aliases, isCompletelyOn, isCentreOn,
// overlaps): boxes x - fx*16 .. x, open intervals in x and y.
void test_footprint_intrinsics() {
    std::vector<ShapeInfo> tf = test_typeflags();
    tf[10].footpad_x = 4;  // 64 x 64, 16 high
    tf[10].footpad_y = 4;
    tf[10].footpad_z = 2;
    tf[11].footpad_x = 2;  // 32 x 32, flat
    tf[11].footpad_y = 2;
    tf[12].footpad_x = 4;  // 64 x 16, 8 high
    tf[12].footpad_y = 1;
    tf[12].footpad_z = 1;
    World w(tf);
    auto place = [&](std::uint16_t shape, std::int32_t x, std::int32_t y, std::int32_t z) {
        const ObjId id = w.create(shape, 0);
        w.pop_to_coords(x, y, z);
        return id;
    };
    auto test = [&](std::uint16_t n, ObjId a, ObjId b) { return pair_intrinsic(w, n, a, b); };
    const ObjId table = place(10, 1000, 1000, 8);    // x and y 936..1000, z 8..24
    const ObjId on_top = place(11, 990, 990, 24);    // inside, on top
    const ObjId edge = place(11, 1030, 1000, 24);    // x 998..1030: across the edge
    const ObjId touching = place(11, 1032, 1000, 24);  // x 1000..1032: only touches
    const ObjId inside = place(11, 980, 980, 10);    // within the table's height
    CHECK(test(0x046, on_top, table) == 1 && test(0x126, edge, table) == 1 && test(0x046, touching, table) == 0);
    CHECK(test(0x046, inside, table) == 0 && test(0x046, table, on_top) == 0);
    CHECK(test(0x02B, on_top, table) == 1 && test(0x02B, edge, table) == 0);
    CHECK(test(0x05A, on_top, table) == 1 && test(0x05A, edge, table) == 0);  // centre x 1014
    CHECK(test(0x0A5, table, inside) == 1 && test(0x0A5, inside, table) == 1 && test(0x0A5, table, on_top) == 0);
    // A flipped item swaps its x and y extents.
    const ObjId bar = place(12, 1000, 1300, 0);  // x 936..1000, y 1284..1300
    const ObjId flipped = place(12, 1000, 1100, 0);
    w.get(flipped)->flags |= kItemFlipped;       // x 984..1000, y 1036..1100
    CHECK(test(0x046, place(11, 980, 1290, 8), bar) == 1);
    CHECK(test(0x046, place(11, 980, 1090, 8), flipped) == 0);
    CHECK(test(0x046, place(11, 1010, 1090, 8), flipped) == 1);
}

void test_collisions() {
    std::vector<ShapeInfo> tf(32);
    auto shape = [&](int s, int fx, int fy, int fz, bool fixed) {
        tf[s].footpad_x = static_cast<std::uint8_t>(fx);
        tf[s].footpad_y = static_cast<std::uint8_t>(fy);
        tf[s].footpad_z = static_cast<std::uint8_t>(fz);
        tf[s].flags = ShapeInfo::kSolid | (fixed ? ShapeInfo::kFixed : 0u);
    };
    shape(20, 4, 4, 0, true);   // floor tile, 64 x 64, flat
    shape(21, 1, 1, 4, false);  // mover, 16 x 16 x 32
    shape(22, 1, 4, 8, true);   // wall, 16 x 64 x 64
    shape(23, 2, 2, 1, true);   // step, 32 x 32 x 8
    World w(tf);
    auto place = [&](std::uint16_t s, std::int32_t x, std::int32_t y, std::int32_t z) {
        const ObjId id = w.create(s, 0);
        w.pop_to_coords(x, y, z);
        return id;
    };
    for (int x = 63; x < 512; x += 64) {
        for (int y = 63; y < 512; y += 64) place(20, x, y, 0);
    }
    w.set_camera(300, 300, 0);

    // A wall stops the box right before it.
    const ObjId m = place(21, 100, 100, 0);
    const ObjId wall = place(22, 140, 100, 0);  // x 125..140
    CHECK(try_move(w, m, {120, 100, 0}, kSweepSupportOnly | kSweepStepUp).ok);
    SweepResult r = try_move(w, m, {140, 100, 0}, kSweepSupportOnly | kSweepStepUp);
    CHECK(!r.ok && r.blocker == wall && r.end.x == 124 && r.axes == 1);
    // Without ground check the same move is still blocked.
    CHECK(!sweep(w, 21, m, {100, 100, 0}, {140, 100, 0}, kSweepNoGround).ok);

    // A step of 8 is climbed.
    const ObjId m2 = place(21, 300, 100, 0);
    place(23, 340, 108, 0);  // x 309..340, top at 8
    r = try_move(w, m2, {320, 100, 0}, kSweepSupportOnly | kSweepStepUp);
    CHECK(r.ok && r.end.z == 8);
    // Without kSweepStepUp it blocks.
    CHECK(!try_move(w, m2, {320, 100, 0}, kSweepSupportOnly).ok);

    // No floor beyond x 511: no support, refused.
    const ObjId m3 = place(21, 500, 300, 0);
    CHECK(try_move(w, m3, {505, 300, 0}, kSweepSupportOnly | kSweepStepUp).ok);  // box still on the floor
    CHECK(!try_move(w, m3, {540, 300, 0}, kSweepSupportOnly | kSweepStepUp).ok);
    CHECK(sweep(w, 21, m3, {500, 300, 0}, {540, 300, 0}, kSweepNoGround).ok);

    // Walking off a step: the ground up to 9 below is followed down, straight
    // down from the end point (ITEMFIND_10e8_162f passes param_4 as the
    // start of the second sweep).
    const ObjId m4 = place(21, 330, 200, 8);
    place(23, 330, 200, 0);  // under it, x 299..330
    r = try_move(w, m4, {380, 200, 8}, kSweepSupportOnly | kSweepStepUp);
    CHECK(r.ok && r.end.z == 0);
    // Down a staircase (SAVEGAME TEST9): the box still overlaps the step it
    // leaves; a drop from the start would cross that step and leave the box
    // 8 above the next one, where it would fall.
    place(23, 330, 400, 8);  // upper step, x 299..330, top at 16
    place(23, 362, 400, 0);  // lower step, x 331..362, top at 8
    const ObjId m5 = place(21, 335, 400, 16);
    r = try_move(w, m5, {350, 400, 16}, kSweepSupportOnly | kSweepStepUp);
    CHECK(r.ok && r.end.z == 8);

    // Free positions (ITEMFIND.C 00D9): the wall's box blocks, the flat
    // floor never does, nor does the space above the wall; the item standing
    // there counts too, unless ignored; a box reaching below x 0 is never free.
    ObjId first = 0;
    CHECK(!position_free(w, 21, {130, 90, 0}, &first) && first == wall);
    CHECK(position_free(w, 21, {130, 90, 64}, &first) && first == 0);
    CHECK(position_free(w, 21, {200, 300, 0}));
    CHECK(!position_free(w, 21, {100, 100, 0}, &first) && first == m);
    CHECK(position_free(w, 21, {100, 100, 0}, nullptr, m));
    CHECK(!position_free(w, 21, {10, 300, 0}));
    CHECK(!box_free(w, 16, 16, 1, 0x8001, {140, 100, 63}) && box_free(w, 16, 16, 1, 0x8000, {140, 100, 63}));
}

// ATTACK.C 1118:08E4: the path finder tries each direction with a test walk
// of a whole half stride (two frames here). East, the first frame is clear and
// the second meets a wall: the original turns aside, north or south. The port
// tried one frame and walked east into the wall.
void test_pathfinder_test_walk() {
    constexpr std::size_t table = AnimDat::kShapes * 4, action = table + AnimDat::kActions * 4;
    std::vector<std::uint8_t> bytes(action + 4 + 8 * 4 * 8);
    auto u32 = [&](std::size_t at, std::size_t value) {
        for (int k = 0; k < 4; ++k) bytes[at + k] = static_cast<std::uint8_t>(value >> (k * 8));
    };
    u32(4, table);
    u32(table + 4, action);
    bytes[action] = 4;
    bytes[action + 1] = 1;
    bytes[action + 2] = 1;
    for (std::size_t f = 0; f < 8 * 4; ++f) {
        bytes[action + 4 + f * 8 + 4] = 4;  // distance 4 * 2 = 8
        bytes[action + 4 + f * 8 + 5] = 2;  // ground check
    }
    const AnimDat anims = AnimDat::parse(bytes);
    std::vector<ShapeInfo> tf(4);
    tf[1].flags = ShapeInfo::kSolid | ShapeInfo::kNpc;
    tf[1].footpad_x = tf[1].footpad_y = tf[1].footpad_z = 1;
    tf[2].flags = tf[3].flags = ShapeInfo::kSolid | ShapeInfo::kFixed;
    tf[2].footpad_x = tf[2].footpad_y = 16;
    tf[3].footpad_x = 1;
    tf[3].footpad_y = 16;
    tf[3].footpad_z = 8;
    World w(tf);
    w.create(2, 0);
    w.pop_to_coords(255, 255, 0);
    w.create(3, 0);
    w.pop_to_coords(125, 255, 0);
    Item npc;
    npc.id = 2;
    npc.shape = 1;
    npc.x = npc.y = 100;
    w.add_with_id(npc);
    w.set_camera(100, 100, 0);
    w.state.controlled_npc = 0;
    Kernel k;
    walk_to(k, w, anims, 2, 0, {200, 100, 0}, 10, 0, false);
    int dir = -1;
    for (int f = 0; f < 3 && dir < 0; ++f) {
        k.advance_time(16667);
        k.run_slice();
        k.for_each_process([&](const Process& p) {
            if (const auto* a = dynamic_cast<const ActorAnimProcess*>(&p); a && a->owner() == 2 && a->action() == 1)
                dir = a->direction();
        });
    }
    std::printf("path finder test walk: first walk towards %d\n", dir);
    CHECK(dir == 0 || dir == 8);
}

// ATTACK.C 1118:08E4, GitHub issue #27 (guards pacing in squares behind a
// wall): the process draws +0x4F at random; set, the candidates are d + DS:208B
// {0, +2, -2, ...}, clear, d + DS:2093 {0, -2, +2, ...}, and wall following
// turns back towards the wall first, so the NPC slides along it. The port took
// the tables the other way round: it stepped aside, then turned away from the
// wall each time, walking a small square beside it (north, west, south, east).
// One walk of 12 steps, as the attack process's approach (1110:141B).
void test_pathfinder_follows_wall() {
    constexpr std::size_t table = AnimDat::kShapes * 4, action = table + AnimDat::kActions * 4;
    std::vector<std::uint8_t> bytes(action + 4 + 8 * 4 * 8);
    auto u32 = [&](std::size_t at, std::size_t value) {
        for (int k = 0; k < 4; ++k) bytes[at + k] = static_cast<std::uint8_t>(value >> (k * 8));
    };
    u32(4, table);
    u32(table + 4, action);
    bytes[action] = 4;
    bytes[action + 1] = 1;
    bytes[action + 2] = 1;
    for (std::size_t f = 0; f < 8 * 4; ++f) {
        bytes[action + 4 + f * 8 + 4] = 4;  // distance 4 * 2 = 8
        bytes[action + 4 + f * 8 + 5] = 2;  // ground check
    }
    const AnimDat anims = AnimDat::parse(bytes);
    std::vector<ShapeInfo> tf(4);
    tf[1].flags = ShapeInfo::kSolid | ShapeInfo::kNpc;
    tf[1].footpad_x = tf[1].footpad_y = tf[1].footpad_z = 1;
    tf[2].flags = tf[3].flags = ShapeInfo::kSolid | ShapeInfo::kFixed;
    tf[2].footpad_x = tf[2].footpad_y = 16;  // floor 256 x 256
    tf[3].footpad_x = 1;                     // wall 16 x 256 x 64
    tf[3].footpad_y = 16;
    tf[3].footpad_z = 8;
    int slid = 0, mirrored = 0;
    for (std::uint32_t seed = 1; seed <= 8; ++seed) {
        World w(tf);
        for (int x : {255, 511}) {
            for (int y : {255, 511}) {
                w.create(2, 0);
                w.pop_to_coords(x, y, 0);
            }
        }
        w.create(3, 0);
        w.pop_to_coords(255, 255, 0);  // x 240..255, y 0..255
        Item npc;
        npc.id = 2;
        npc.shape = 1;
        npc.x = npc.y = 160;
        w.add_with_id(npc);
        w.set_camera(256, 256, 0);
        w.state.controlled_npc = 0;
        w.state.crt_rand_state = seed * 0x10001u;
        std::uint32_t probe = seed * 0x10001u;
        const int flag = crt_rand_below(probe, 2);  // the process's draw
        mirrored += flag;
        Kernel k;
        const Pid pid = walk_to(k, w, anims, 2, 0, {340, 160, 0}, 0xC, 0x40, false);
        for (int f = 0; f < 3000 && k.get(pid); ++f) {
            k.advance_time(16667);
            k.run_slice();
        }
        // 4 steps to the wall (x 224), the other 8 along it, north or south.
        const Item* self = w.get(2);
        const bool along = self && self->x >= 216 && std::abs(self->y - 160) >= 64;
        std::printf("path finder along a wall: seed %u, flag %d, ends at (%d, %d)\n", seed, flag,
                    self ? self->x : -1, self ? self->y : -1);
        slid += along;
    }
    CHECK(mirrored > 0 && mirrored < 8);
    CHECK(slid == 8);
}

// TYPE_1108_0708, activity 3 (walk): an NPC between two walls, blocked ahead
// then behind, takes activity 7 for shapes 0x2F5, 0x2F6, 0x2F7, 0x344, 0x597
// and attacks (5) otherwise. The port had it the other way round.
void test_walk_activity_blocked() {
    constexpr std::size_t table = AnimDat::kShapes * 4, action = table + AnimDat::kActions * 4;
    std::vector<std::uint8_t> bytes(action + 4 + 8 * 4 * 8);
    auto u32 = [&](std::size_t at, std::size_t value) {
        for (int k = 0; k < 4; ++k) bytes[at + k] = static_cast<std::uint8_t>(value >> (k * 8));
    };
    u32(4 * 1, table);
    u32(4 * 0x2F5, table);
    u32(table + 4, action);
    bytes[action] = 4;
    bytes[action + 1] = 1;
    bytes[action + 2] = 1;
    for (std::size_t f = 0; f < 8 * 4; ++f) {
        bytes[action + 4 + f * 8 + 4] = 4;  // distance 4 * 2 = 8
        bytes[action + 4 + f * 8 + 5] = 2;  // ground check
    }
    const AnimDat anims = AnimDat::parse(bytes);
    for (const std::uint16_t shape : {std::uint16_t{1}, std::uint16_t{0x2F5}}) {
        std::vector<ShapeInfo> tf(0x300);
        tf[shape].flags = ShapeInfo::kSolid | ShapeInfo::kNpc;
        tf[shape].footpad_x = tf[shape].footpad_y = tf[shape].footpad_z = 1;
        tf[2].flags = tf[3].flags = ShapeInfo::kSolid | ShapeInfo::kFixed;
        tf[2].footpad_x = tf[2].footpad_y = 16;
        tf[3].footpad_x = 1;
        tf[3].footpad_y = 16;
        tf[3].footpad_z = 8;
        World w(tf);
        w.create(2, 0);
        w.pop_to_coords(255, 255, 0);
        w.create(3, 0);
        w.pop_to_coords(112, 255, 0);  // east wall, x 97..112
        w.create(3, 0);
        w.pop_to_coords(80, 255, 0);   // west wall, x 65..80
        Item npc;
        npc.id = 2;
        npc.shape = shape;
        npc.x = npc.y = 96;            // x 81..96, 1 unit from each wall
        w.add_with_id(npc);
        w.set_camera(96, 96, 0);
        w.state.controlled_npc = 0;
        w.npc_record(2)[npc::kDirection] = 4;
        Kernel k;
        set_activity(k, w, anims, 2, 3);
        CHECK(w.npc_word(2, npc::kActivity) == 3);
        int activity = 3;
        for (int f = 0; f < 600 && activity == 3; ++f) {
            k.advance_time(16667);
            k.run_slice();
            activity = w.npc_word(2, npc::kActivity);
        }
        std::printf("walk activity: shape 0x%X between two walls, activity %d\n", shape, activity);
        CHECK(activity == (shape == 0x2F5 ? 7 : 5));
    }
}

void test_walk_alignment() {
    // A two-frame half stride: the first step is clear, the second meets the
    // doorpost. A full-stride probe must choose the free side before walking.
    constexpr std::size_t table = AnimDat::kShapes * 4, action = table + AnimDat::kActions * 4;
    std::vector<std::uint8_t> bytes(action + 4 + 8 * 4 * 8);
    auto u32 = [&](std::size_t at, std::size_t value) {
        for (int b = 0; b < 4; ++b) bytes[at + b] = static_cast<std::uint8_t>(value >> (b * 8));
    };
    u32(4, table);
    u32(table + 4, action);
    bytes[action] = 4;
    bytes[action + 1] = 1;
    bytes[action + 2] = 1;
    for (std::size_t f = 0; f < 8 * 4; ++f) {
        bytes[action + 4 + f * 8 + 4] = 4;  // distance 4 * 2 = 8
        bytes[action + 4 + f * 8 + 5] = 2;  // ground check
    }
    const AnimDat anims = AnimDat::parse(bytes);
    for (bool closed : {false, true}) {
        std::vector<ShapeInfo> tf(4);
        tf[1].flags = ShapeInfo::kSolid | ShapeInfo::kNpc;
        tf[1].footpad_x = tf[1].footpad_y = tf[1].footpad_z = 1;
        tf[2].flags = tf[3].flags = ShapeInfo::kSolid | ShapeInfo::kFixed;
        tf[2].footpad_x = tf[2].footpad_y = 16;
        tf[3].footpad_x = 1;
        tf[3].footpad_y = closed ? 16 : 4;
        tf[3].footpad_z = 8;
        World w(tf);
        w.create(2, 0);
        w.pop_to_coords(255, 255, 0);
        w.create(3, 0);
        w.pop_to_coords(125, closed ? 255 : 100, 0);
        Item player;
        player.id = player.shape = 1;
        player.x = player.y = 100;
        w.add_with_id(player);
        w.set_camera(100, 100, 0);
        w.state.controlled_npc = 1;
        // On screen: no frame skipping (1158:1906 plays two frames at once
        // for an actor out of view).
        w.set_frame_lookup([](std::uint16_t, std::uint16_t) { return std::optional<FrameBox>{{4000, 4000, 2000, 2000}}; });
        Kernel k;
        do_anim(k, w, anims, 1, 1, 4);
        for (int f = 0; f < 10; ++f) {
            k.advance_time(16667);
            k.run_slice();
        }
        CHECK(w.get(1));
        std::printf("walk alignment: closed %d, at %d %d\n", closed, w.get(1)->x, w.get(1)->y);
        // Closed: the walk fits nowhere, it becomes standing (action 0) and
        // the player stays (ANIMPRIM.C 016F).
        CHECK(w.get(1)->x == (closed ? 100 : 116));
        CHECK(w.get(1)->y == (closed ? 100 : 116));
        if (closed) CHECK(w.npc_word(1, npc::kLastAnim) == 0);
        CHECK(position_free(w, 1, w.location(*w.get(1)), nullptr, 1));
    }
}

void test_scripted_camera() {
    World w;
    w.state.controlled_npc = w.state.camera_target = 1;
    w.set_follow_player(true);
    w.set_camera(1000, 1000, 0);
    w.track_camera_target(1100, 1100, 0);
    for (int f = 0; f < 10; ++f) w.update_follow_camera();
    CHECK(w.state.camera_x != 1000 || w.state.camera_y != 1000);
    w.move_camera_to(3000, 4000, 0, 0);
    for (int f = 0; f < 100; ++f) w.update_follow_camera();
    CHECK(w.state.camera_x == 3000 && w.state.camera_y == 4000);
    // The next player move resumes following, but an unfollowed camera stays put.
    w.track_camera_target(1100, 1100, 0);
    w.state.camera_target = 0;
    w.update_follow_camera();
    CHECK(w.state.camera_x == 3000 && w.state.camera_y == 4000);
    w.state.camera_target = 1;
    w.update_follow_camera();
    CHECK(w.state.camera_x != 3000 || w.state.camera_y != 4000);

    // The walk cycle's uneven steps (2 ticks each, then a pause, as in the
    // player's walk): the view scrolls at an even speed, at every frame rate.
    for (const std::uint32_t frame_us : {16667u, 6944u}) {
        w.set_follow_player(false);
        w.set_camera(1000, 1000, 0);
        w.set_follow_player(true);
        std::int32_t x = 1000, y = 1000;
        w.track_camera_target(x, y, 0);
        w.update_follow_camera(1'000'000);
        static constexpr int kSteps[] = {12, 8, 2, 4, 4, 10, 0, 0};
        int min_move = 1000, max_move = 0, prev = w.state.view_left;
        std::uint64_t clock = 0;
        for (int tick = 0; tick < 600; ++tick) {
            if (tick % 2 == 0) {
                x += kSteps[(tick / 2) % 8];
                y -= kSteps[(tick / 2) % 8];
                w.track_camera_target(x, y, 0);
            }
            const std::uint64_t until = (tick + 1) * 16667ull;
            for (; clock + frame_us <= until; clock += frame_us) w.update_follow_camera(frame_us);
            if (tick >= 120 && tick % 2 == 1) {
                // 40 pixels per 16 ticks: 5 per 2 ticks.
                min_move = std::min(min_move, w.state.view_left - prev);
                max_move = std::max(max_move, w.state.view_left - prev);
            }
            if (tick % 2 == 1) prev = w.state.view_left;
        }
        std::printf("follow camera at %u us a frame: %d to %d pixels per 2 ticks\n", frame_us, min_move, max_move);
        CHECK(min_move >= 4 && max_move <= 6);
        // A teleport is taken at once.
        const int left = w.state.view_left;
        w.track_camera_target(x + 2000, y - 2000, 0);
        w.update_follow_camera(frame_us);
        CHECK(w.state.view_left - left > 1950);
    }
    // Within the first window after start-up too, small steps make small moves.
    World fresh;
    fresh.state.controlled_npc = fresh.state.camera_target = 1;
    fresh.set_follow_player(true);
    fresh.set_camera(1000, 1000, 0);
    fresh.track_camera_target(1000, 1000, 0);
    int largest = 0;
    for (int f = 0; f < 30; ++f) {
        const int before = fresh.state.view_left;
        fresh.track_camera_target(1000 + 4 * f, 1000 - 4 * f, 0);
        fresh.update_follow_camera(16667);
        largest = std::max(largest, std::abs(fresh.state.view_left - before));
    }
    CHECK(largest <= 30);

    Item target;
    target.id = 1;
    target.x = target.y = 1000;
    fresh.add_with_id(target);
    fresh.move_camera_to(1008, 1008, 0, 0);
    fresh.move_item(1, 1000, 1000, 0);
    for (int frame = 0; frame < 60; ++frame) fresh.update_follow_camera(16667);
    CHECK(fresh.state.camera_x == 1008 && fresh.state.camera_y == 1008);

    // Taking control of an NPC puts the view on it, and leaving it puts the
    // view back on the player, without waiting for a step.
    World robot;
    const AnimDat anims{};
    Kernel k;
    for (const ObjId id : {ObjId{1}, ObjId{2}}) {
        Item npc;
        npc.id = id;
        npc.x = id == 1 ? 1000 : 3000;
        npc.y = 1000;
        robot.add_with_id(npc);
    }
    robot.state.controlled_npc = robot.state.camera_target = 1;
    robot.set_follow_player(true);
    robot.set_camera(1000, 1000, 0);
    robot.track_camera_target(1100, 1100, 0);
    for (int frame = 0; frame < 60; ++frame) robot.update_follow_camera(16667);
    set_controlled_npc(k, robot, anims, 2);
    for (int frame = 0; frame < 60; ++frame) robot.update_follow_camera(16667);
    CHECK(robot.state.camera_x == 3000 && robot.state.camera_y == 1000);
    robot.track_camera_target(3100, 1000, 0);
    for (int frame = 0; frame < 60; ++frame) robot.update_follow_camera(16667);
    set_controlled_npc(k, robot, anims, 1);
    for (int frame = 0; frame < 60; ++frame) robot.update_follow_camera(16667);
    CHECK(robot.state.camera_x == 1000 && robot.state.camera_y == 1000);
}

void test_support_and_fall() {
    std::vector<ShapeInfo> tf(32);
    tf[20].footpad_x = 4;  // platform 64 x 64, flat, fixed, solid
    tf[20].footpad_y = 4;
    tf[20].flags = ShapeInfo::kSolid | ShapeInfo::kFixed;
    tf[21].footpad_x = 1;  // crate 16 x 16 x 16, solid, heavy
    tf[21].footpad_y = 1;
    tf[21].footpad_z = 2;
    tf[21].flags = ShapeInfo::kSolid;
    tf[21].weight = 10;
    World w(tf);
    auto place = [&](std::uint16_t s, std::int32_t x, std::int32_t y, std::int32_t z) {
        const ObjId id = w.create(s, 0);
        w.pop_to_coords(x, y, z);
        return id;
    };
    place(20, 100, 100, 40);  // x, y 37..100, top at 40
    w.set_camera(300, 300, 0);

    // Fully on the platform: all quarters, standing.
    CHECK(support_mask(w, 21, 90, 90, 40, true, 0) == 0x1F);
    // Half over the edge (x 93..108, middle at 100): only the low-x quarters.
    CHECK(support_mask(w, 21, 108, 90, 40, true, 0) == 0x0C);
    // Beside it: nothing; on the ground (z 0): everything.
    CHECK(support_mask(w, 21, 130, 90, 40, true, 0) == 0);
    CHECK(support_mask(w, 21, 130, 90, 0, true, 0) == 0x1F);
    // Within 9 above the platform with slack, but only if some support is exact.
    CHECK(support_mask(w, 21, 90, 90, 45, true, 0) == 0);

    // A crate dropped beside the platform at height 40 falls to the ground.
    Kernel k;
    const ObjId crate = place(21, 130, 90, 40);
    const Pid g = fall(k, w, crate);
    CHECK(g != 0);
    for (int i = 0; i < 200 && k.process_count(); ++i) {
        k.advance_time(1'000'000 / 60);
        k.run_slice();
    }
    CHECK(w.get(crate)->z == 0 && k.process_count() == 0);
    CHECK(w.cells_consistent());
}

// The gravity step (1040:06D2) beyond a plain fall.
void test_gravity_step() {
    std::vector<ShapeInfo> tf(32);
    tf[20].footpad_x = 4;  // platform 64 x 64, flat, fixed, solid
    tf[20].footpad_y = 4;
    tf[20].flags = ShapeInfo::kSolid | ShapeInfo::kFixed;
    tf[21].footpad_x = 1;  // crate 16 x 16 x 16, solid, heavy
    tf[21].footpad_y = 1;
    tf[21].footpad_z = 2;
    tf[21].flags = ShapeInfo::kSolid;
    tf[21].weight = 10;
    tf[22].footpad_x = 1;  // wall 16 x 64 x 64, fixed, solid
    tf[22].footpad_y = 4;
    tf[22].footpad_z = 8;
    tf[22].flags = ShapeInfo::kSolid | ShapeInfo::kFixed;
    auto place = [](World& w, std::uint16_t s, std::int32_t x, std::int32_t y, std::int32_t z) {
        const ObjId id = w.create(s, 0);
        w.pop_to_coords(x, y, z);
        return id;
    };
    auto run = [](Kernel& k, std::uint32_t ticks_per_slice, int slices) {
        for (int i = 0; i < slices && k.process_count(); ++i) {
            k.advance_time((ticks_per_slice * 1'000'000 + Kernel::kTicksPerSecond - 1) / Kernel::kTicksPerSecond);
            k.run_slice();
        }
    };

    // A crate landing half over the platform's edge (low-x quarters only)
    // stays there; the controlled one is pushed off it and falls to the ground.
    for (const bool controlled : {false, true}) {
        World w(tf);
        w.set_camera(300, 300, 0);
        place(w, 20, 100, 100, 40);
        const ObjId crate = place(w, 21, 108, 90, 48);
        if (controlled) w.state.controlled_npc = crate;
        Kernel k;
        fall(k, w, crate);
        run(k, 1, 600);
        const Item& c = *w.get(crate);
        std::printf("gravity: %s crate over the edge ends at (%d, %d, %d), bouncing %d\n",
                    controlled ? "controlled" : "plain", c.x, c.y, c.z, (c.flags & kItemBouncing) != 0);
        CHECK(k.process_count() == 0 && (c.flags & kItemBouncing));
        if (controlled) CHECK(c.z == 0 && c.x >= 116);
        else CHECK(c.z == 40 && c.x == 108 && c.y == 90);
        CHECK(w.cells_consistent());
    }

    // Thrown at a wall: three quarters of the speed lost, then sent back.
    {
        World w(tf);
        w.set_camera(300, 300, 0);
        place(w, 22, 140, 120, 0);  // x 125..140
        const ObjId crate = place(w, 21, 100, 100, 0);
        Kernel k;
        hurl(k, w, crate, 16, 0, 8, 2);
        int max_x = 0;
        for (int i = 0; i < 600 && k.process_count(); ++i) {
            k.advance_time(1'000'000 / Kernel::kTicksPerSecond);
            k.run_slice();
            max_x = std::max(max_x, static_cast<int>(w.get(crate)->x));
        }
        const Item& c = *w.get(crate);
        std::printf("gravity: crate thrown at the wall reaches x %d, ends at (%d, %d, %d)\n", max_x, c.x, c.y, c.z);
        CHECK(max_x == 124 && c.x < 124 && c.z == 0 && (c.flags & kItemBouncing) && k.process_count() == 0);
    }

    // A new fall clears the "bouncing" flag that the last landing left
    // (1040:0395): a crate thrown up from the ground does not drop the crate
    // resting on it at its first step, as one still bouncing would.
    {
        World w(tf);
        w.set_camera(300, 300, 0);
        const ObjId crate = place(w, 21, 200, 200, 0);
        const ObjId top = place(w, 21, 200, 200, 16);
        w.get(crate)->flags |= kItemBouncing;  // as after a landing
        Kernel k;
        hurl(k, w, crate, 0, 0, 8, 2);
        const bool cleared = !(w.get(crate)->flags & kItemBouncing);
        run(k, 1, 21);  // its first step, after the 20 ticks of sleep
        const bool top_falls = k.find_process(top, GravityProcess::kType) != nullptr;
        std::printf("gravity: re-thrown crate bouncing flag cleared %d, crate on top falling %d\n", cleared, top_falls);
        CHECK(cleared && !top_falls);
    }

    // Port addition (smooth falls): the player lands at the same place, through
    // the same places every 4 ticks, 19 ticks sooner, and moves at every tick.
    // At a wall too, and with slices 2 ticks apart.
    for (const bool wall : {false, true}) {
        std::vector<World::Point> steps[3];
        World::Point ends[3];
        for (int mode = 0; mode < 3; ++mode) {  // original, smooth, smooth with 2-tick slices
            World w(tf);
            if (wall) place(w, 22, 265, 232, 0);  // x 250..265
            Item player;
            player.id = 1;
            player.shape = 21;
            player.x = player.y = 200;
            player.z = 96;
            w.add_with_id(player);
            w.set_camera(300, 300, 0);
            w.state.controlled_npc = 1;
            w.set_smooth_falls(mode != 0);
            Kernel k;
            k.run_slice();
            hurl(k, w, 1, 16, 4, -16, 2);
            int still = 0, biggest = 0;
            World::Point last{200, 200, 96};
            const int each = mode == 2 ? 2 : 1;
            for (int t = 0; t < 120 && k.process_count(); t += each) {
                run(k, each, 1);
                const Item& i = *w.get(1);
                const World::Point now{i.x, i.y, i.z};
                const int moved = std::max({std::abs(now.x - last.x), std::abs(now.y - last.y), std::abs(now.z - last.z)});
                biggest = std::max(biggest, moved);
                if (moved == 0) ++still;
                const World::Point before = steps[mode].empty() ? World::Point{200, 200, 96} : steps[mode].back();
                const bool elsewhere = now.x != before.x || now.y != before.y || now.z != before.z;
                if (elsewhere && (mode == 0 || (t + each) % 4 == 0)) steps[mode].push_back(now);
                last = now;
            }
            ends[mode] = last;
            std::printf("gravity: smooth falls %d wall %d, ends at (%d, %d, %d) tick %u, %d still, %d at most\n", mode, wall,
                        last.x, last.y, last.z, k.ticks(), still, biggest);
            CHECK(k.process_count() == 0 && last.z == 0 && (last.x < 250) == wall);
            CHECK(mode == 0 ? biggest >= 16 : biggest <= 7 * each);
        }
        for (int mode = 1; mode < 3; ++mode) {
            CHECK(ends[mode].x == ends[0].x && ends[mode].y == ends[0].y && ends[mode].z == ends[0].z);
            CHECK(steps[mode].size() == steps[0].size());
            for (std::size_t i = 0; i < std::min(steps[mode].size(), steps[0].size()); ++i) {
                CHECK(steps[mode][i].x == steps[0][i].x && steps[mode][i].y == steps[0][i].y &&
                      steps[mode][i].z == steps[0][i].z);
            }
        }
    }

    // Slices 4 ticks apart (DS:3A88): each step goes 4 times as far. From z
    // 100 at ticks 20, 36 and 52: 0, then -2 * 4 * 4, then -4 * 4 * 4.
    {
        World w(tf);
        w.set_camera(300, 300, 0);
        const ObjId crate = place(w, 21, 200, 200, 100);
        Kernel k;
        fall(k, w, crate);
        run(k, 4, 13);  // up to tick 52
        std::printf("gravity: 4-tick slices, z %d at tick %u\n", w.get(crate)->z, k.ticks());
        CHECK(k.ticks() == 52 && k.slice_ticks() == 4 && w.get(crate)->z == 4);
    }
}

void test_on_screen() {
    World w(test_typeflags());
    // 20 x 10 frames anchored at (10, 9).
    w.set_frame_lookup([](std::uint16_t, std::uint16_t) { return std::optional<FrameBox>{{20, 10, 10, 9}}; });
    w.set_camera(4000, 4000, 0);
    CHECK(w.state.view_left == -320 && w.state.view_top == 2000 - 300);
    Item i;
    i.shape = 5;
    i.x = 4000;
    i.y = 4000;
    const ObjId centre = w.add(i).id;
    CHECK(w.is_partly_on_screen(*w.get(centre)));  // drawn around (320, 300)
    i.x = 6000;
    const ObjId far_item = w.add(i).id;  // 1000 pixels to the right
    CHECK(!w.is_partly_on_screen(*w.get(far_item)));
    // Right edge: x - y = 2 * (639 + 10 - 320) puts the frame's left column on x = 639.
    i.x = 4000 + 2 * (639 + 10 - 320);
    const ObjId edge = w.add(i).id;
    CHECK(w.is_partly_on_screen(*w.get(edge)));
    w.get(edge)->x += 2;
    CHECK(!w.is_partly_on_screen(*w.get(edge)));
    CHECK(!w.is_partly_in_combat_zone(*w.get(edge)));

    // A 1280 x 600 view: the camera point moves to (640, 360), the original
    // screen around it is x 320..959, y 60..539.
    w.set_view_size(1280, 600);
    const World::ScreenRect zone = w.combat_rect();
    CHECK(zone.x0 == 320 && zone.y0 == 60 && zone.x1 == 959 && zone.y1 == 539);
    CHECK(w.is_partly_on_screen(*w.get(edge)) && !w.is_partly_in_combat_zone(*w.get(edge)));
    w.get(edge)->x -= 2;  // back on the original right edge
    CHECK(w.is_partly_in_combat_zone(*w.get(edge)));
    CHECK(!w.is_mostly_in_combat_zone(*w.get(edge)) && w.is_mostly_on_screen(*w.get(edge)));
    CHECK(w.is_mostly_in_combat_zone(*w.get(centre)));
    // Without the original combat zone, combat takes the whole view.
    w.set_original_combat_zone(false);
    const World::ScreenRect view = w.combat_rect();
    CHECK(view.x0 == 0 && view.y0 == 0 && view.x1 == 1279 && view.y1 == 599);
    CHECK(w.is_partly_in_combat_zone(*w.get(far_item)) == w.is_partly_on_screen(*w.get(far_item)));
    w.get(edge)->x += 2;
    CHECK(w.is_partly_in_combat_zone(*w.get(edge)));

    // A 1720 x 720 view (21:9), classic scrolling: the controlled NPC walks
    // right from the camera point. The original screen (540..1179) stays
    // centred on the NPC, the view scrolls only near its own edges, and the
    // NPC stays in the combat zone.
    w.set_original_combat_zone(true);
    w.set_view_size(1720, 720);
    w.set_camera(4000, 4000, 0);
    auto zone_is = [&](int x0, int y0) {
        const World::ScreenRect r = w.combat_rect();
        return r.x0 == x0 && r.y0 == y0 && r.x1 == x0 + 639 && r.y1 == y0 + 479;
    };
    CHECK(zone_is(540, 120));
    const std::int16_t left = w.state.view_left;
    // 300 pixels right (x - y up by 600): the zone moves 300 right with the
    // NPC. (The original rule would have put the NPC at 120 of the original
    // screen, 520 pixels from its right edge but only 120 from its left.)
    w.track_camera_target(4300, 3700, 0);
    CHECK(w.state.view_left == left && zone_is(840, 120));
    // 740 pixels right: the zone stops at the view's right edge.
    w.track_camera_target(4740, 3260, 0);
    CHECK(w.state.view_left == left && zone_is(1080, 120));
    // Back 400 pixels left (the original rule: no jump, the NPC 160 pixels
    // from the zone's left edge): centred on the NPC again, with as much
    // room on either side.
    w.track_camera_target(4340, 3660, 0);
    CHECK(w.state.view_left == left && zone_is(880, 120));
    // 790 pixels right: 1650, past the view's own margin (1619). The view
    // scrolls and the zone stays whole inside it, around the NPC.
    w.track_camera_target(4790, 3210, 0);
    CHECK(w.state.view_left != left);
    const World::ScreenRect moved = w.combat_rect();
    const int npc_x = 1650 - (w.state.view_left - left);
    CHECK(moved.x0 >= 0 && moved.x1 <= 1719 && moved.x1 - moved.x0 == 639);
    CHECK(moved.x0 + 100 <= npc_x && npc_x <= moved.x1 - 100);
    // Placing the camera centres the zone on it again.
    w.set_camera(4000, 4000, 0);
    CHECK(zone_is(540, 120));
}

void test_directions() {
    // 16 directions: 0 towards -y, 4 towards +x, 8 towards +y, 12 towards -x.
    CHECK(direction_16(100, 100, 100, 100) == 16);
    CHECK(direction_16(100, 100, 100, 50) == 0);
    CHECK(direction_16(100, 100, 150, 100) == 4);
    CHECK(direction_16(100, 100, 100, 150) == 8);
    CHECK(direction_16(100, 100, 50, 100) == 12);
    CHECK(direction_16(100, 100, 150, 50) == 2);   // ratio 1
    CHECK(direction_16(100, 100, 150, 140) == 6);  // ratio 0.8 > 3/4
    CHECK(direction_16(100, 100, 150, 130) == 5);  // ratio 0.6
    CHECK(direction_16(100, 100, 150, 112) == 4);  // ratio 0.24 <= 1/4
    CHECK(direction_16(100, 100, 120, 50) == 1);   // ratio 2.5
    CHECK(direction_16(100, 100, 110, 30) == 0);   // ratio 7
    CHECK(direction_16(100, 100, 50, 20) == 15);   // ratio 1.6
    // Range: direction 4 (towards +x) clamped into [6, 10] gives 6; into
    // [12, 14] it is 14 (6 steps away through 0, against 8 for 12); inside, unchanged.
    CHECK(closest_direction_in_range(100, 100, 150, 100, 16, 6, 10) == 6);
    CHECK(closest_direction_in_range(100, 100, 150, 100, 16, 12, 14) == 14);  // 4 is 6 from 14 via 0, 8 from 12
    CHECK(closest_direction_in_range(100, 100, 150, 100, 16, 2, 6) == 4);
    // 8 directions, same scale.
    CHECK(direction_8(100, 100, 100, 100) == 16);
    CHECK(direction_8(100, 100, 100, 50) == 0);
    CHECK(direction_8(100, 100, 150, 100) == 4);
    CHECK(direction_8(100, 100, 150, 150) == 6);
    CHECK(direction_8(100, 100, 50, 50) == 14);
    CHECK(direction_8(100, 100, 150, 120) == 4);  // close to the x axis
}

// The two generators of the executable (core/random.hpp). Expected values
// from CRUSADER.EXE run in the emulator (tools/diffcheck): SYSTEM.C's
// random_next from its start-up state, the library's rand() from 1.
void test_random_range() {
    std::uint32_t state = kRandomStartState;
    for (std::uint16_t expected : {0x2EB4, 0xAF24, 0x7686, 0x9EDE}) CHECK(random_next(state) == expected);
    std::uint32_t crt = kCrtRandStartState;
    for (std::uint16_t expected : {346, 130, 10982}) CHECK(crt_rand(crt) == expected);
    // random_range(0) is 0 and still draws.
    std::uint32_t a = kRandomStartState, b = kRandomStartState;
    CHECK(random_range(a, 0) == 0 && a != kRandomStartState);
    random_next(b);
    CHECK(a == b);
    // rndRange: signed bounds in either order; a span of 0x10000 gives lo.
    bool seen_lo = false, seen_hi = false;
    for (int i = 0; i < 4000; ++i) {
        const int v = random_between(state, 0x200, -0x200);
        CHECK(v >= -0x200 && v <= 0x200);
        seen_lo |= v == -0x200;
        seen_hi |= v == 0x200;
    }
    CHECK(seen_lo && seen_hi);
    CHECK(random_between(state, -0x8000, 0x7FFF) == -0x8000);
    CHECK(random_seed(0x12345678) == 0x12345679);
}


// A world whose slots were never used (new game, map change) written then
// loaded keeps its free lists: array 9 chains the never-used slots too.
// Saves from before that fix, whose chains stop at the first never-used slot,
// get those slots back in id order.
// The Christmas mode (christmas_trees.hpp): little trees on the desks and
// furniture, one piece in two by place, on a free spot of the top; not on
// broken furniture nor away from the screen; the pictures twinkle.
void test_christmas_trees() {
    CHECK(ChristmasTrees::is_furniture(0x1DC, 0) && ChristmasTrees::is_furniture(0x1DC, 1));
    CHECK(!ChristmasTrees::is_furniture(0x1DC, 2) && !ChristmasTrees::is_furniture(0x1DC, 3));  // broken
    CHECK(ChristmasTrees::is_furniture(0x4F2, 5) && ChristmasTrees::is_furniture(0x1EF, 3));
    CHECK(!ChristmasTrees::is_furniture(0x1EF, 4) && !ChristmasTrees::is_furniture(0x165, 0));
    // The pictures: the tree in the palette, the lights changing.
    Palette pal;
    for (int i = 0; i < 256; ++i)
        pal.colors[static_cast<std::size_t>(i)] = Rgb{static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(i * 7),
                                                     static_cast<std::uint8_t>(i * 13)};
    ChristmasTrees art;
    const ShapeFrame& f = art.frame(0, 0, pal);
    CHECK(f.width == ChristmasTrees::kWidth && f.height == ChristmasTrees::kHeight && f.runs_match_width());
    CHECK(f.xoff == 7 && f.yoff == ChristmasTrees::kHeight - 1 + ChristmasTrees::kSide / 8);
    CHECK(&art.frame(ChristmasTrees::kVariants, ChristmasTrees::kTwinkles, pal) == &f);
    int pixels = 0;
    for (int y = 0; y < f.height; ++y)
        for (int x = 0; x < f.width; ++x) {
            const int c = f.pixel(x, y);
            pixels += c >= 0;
            CHECK(c < 0 || (c >= 15 && c <= 254));
        }
    CHECK(pixels > 180);
    for (int v = 0; v < ChristmasTrees::kVariants; ++v) {
        for (int k = 0; k < ChristmasTrees::kTwinkles; ++k) {
            const ShapeFrame& g = art.frame(v, k, pal);
            const auto& lit = art.glowing_pixels(v, k, pal);
            CHECK(lit.size() >= 12);  // the star, the lights on
            for (const auto& [x, y] : lit) CHECK(g.pixel(x, y) >= 0);
            if (k > 0) {
                const ShapeFrame& before = art.frame(v, k - 1, pal);
                CHECK(!std::equal(before.rle.begin(), before.rle.end(), g.rle.begin(), g.rle.end()));
            }
        }
    }
    ChristmasTrees::Tree t;
    t.phase = 1;
    CHECK(ChristmasTrees::twinkle(t, 0) == 1 && ChristmasTrees::twinkle(t, ChristmasTrees::kTwinkleTicks) == 2 &&
          ChristmasTrees::twinkle(t, ChristmasTrees::kTwinkleTicks - 1) == 1);

    // A desk (MDESKNS, 7 x 5 x 5) in view: one place with a tree, one without.
    std::vector<ShapeInfo> tf(0x200);
    tf[0x1DC].flags = ShapeInfo::kSolid | ShapeInfo::kLand;
    tf[0x1DC].footpad_x = 7;
    tf[0x1DC].footpad_y = 5;
    tf[0x1DC].footpad_z = 5;
    tf[0x100].footpad_x = 7;
    tf[0x100].footpad_y = 5;
    tf[0x100].footpad_z = 2;
    Item desk;
    desk.shape = 0x1DC;
    desk.z = 16;
    std::int32_t with = -1, without = -1;
    for (std::int32_t x = 1000; x < 1400 && (with < 0 || without < 0); x += 8) {
        desk.x = x;
        desk.y = 1000;
        (ChristmasTrees::chosen(desk, -1) ? with : without) = x;
    }
    CHECK(with >= 0 && without >= 0);
    const auto trees_on = [&](std::int32_t x, std::uint16_t frame, bool covered, int view_shift) {
        World w(tf);
        Item d = desk;
        d.x = x;
        d.frame = frame;
        const ObjId id = w.add(d).id;
        if (covered) {
            Item lid;
            lid.shape = 0x100;
            lid.x = x;
            lid.y = desk.y;
            lid.z = desk.z + 40;
            w.add(lid);
        }
        // The view centred on the desk.
        const View view{(x * 2 - desk.y * 2) / 4 - 320 + view_shift, (x * 2 + desk.y * 2) / 8 - desk.z - 240};
        ChristmasTrees trees;
        DisplayExtras extras;
        trees.extras(w, view, 640, 480, 0, extras);
        CHECK(extras.sprites.size() == trees.trees().size());
        for (const ChristmasTrees::Tree& tree : trees.trees()) {
            CHECK(tree.host == id && tree.z == desk.z + 40);
            CHECK(tree.x <= x * 2 && tree.x - ChristmasTrees::kSide >= x * 2 - 7 * 32);
            CHECK(tree.y <= desk.y * 2 && tree.y - ChristmasTrees::kSide >= desk.y * 2 - 5 * 32);
            CHECK(extras.sprites[0].z_top == tree.z + ChristmasTrees::kTall);
            DrawItem di{};
            di.item = extras.sprites[0].proxy;
            CHECK(trees.tree_of(di) == &trees.trees()[0]);
        }
        return trees.trees().size();
    };
    CHECK(trees_on(with, 0, false, 0) == 1);
    CHECK(trees_on(with, 1, false, 0) == 1);
    CHECK(trees_on(without, 0, false, 0) == 0);
    CHECK(trees_on(with, 2, false, 0) == 0);      // broken
    CHECK(trees_on(with, 0, true, 0) == 0);       // no room left on the top
    CHECK(trees_on(with, 0, false, 2000) == 0);   // away from the screen
}

// The Christmas mode (christmas_snow.hpp): the snow lies on the tops of the
// fixed things (a floor here), not on the actors, liquids, glass, black
// floors nor what is not fixed; it grows with time and is not under the
// actors' tracks; the flakes land on a top shown.
void test_christmas_snow() {
    // A floor tile, 4 x 4 x 0 footpads (128 x 128 world units), and its
    // picture: the lozenge 64 x 32, its anchor at its lowest corner.
    std::vector<ShapeInfo> tf(0x200);
    tf[0x14].flags = ShapeInfo::kFixed | ShapeInfo::kSolid | ShapeInfo::kLand;
    tf[0x14].footpad_x = tf[0x14].footpad_y = 4;
    tf[0x15] = tf[0x14];
    tf[0x15].flags |= ShapeInfo::kTranslucent;
    tf[0x16] = tf[0x14];
    tf[0x16].flags = ShapeInfo::kSolid | ShapeInfo::kLand;  // not fixed: can be picked up, moved
    Palette pal;
    for (int i = 0; i < 256; ++i)
        pal.colors[static_cast<std::size_t>(i)] =
            Rgb{static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(i)};
    const auto lozenge = [](int colour, std::vector<std::uint8_t>& data, ShapeFrame& f) {
        std::vector<int> grid(64 * 32, -1);
        for (int y = 0; y < 32; ++y) {
            const int half = y < 16 ? 2 * y + 2 : 2 * (31 - y) + 2;
            for (int x = 32 - half; x < 32 + half; ++x) grid[static_cast<std::size_t>(y) * 64 + x] = colour;
        }
        christmas_encode_frame(grid, 64, 32, 32, 31, data, f);
    };
    std::vector<std::uint8_t> grey_data, black_data;
    ShapeFrame grey, black;
    lozenge(100, grey_data, grey);
    lozenge(0, black_data, black);
    World w(tf);
    w.state.game_palette = pal;
    Item tile;
    tile.shape = 0x14;
    tile.x = 1064;  // usecode units: world 2128 x 2128
    tile.y = 1064;
    const Item& floor = w.add(tile);
    const View view{-320, 532 - 240};
    const auto draw_item = [&](const Item& item, const ShapeFrame& frame) {
        DrawItem d{};
        d.item = &item;
        d.frame = &frame;
        d.x = item.x * 2;
        d.y = item.y * 2;
        d.z = item.z;
        const ShapeInfo& info = tf[item.shape];
        d.x_left = d.x - info.footpad_x * kFootpadXY;
        d.y_far = d.y - info.footpad_y * kFootpadXY;
        d.z_top = d.z + info.footpad_z * kFootpadZ;
        d.sx = ((d.x - d.y) >> 2) - view.left;
        d.sy = ((d.x + d.y) >> 3) - d.z - view.top;
        d.left = d.sx - frame.xoff;
        d.top = d.sy - frame.yoff;
        d.right = d.left + frame.width;
        d.bottom = d.top + frame.height;
        d.shape_flags = info.flags;
        return d;
    };
    const DrawItem d = draw_item(floor, grey);
    CHECK(d.sx == 320 && d.sy == 240);
    // Its top: the lozenge, not the corners of the picture.
    const auto mid = ChristmasSnow::top_at(d, 320, 224, view.left, view.top);
    CHECK(mid && std::abs(mid->x - 2064) <= 4 && std::abs(mid->y - 2064) <= 4 && mid->z == 0);
    CHECK(!ChristmasSnow::top_at(d, 290, 211, view.left, view.top));
    CHECK(!ChristmasSnow::top_at(d, 350, 238, view.left, view.top));
    // What holds snow.
    CHECK(ChristmasSnow::holds_snow(w, d));
    Item other = tile;
    other.shape = 0x15;
    CHECK(!ChristmasSnow::holds_snow(w, draw_item(w.add(other), grey)));  // glass
    other.shape = 0x16;
    CHECK(!ChristmasSnow::holds_snow(w, draw_item(w.add(other), grey)));  // not fixed
    other.shape = 0x14;
    other.id = 0;
    CHECK(!ChristmasSnow::holds_snow(w, draw_item(other, grey)));  // debris, a tree
    Item npc = tile;
    npc.id = 5;
    CHECK(!ChristmasSnow::holds_snow(w, draw_item(npc, grey)));
    std::vector<std::uint8_t> tall_data;
    ShapeFrame tall;
    christmas_encode_frame(std::vector<int>(10 * 60, 100), 10, 60, 5, 59, tall_data, tall);
    CHECK(!ChristmasSnow::holds_snow(w, draw_item(floor, tall)));  // a sprite taller than its box

    // At first, no snow; minutes later, drifts over about kMaxCover of the top.
    const auto painted = [&](ChristmasSnow& snow, const DrawItem& item, std::uint32_t ticks, int& inside,
                             int& outside) {
        Surface8 screen(640, 480, 7);
        item.frame->draw(screen, item.sx, item.sy, false);
        const Surface8 before = screen;
        snow.prepare(w, {item}, ticks, view.left, view.top);
        snow.cover(screen, item);
        inside = outside = 0;
        for (int y = 0; y < 480; ++y) {
            for (int x = 0; x < 640; ++x) {
                const std::size_t i = static_cast<std::size_t>(y) * 640 + x;
                if (screen.pixels[i] == before.pixels[i]) continue;
                (before.pixels[i] == 7 ? outside : inside)++;
                CHECK(screen.pixels[i] > before.pixels[i]);  // whiter
            }
        }
    };
    ChristmasSnow snow;
    int inside = 0, outside = 0;
    painted(snow, d, 600, inside, outside);
    CHECK(inside == 0 && outside == 0 && snow.cover_share() == 0);
    painted(snow, d, 600 + 60 * 30, inside, outside);
    const int early = inside;
    const double early_share = snow.cover_share();
    CHECK(outside == 0 && early_share > 0.1 && early_share < 0.2);
    snow.age(3600);
    painted(snow, d, 600 + 60 * 30, inside, outside);
    CHECK(inside > early && outside == 0);
    CHECK(snow.cover_share() > 0.59 && snow.cover_share() <= ChristmasSnow::kMaxCover);
    // Over a large floor, about that share of it.
    int covered = 0, points = 0;
    for (std::int32_t y = 0; y < 4096; y += 16) {
        for (std::int32_t x = 0; x < 4096; x += 16) {
            ++points;
            covered += snow.level(x, y, 0) > 0;
        }
    }
    CHECK(std::abs(double(covered) / points - snow.cover_share()) < 0.05);
    // Never on the black floors over the rooms not entered yet.
    painted(snow, draw_item(floor, black), 600 + 60 * 30, inside, outside);
    CHECK(inside == 0 && outside == 0);
    // An actor walking over it leaves tracks; under them, less snow.
    Item walker;
    walker.id = 1;  // an actor: ids 1..255
    walker.shape = 0x14;
    walker.y = 1064;
    constexpr std::uint32_t kLast = 600 + 60 * 30 + 59 * 6;
    for (std::uint32_t t = 0; t < 60; ++t) {
        walker.x = static_cast<std::int32_t>(1040 + t);
        snow.prepare(w, {d, draw_item(walker, grey)}, 600 + 60 * 30 + t * 6, view.left, view.top);
    }
    CHECK(snow.tracks().size() >= 4);
    for (const ChristmasSnow::Track& t : snow.tracks()) CHECK(t.x >= 2000 && t.x <= 2140 && std::abs(t.y - 2064) <= 8);
    int snowy = 0;
    {
        Surface8 with_tracks(640, 480, 7);
        d.frame->draw(with_tracks, d.sx, d.sy, false);
        snow.cover(with_tracks, d);
        ChristmasSnow fresh;
        Surface8 without(640, 480, 7);
        d.frame->draw(without, d.sx, d.sy, false);
        fresh.prepare(w, {d}, kLast, view.left, view.top);
        fresh.age(3600);
        fresh.prepare(w, {d}, kLast, view.left, view.top);
        fresh.cover(without, d);
        int less = 0, more = 0;
        for (std::size_t i = 0; i < without.pixels.size(); ++i) {
            less += with_tracks.pixels[i] < without.pixels[i];
            more += with_tracks.pixels[i] > without.pixels[i];
        }
        snowy = less;
        CHECK(more == 0);
    }
    CHECK(snowy > 0);
}

// The Christmas mode (christmas_rockets.hpp): the rockets in flight are
// baubles in the game palette, the bells ring with them, a firework bursts
// where they land, its pops heard and seen at the same moments, and burns out.
void test_christmas_rockets() {
    Item rocket;
    rocket.shape = kProjectileShape;
    rocket.frame = 0x11;
    CHECK(is_rocket_sprite(rocket));
    rocket.frame = 0x20;
    CHECK(is_rocket_sprite(rocket));
    rocket.frame = 0x21;
    CHECK(!is_rocket_sprite(rocket));
    rocket.frame = 0;
    CHECK(!is_rocket_sprite(rocket));
    CHECK(is_rocket_fire_type(3) && is_rocket_fire_type(9) && is_rocket_fire_type(10));
    CHECK(!is_rocket_fire_type(2) && !is_rocket_fire_type(4) && !is_rocket_fire_type(0xE));

    // The pops: after the bang, before the end of the crackle, in order.
    const std::vector<double>& pops = crackle_pops();
    CHECK(pops.size() >= 40 && pops.size() <= 200);
    CHECK(std::is_sorted(pops.begin(), pops.end()));
    CHECK(pops.front() >= 0.3 && pops.back() < 2.0);
    const std::vector<std::int8_t>& crackle = crackle_sound();
    CHECK(crackle.size() == static_cast<std::size_t>(2.3 * kCrackleRate));
    // Loud on a pop, nearly silent before the first.
    const auto loudest = [&](double from, double to) {
        int most = 0;
        for (auto i = static_cast<std::size_t>(from * kCrackleRate); i < static_cast<std::size_t>(to * kCrackleRate); ++i)
            most = std::max(most, std::abs(int{crackle[i]}));
        return most;
    };
    CHECK(loudest(pops[0], pops[0] + 0.003) > 30);
    CHECK(loudest(0.0, 0.2) < 12);

    // A grey ramp for a palette: the baubles take its nearest colours, never
    // the cycled entries 1..14 nor 255.
    Palette pal;
    for (int i = 0; i < 256; ++i) {
        pal.colors[static_cast<std::size_t>(i)] = Rgb{static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(i / 2),
                                                     static_cast<std::uint8_t>(255 - i)};
    }
    ChristmasRockets xmas;
    const ShapeFrame& red = xmas.bauble(4, pal);
    CHECK(red.width == 11 && red.height == 14);
    CHECK(red.runs_match_width());
    int drawn = 0;
    for (int y = 0; y < red.height; ++y)
        for (int x = 0; x < red.width; ++x)
            if (const int c = red.pixel(x, y); c >= 0) {
                ++drawn;
                CHECK(c >= 15 && c <= 254);
            }
    CHECK(drawn > 80);
    CHECK(&xmas.bauble(8, pal) == &red && &xmas.bauble(5, pal) != &red);
    // A display list: the rocket is dressed as a bauble, the rest is left alone.
    Item other;
    other.shape = 0x100;
    rocket.id = 9;
    rocket.frame = 0x13;
    ShapeFrame plain;
    std::vector<DrawItem> list(2);
    list[0].item = &other;
    list[0].frame = &plain;
    list[1].item = &rocket;
    list[1].frame = &plain;
    list[1].sx = 100;
    list[1].sy = 50;
    list[1].mirrored = true;
    xmas.dress(list, pal);
    CHECK(list[0].frame == &plain);
    CHECK(list[1].frame == &xmas.bauble(9, pal) && !list[1].mirrored);
    CHECK(list[1].left == 95 && list[1].top == 42 && list[1].right == 106 && list[1].bottom == 56);

    // The energy shots (fire types 5, 6, 0xE, 0xF) are candy canes; not the
    // rockets, the bullets' frame 0 nor other shapes.
    Item shot;
    shot.shape = kProjectileShape;
    for (const int frame : {0x01, 0x10, 0x46, 0x47, 0x4B, 0x4C}) {
        shot.frame = static_cast<std::uint16_t>(frame);
        CHECK(is_energy_shot_sprite(shot));
    }
    for (const int frame : {0x00, 0x11, 0x20, 0x45, 0x4D}) {
        shot.frame = static_cast<std::uint16_t>(frame);
        CHECK(!is_energy_shot_sprite(shot));
    }
    shot.frame = 0x46;
    other.frame = 0x46;
    CHECK(!is_energy_shot_sprite(other));
    // Red and white (a palette of a red ramp, 15..134, and a grey one), every
    // angle different.
    Palette cane_pal;
    for (int i = 0; i < 256; ++i) {
        const auto v = static_cast<std::uint8_t>(i < 135 ? (i - 15) * 2 + 10 : (i - 135) * 2 + 15);
        cane_pal.colors[static_cast<std::size_t>(i)] = i < 135 ? Rgb{v, 0, 0} : Rgb{v, v, v};
    }
    ChristmasRockets canes;
    const ShapeFrame& cane = canes.candy_cane(0, cane_pal);
    CHECK(cane.width == ChristmasRockets::kCaneSize && cane.height == ChristmasRockets::kCaneSize);
    CHECK(cane.xoff == ChristmasRockets::kCaneSize / 2 && cane.yoff == ChristmasRockets::kCaneSize / 2);
    CHECK(&canes.candy_cane(ChristmasRockets::kCaneTurns, cane_pal) == &cane &&
          &canes.candy_cane(-1, cane_pal) == &canes.candy_cane(15, cane_pal));
    for (int turn = 0; turn < ChristmasRockets::kCaneTurns; ++turn) {
        const ShapeFrame& f = canes.candy_cane(turn, cane_pal);
        CHECK(f.runs_match_width());
        int pixels = 0, reds = 0, whites = 0, top = f.height, bottom = -1, left = f.width, right = -1;
        for (int y = 0; y < f.height; ++y)
            for (int x = 0; x < f.width; ++x)
                if (const int c = f.pixel(x, y); c >= 0) {
                    ++pixels;
                    CHECK(c >= 15 && c <= 254);
                    reds += c < 135;
                    whites += c >= 135;
                    top = std::min(top, y);
                    bottom = std::max(bottom, y);
                    left = std::min(left, x);
                    right = std::max(right, x);
                }
        CHECK(pixels > 50 && pixels < 120);
        CHECK(reds > 10 && whites > 10);
        CHECK(std::max(bottom - top, right - left) >= 13);  // the cane at any angle
    }
    for (int turn = 1; turn < ChristmasRockets::kCaneTurns; ++turn) {
        const ShapeFrame& f = canes.candy_cane(turn, cane_pal);
        CHECK(!std::equal(cane.rle.begin(), cane.rle.end(), f.rle.begin(), f.rle.end()));
    }
    // It turns with the ticks, a 16th every 3, each from its own angle.
    CHECK(ChristmasRockets::cane_turn(7, 0) == ChristmasRockets::cane_turn(7, 2));
    CHECK(ChristmasRockets::cane_turn(7, 3) == (ChristmasRockets::cane_turn(7, 0) + 1) % 16);
    CHECK(ChristmasRockets::cane_turn(7, 0) != ChristmasRockets::cane_turn(8, 0));
    shot.id = 7;
    list.push_back({});
    list[2].item = &shot;
    list[2].frame = &plain;
    list[2].sx = 200;
    list[2].sy = 80;
    list[2].mirrored = true;
    list[1].frame = &plain;
    xmas.dress(list, pal, 30);
    CHECK(list[0].frame == &plain);
    CHECK(list[1].frame == &xmas.bauble(9, pal));
    CHECK(list[2].frame == &xmas.candy_cane(ChristmasRockets::cane_turn(7, 30), pal) && !list[2].mirrored);
    CHECK(list[2].left == 190 && list[2].top == 70 && list[2].right == 211 && list[2].bottom == 91);

    // A burst: its sparks fly out, the pops flash, it burns out.
    World w;
    CHECK(!xmas.active());
    xmas.burst(w, nullptr, {1000, 1000, 40});
    CHECK(xmas.active() && xmas.bursts().size() == 1);
    CHECK(xmas.bursts()[0].sparks.size() == ChristmasRockets::kSparks);
    CHECK(!xmas.lights().empty());
    double widest = 0;
    std::size_t flashes = 0, most_flashes = 0;
    for (int f = 0; f < 60 * 3 && xmas.active(); ++f) {
        xmas.advance(1.0 / 60);
        for (const ChristmasRockets::Burst& b : xmas.bursts())
            for (const ChristmasRockets::Spark& s : b.sparks) widest = std::max(widest, std::hypot(s.x - 1000, s.y - 1000));
        most_flashes = std::max(most_flashes, xmas.glitter().size());
        if (!xmas.bursts().empty()) flashes = xmas.bursts()[0].next_pop;
    }
    CHECK(!xmas.active());
    CHECK(widest > 120 && widest < 260);
    CHECK(flashes == pops.size() && most_flashes >= 2);
    // Drawn: the sparks light the picture, never where the interface covers it.
    xmas.burst(w, nullptr, {1000, 1000, 40});
    xmas.advance(0.3);
    const int width = 320, height = 240, left = (1000 - 1000) / 2 - width / 2, top = (1000 + 1000) / 4 - 80 - height / 2;
    std::vector<std::uint32_t> argb(static_cast<std::size_t>(width) * height, 0xFF000000u);
    std::vector<std::uint8_t> world_layer(argb.size(), 0), final_layer(argb.size(), 0);
    for (int x = 0; x < width; ++x) final_layer[static_cast<std::size_t>(height / 2) * width + x] = 1;
    xmas.draw(argb.data(), width, height, left, top, world_layer.data(), final_layer.data());
    int lit = 0;
    for (const std::uint32_t c : argb) lit += (c & 0xFFFFFF) != 0;
    CHECK(lit > 200);
    for (int x = 0; x < width; ++x) CHECK(argb[static_cast<std::size_t>(height / 2) * width + x] == 0xFF000000u);
    xmas.clear(nullptr);
    CHECK(!xmas.active() && xmas.lights().empty());
}

void test_save_fresh_slots() {
    World w;
    for (int i = 0; i < 3; ++i) {
        Item item;
        item.shape = 0x30;
        item.x = 1000 + 32 * i;
        item.y = 1000;
        w.add(std::move(item));
    }
    w.destroy(kFirstItemId + 1);
    const auto path = std::filesystem::temp_directory_path() / "crusader_fresh_slots.flx";
    auto reload = [&](std::vector<std::uint8_t> table) {
        FlexWriter out(2);
        out.add(0, table);
        out.add(1, w.saved_item_lists());
        out.write(path);
        World loaded;
        loaded.load_saved_items(FlexArchive::open(path));
        return loaded;
    };
    auto same_lists = [&](const World& loaded) {
        return loaded.item_count() == w.item_count() && loaded.free_items().ids == w.free_items().ids &&
               loaded.free_npcs().ids == w.free_npcs().ids;
    };
    const auto table = w.saved_item_table();
    const std::size_t array9 = kItemSlots * (2 + 2 + 1 + 2 + 1 + 2 + 2 + 1 + 1);
    auto chain_length = [&](const World::FreeSlots& list) {
        std::size_t n = 0;
        for (ObjId id = list.ids.front(); id != 0 && n <= kItemSlots; ++n)
            id = static_cast<ObjId>(table[array9 + 2 * id] | table[array9 + 2 * id + 1] << 8);
        return n;
    };
    CHECK(chain_length(w.free_items()) == w.free_items().ids.size());
    CHECK(chain_length(w.free_npcs()) == w.free_npcs().ids.size());
    CHECK(same_lists(reload(table)));

    // The old writing: array 9 left at 0 past the first never-used slots.
    auto broken = table;
    for (ObjId id : {ObjId{kFirstItemId + 10}, ObjId{20}}) {
        broken[array9 + 2 * id] = 0;
        broken[array9 + 2 * id + 1] = 0;
    }
    const World repaired = reload(broken);
    CHECK(same_lists(repaired));
    std::printf("fresh slots: %zu items and %zu NPC slots free after reloading, %zu and %zu from a cut chain\n",
                w.free_items().ids.size(), w.free_npcs().ids.size(), repaired.free_items().ids.size(),
                repaired.free_npcs().ids.size());
    std::filesystem::remove(path);
}

// The rail gun's beam (rail_beam.hpp) bends the picture round it: a
// chequered picture changes near the beam, beyond the reach of its light, but
// not beyond the distortion's, nor where something covers the world; nothing
// is left once it is over.
void test_rail_distortion() {
    constexpr int kW = 400, kH = 300;
    RailBeams beams;
    // Straight to the right on the screen, at y = 150.
    beams.add({350, 250, 0}, {750, -150, 0}, {});
    beams.advance(0.2);
    std::vector<std::uint8_t> world(kW * kH, 1), shown = world;
    for (int y = 0; y < kH; ++y) shown[static_cast<std::size_t>(y) * kW + 260] = 2;  // a window's edge
    std::vector<std::uint32_t> picture(kW * kH, 0xFF404040u);
    for (int y = 0; y < kH; ++y) {
        for (int x = 0; x < kW; ++x) {
            if ((x / 4 + y / 4) % 2) picture[static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)] = 0xFFC0C0C0u;
        }
    }
    std::vector<std::uint32_t> drawn = picture;
    beams.draw(drawn.data(), kW, kH, 0, 0, world.data(), shown.data());
    // Some way off the beam, where its light does not reach: moved.
    int near_beam = 0, far = 0, covered = 0;
    for (int y = 0; y < kH; ++y) {
        for (int x = 0; x < kW; ++x) {
            const std::size_t i = static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x);
            const int d = std::abs(y - 150);
            if (drawn[i] == picture[i]) continue;
            near_beam += d > 35 && d < 60;
            far += d > 82;
            covered += x == 260;
        }
    }
    CHECK(near_beam > 1000);
    CHECK(far == 0 && covered == 0);
    beams.advance(RailBeams::kHelixLife);
    CHECK(!beams.active());
}

}  // namespace

// Port addition: the impact marks (damage_marks.hpp).
void test_impact_marks() {
    CHECK(mark_kind(1) == MarkKind::Bullet && mark_kind(0xD) == MarkKind::Bullet);
    CHECK(mark_kind(3) == MarkKind::Scorch && mark_kind(0xA) == MarkKind::Scorch);  // they splash
    CHECK(mark_kind(6) == MarkKind::Burn && mark_kind(7) == MarkKind::Burn);

    // A grey ramp: darker colours, never a cycled one (1..14) nor 0xFF.
    Palette pal;
    for (int c = 0; c < 256; ++c) {
        const auto v = static_cast<std::uint8_t>(c);
        pal.colors[c] = {v, v, v};
    }
    const auto half = shade_table(pal, 50);
    CHECK(half[200] == 100 && half[100] == 50 && half[20] == 15 && half[5] == 5);
    for (int c = 0; c < 256; ++c)
        CHECK(half[c] <= c && (half[c] == c || half[c] > 14 || half[c] == 0) && half[c] != 0xFF);

    CHECK(mark_pattern(MarkKind::Bullet, 1, false, 0).size() >= 3);
    const auto wall = mark_pattern(MarkKind::Scorch, 12, false, 7), floor = mark_pattern(MarkKind::Scorch, 12, true, 7);
    CHECK(!wall.empty() && floor.size() < wall.size());
    for (const MarkPixel& px : floor) CHECK(std::abs(px.dy) <= 6 && std::abs(px.dx) <= 12 && px.shade <= 3);

    // Shape 6: a box of 2 x 3 x 4 footpads (32 x 48 x 32 units); shape 8 a
    // flat floor of 4 x 4.
    std::vector<ShapeInfo> tf = test_typeflags();
    tf[8].footpad_x = 4;
    tf[8].footpad_y = 4;
    tf[9].flags = ShapeInfo::kTranslucent;
    World w(tf);
    const auto place = [&](std::uint16_t shape, std::int32_t x, std::int32_t y, std::int32_t z) {
        const ObjId id = w.create(shape, 0);
        w.pop_to_coords(x, y, z);
        return id;
    };
    const ObjId crate = place(6, 1000, 1000, 0);
    const ObjId floor_tile = place(8, 1200, 1200, 0);
    const ObjId glass = place(9, 1400, 1000, 0);

    DamageMarks marks;
    // A bullet stopped in front of the +x face: marked where it hit, its
    // screen offset from the crate's anchor.
    marks.record(w, crate, {1004, 990, 16}, 1);
    CHECK(marks.size() == 1);
    if (marks.size() == 1) {
        const DamageMarks::Mark& m = marks.marks().front();
        CHECK(m.host == crate && m.kind == MarkKind::Bullet && !m.flat);
        CHECK(m.dx == ((1000 - 990) >> 1) - 0 && m.dy == ((1000 + 990) >> 2) - 16 - ((2000 >> 2) - 0));
    }
    // From behind (the -x face, unseen), on a translucent item: no mark.
    marks.record(w, crate, {1000 - 32 - 8, 990, 16}, 1);
    marks.record(w, glass, {1404, 990, 16}, 1);
    CHECK(marks.size() == 1);
    // On nothing, over the floor: on the floor, flat.
    marks.record(w, 0, {1150, 1150, 0}, 0x14);
    CHECK(marks.size() == 2 && marks.marks().back().host == floor_tile && marks.marks().back().flat &&
          marks.marks().back().kind == MarkKind::Burn);
    // In the air: nothing.
    marks.record(w, 0, {1150, 1150, 60}, 1);
    CHECK(marks.size() == 2);
    // An explosion in front of the crate, over the floor: a scorch on each,
    // none on an NPC; on the floor centred under the blast, squashed.
    Item npc;
    npc.id = 5;
    npc.shape = 6;
    npc.x = 1010;
    npc.y = 1020;
    w.add_with_id(npc);
    const ObjId floor_near = place(8, 1064, 1064, 0);
    marks.record(w, 0, {1012, 1012, 8}, 3);
    std::set<ObjId> scorched;
    for (const auto& m : marks.marks())
        if (m.kind == MarkKind::Scorch) scorched.insert(m.host);
    CHECK(scorched.count(crate) == 1 && scorched.count(floor_near) == 1 && scorched.count(5) == 0);
    for (const auto& m : marks.marks()) {
        if (m.kind != MarkKind::Scorch || m.host != floor_near) continue;
        CHECK(m.flat && m.dx == ((1012 - 1012) >> 1) - 0 && m.dy == ((2024 >> 2) - 0) - (2128 >> 2));
    }

    // Drawn inside the host's opaque pixels only, darker: the frame's
    // opaque columns are screen x 28..31, rows 28..35; the hole is at
    // (32..33, 32..33), its rim at x 31 or 34.
    DamageMarks one;
    one.record(w, crate, {1004, 990, 16}, 1);
    one.prepare(w, pal);
    CHECK(one.size() == 1);
    const int mdx = one.marks().front().dx, mdy = one.marks().front().dy;
    std::vector<std::uint8_t> rle;
    ShapeFrame frame;
    frame.width = 8;
    frame.height = 8;
    frame.xoff = (32 - mdx) - 28;
    frame.yoff = (32 - mdy) - 28;
    for (int y = 0; y < 8; ++y) {
        frame.lines.push_back(static_cast<std::uint32_t>(rle.size()));
        rle.insert(rle.end(), {0, 4, 200, 200, 200, 200, 4});
    }
    frame.rle = rle;
    Surface8 screen(64, 64, 200);
    DrawItem d{};
    d.item = w.get(crate);
    d.frame = &frame;
    d.sx = 32 - mdx;
    d.sy = 32 - mdy;
    one.draw(screen, d);
    int outside = 0;
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x)
            if (screen.row(y)[x] != 200 && (x < 28 || x > 31 || y < 28 || y > 35)) ++outside;
    CHECK(outside == 0 && screen.row(32)[32] == 200);
    // Over a frame opaque all around it (screen x 31..34), the hole is
    // drawn: almost black.
    ShapeFrame frame2 = frame;
    frame2.width = 4;
    frame2.xoff = (32 - mdx) - 31;
    d.frame = &frame2;
    Surface8 screen2(64, 64, 200);
    one.draw(screen2, d);
    CHECK(screen2.row(32)[32] < 100 && screen2.row(32)[33] < 100);

    // A host that moves loses its marks.
    w.move_item(crate, 1010, 1000, 0);
    one.prepare(w, pal);
    CHECK(one.size() == 0);
}

// Port addition: the blood marks (damage_marks.hpp).
void test_blood_marks() {
    // Grey ramp, one colour the dark red tint of grey 200 lands on exactly.
    Palette pal;
    for (int c = 0; c < 256; ++c) {
        const auto v = static_cast<std::uint8_t>(c);
        pal.colors[c] = {v, v, v};
    }
    pal.colors[50] = {152, 68, 66};  // 200 mixed 68 % with (130, 6, 4)
    CHECK(tint_table(pal, {130, 6, 4}, 68)[200] == 50);
    CHECK(tint_table(pal, {130, 6, 4}, 68)[7] == 7);

    // Patterns: blood shades only; a spray on a wall drips below its splash.
    const auto spray = mark_pattern(MarkKind::BloodSpray, 6, false, 3, 0.0);
    const auto pool = mark_pattern(MarkKind::BloodPool, 10, true, 3, 0.0);
    int lowest = 0;
    for (const MarkPixel& px : spray) {
        CHECK(px.shade >= 4 && px.shade <= 6);
        lowest = std::max(lowest, static_cast<int>(px.dy));
    }
    CHECK(lowest > 6);
    for (const MarkPixel& px : pool) CHECK(px.shade >= 4 && px.shade <= 6 && std::abs(px.dy) <= 10);

    // An NPC (shape 6: 32 x 48 x 32 units) at (1000, 1000), centre (984,
    // 976), on two floor tiles (shape 8, 64 x 64), a wall (shape 10, 16 x 64
    // x 40) behind it towards -x, whose +x face the camera sees.
    std::vector<ShapeInfo> tf = test_typeflags();
    tf[8].footpad_x = 4;
    tf[8].footpad_y = 4;
    tf[10].footpad_x = 1;
    tf[10].footpad_y = 4;
    tf[10].footpad_z = 5;
    World w(tf);
    const auto place = [&](std::uint16_t shape, std::int32_t x, std::int32_t y, std::int32_t z) {
        const ObjId id = w.create(shape, 0);
        w.pop_to_coords(x, y, z);
        return id;
    };
    const ObjId near_tile = place(8, 1000, 1000, 0);
    const ObjId far_tile = place(8, 936, 1000, 0);
    const ObjId wall = place(10, 940, 1010, 0);
    Item npc;
    npc.id = 7;
    npc.shape = 6;
    npc.x = 1000;
    npc.y = 1000;
    w.add_with_id(npc);
    const auto count = [](const DamageMarks& m, MarkKind kind, ObjId host = 0) {
        int n = 0;
        for (const auto& mark : m.marks()) n += mark.kind == kind && (host == 0 || mark.host == host);
        return n;
    };

    // A robot, an energy weapon: no blood.
    DamageMarks marks;
    marks.bleed(w, Wound{7, 1, 1100, 976, 20, 30, true, false});
    marks.bleed(w, Wound{7, 6, 1100, 976, 20, 30, true, true});
    CHECK(marks.size() == 0);

    // A bullet that kills, shot from +x: a spray on the wall behind, drops
    // on the floor between.
    marks.bleed(w, Wound{7, 1, 1100, 976, 20, 30, true, true});
    CHECK(count(marks, MarkKind::BloodSpray, wall) == 1);
    CHECK(count(marks, MarkKind::BloodDrop) >= 3);
    for (const auto& m : marks.marks()) {
        CHECK(m.kind != MarkKind::BloodDrop || (m.flat && (m.host == near_tile || m.host == far_tile)));
        CHECK(m.kind != MarkKind::BloodSpray || !m.flat);
    }
    // Shot from -x, the blood flies towards +x: the wall is not behind it.
    DamageMarks other;
    other.bleed(w, Wound{7, 1, 800, 976, 20, 30, true, true});
    CHECK(count(other, MarkKind::BloodSpray, wall) == 0);

    // Killed by a blast: a pool under the body and a fan of blood.
    DamageMarks gore;
    gore.bleed(w, Wound{7, 3, 1060, 976, 0, 80, true, true});
    CHECK(count(gore, MarkKind::BloodPool, near_tile) == 1);
    CHECK(count(gore, MarkKind::BloodDrop) + count(gore, MarkKind::BloodSpray) >= 4);
    // A bullet that kills leaves a pool too; the gore mode, more of all.
    CHECK(count(marks, MarkKind::BloodPool) == 1);
    DamageMarks more;
    more.bleed(w, Wound{7, 1, 1100, 976, 20, 30, true, true}, true);
    CHECK(count(more, MarkKind::BloodDrop) > count(marks, MarkKind::BloodDrop));
    CHECK(count(more, MarkKind::BloodSpray, wall) >= 1);
    DamageMarks torn;
    torn.bleed(w, Wound{7, 3, 1060, 976, 0, 80, true, true}, true);
    CHECK(torn.size() > gore.size());

    // The minigun: its bullets taken in a row make a volley, a pause of more
    // than kVolleyGap starts another; each NPC has its own.
    DamageMarks mg;
    CHECK(mg.volley(7, 100) == 1 && mg.volley(7, 103) == 2 && mg.volley(7, 106) == 3);
    CHECK(mg.volley(8, 106) == 1);
    CHECK(mg.volley(7, 106 + DamageMarks::kVolleyGap + 1) == 1);
    // Every bullet bleeds (a rifle's only most of the time), the more of
    // the volley, the more blood.
    const Wound hit{7, 1, 1100, 976, 20, 20, false, true};
    DamageMarks first, tenth, rifle;
    first.bleed(w, hit, false, 1);
    tenth.bleed(w, hit, false, 10);
    rifle.bleed(w, hit);
    CHECK(count(first, MarkKind::BloodSpray, wall) >= 1);
    CHECK(tenth.size() > first.size() && tenth.size() > rifle.size());
    // The burst ending a long volley tears him apart more than the rifle's.
    DamageMarks burst;
    burst.bleed(w, Wound{7, 1, 1100, 976, 20, 20, true, true}, false, 12);
    CHECK(count(burst, MarkKind::BloodPool, near_tile) == 1 && burst.size() > marks.size());
    // A body: the rifle's bullets leave it be, the minigun's riddle it.
    Wound body{7, 1, 1100, 976, 20, 0, false, true};
    body.shooter = 1;
    body.body = true;
    DamageMarks still, riddled;
    still.bleed(w, body);
    riddled.bleed(w, body, false, 8);
    CHECK(still.size() == 0 && riddled.size() > 0);

    // Each option forgets its own marks only: a hole on the wall's +x face
    // goes with the impacts, the blood stays; then the blood goes.
    marks.record(w, wall, {944, 980, 20}, 1);
    const int blood = count(marks, MarkKind::BloodSpray) + count(marks, MarkKind::BloodDrop);
    CHECK(count(marks, MarkKind::Bullet, wall) == 1 && blood > 0);
    marks.prepare(w, pal, false, true);
    CHECK(count(marks, MarkKind::Bullet) == 0 &&
          count(marks, MarkKind::BloodSpray) + count(marks, MarkKind::BloodDrop) == blood);
    marks.prepare(w, pal, true, false);
    CHECK(marks.size() == 0);
}

// Port addition: the ceiling lights (ceiling_lights.hpp), read from their
// JSON files. A kinds file replaces built-in kinds and adds others; a map
// file's lights take their room's kind, or their own, and their own reach;
// each gives a point light, brighter with the ambient light, that lowers the
// ambient light round it. The files shipped: mission 1's map has its lamps,
// others none yet.
void test_ceiling_lights() {
    const auto kinds_doc = parse_json(R"({"kinds": {"neon": {"colour": [0.5, 0.5, 1], "strength": 2},
                                                     "uv": {"colour": [0.6, 0.2, 1], "radius": 500, "dim": 2}}})");
    CHECK(kinds_doc.has_value());
    if (!kinds_doc) return;
    const auto kinds = parse_ceiling_light_kinds(*kinds_doc);
    CHECK(kinds.size() == 6 && kinds[0].name == "warm" && kinds[1].name == "neon" && kinds[5].name == "uv");
    CHECK(kinds[1].strength == 2 && kinds[1].colour.x == 0.5f && kinds[1].radius == 1200);
    CHECK(kinds[5].radius == 500 && kinds[5].dim == 1 && kinds[5].colour.z == 1);
    const auto map_doc = parse_json(R"({"map": 7, "rooms": [
        {"id": "A", "kind": "neon", "lights": [[100, 200, 86], [300, 400, 70, 900, "uv"]]},
        {"id": "B", "lights": [[500, 600, 86, 0, "nothing such"]]},
        {"id": "C", "skip": "small", "lights": []}]})");
    CHECK(map_doc.has_value());
    if (!map_doc) return;
    const auto lights = parse_ceiling_lights(*map_doc, kinds);
    CHECK(lights.size() == 3);
    if (lights.size() != 3) return;
    CHECK(lights[0].kind == 1 && lights[0].x == 100 && lights[0].z == 86 && lights[0].radius == 0);
    CHECK(lights[1].kind == 5 && lights[1].radius == 900 && lights[2].kind == 0);

    set_ceiling_lights_dirs({CRUSADER_CEILING_LIGHTS_DIR});
    const auto& shipped = ceiling_light_kinds();
    CHECK(shipped.size() >= 5 && shipped[0].name == "warm");
    const auto& map1 = ceiling_lights(1);
    CHECK(map1.size() > 100 && ceiling_lights(0).empty() && ceiling_lights(99).empty());
    CHECK(std::all_of(map1.begin(), map1.end(), [](const CeilingLight& l) { return l.z > 40; }));
    if (map1.empty()) return;
    std::vector<PointLight> dark, bright;
    add_ceiling_lights({map1[0]}, 0.0f, dark);
    add_ceiling_lights({map1[0]}, 0.85f, bright);
    CHECK(dark.size() == 1 && bright.size() == 1);
    CHECK(bright[0].color.x > dark[0].color.x && bright[0].dim > 0 && bright[0].radius > 300);
    CHECK(bright[0].pos.x == float(map1[0].x) && bright[0].pos.z == map1[0].z * kLightZScale);
    set_ceiling_lights_dirs({});
}

// Port addition: a muzzle flash goes out of its shooter's box (out_of_box,
// issue #29), so that the shooter casts its shadow.
void test_flash_out_of_box() {
    std::vector<ShapeInfo> tf = test_typeflags();
    tf[10].footpad_x = 2;  // the Silencer's: 64 x 64, 40 high
    tf[10].footpad_y = 2;
    tf[10].footpad_z = 5;
    World w(tf);
    const ObjId id = w.create(10, 0);
    w.pop_to_coords(1000, 1000, 0);  // box x, y 1936..2000 (lighting space), z 0..40
    const float z = 32 * kLightZScale;
    const float d = 0.70710678f;
    const auto near = [](const Vec3& a, const Vec3& b) {
        return std::abs(a.x - b.x) < 0.01f && std::abs(a.y - b.y) < 0.01f && std::abs(a.z - b.z) < 0.01f;
    };
    // Facing away from the camera (-x -y), the flash at the near corner: out
    // through the far corner.
    CHECK(near(out_of_box(w, id, {1995, 1995, z}, {-d, -d, 0}), {1932, 1932, z}));
    // Facing +x: out through the +x face, y kept.
    CHECK(near(out_of_box(w, id, {1990, 1950, z}, {1, 0, 0}), {2004, 1950, z}));
    // Already out (beside the box, over it): as it is.
    CHECK(near(out_of_box(w, id, {2010, 1990, z}, {-1, 0, 0}), {2010, 1990, z}));
    CHECK(near(out_of_box(w, id, {1990, 1990, 50 * kLightZScale}, {1, 0, 0}), {1990, 1990, 50 * kLightZScale}));
    // Flipped, the footpads swap: 3 x 1 becomes 1 x 3.
    tf[11].footpad_x = 3;
    tf[11].footpad_y = 1;
    tf[11].footpad_z = 5;
    World w2(tf);
    const ObjId flipped = w2.create(11, 0);
    w2.pop_to_coords(1000, 1000, 0);
    w2.get(flipped)->flags |= kItemFlipped;  // x 1968..2000, y 1904..2000
    CHECK(near(out_of_box(w2, flipped, {1990, 1990, z}, {0, -1, 0}), {1990, 1900, z}));
    CHECK(near(out_of_box(w2, flipped, {1990, 1990, z}, {-1, 0, 0}), {1964, 1990, z}));
    // No such item: as it is.
    CHECK(near(out_of_box(w, 999, {1995, 1995, z}, {1, 0, 0}), {1995, 1995, z}));
}

// Port addition: soft shadows of a spread source (beam_meets, issue #29): a
// box between the point and the level source meets the beam; one beside it,
// over the source or low beside the point does not.
void test_beam_meets() {
    const Vec3 o{0, 0, 0}, c{0, 0, 500};  // a 400 x 400 source 500 over the point
    CHECK(beam_meets({-10, -10, 200}, {10, 10, 220}, o, c, 200, 200));    // in the middle
    CHECK(beam_meets({150, -10, 400}, {170, 10, 420}, o, c, 200, 200));   // high, near the edge
    CHECK(!beam_meets({150, -10, 50}, {170, 10, 70}, o, c, 200, 200));   // as far out, low
    CHECK(!beam_meets({-10, -10, 600}, {10, 10, 620}, o, c, 200, 200));  // over the source
    CHECK(!beam_meets({500, 500, 0}, {600, 600, 400}, o, c, 200, 200));  // beside
    // A point at the source's height: only boxes at that height.
    CHECK(!beam_meets({-10, -10, 0}, {10, 10, 100}, {0, 0, 500}, {300, 0, 500}, 50, 50));
    CHECK(beam_meets({100, -10, 450}, {120, 10, 550}, {0, 0, 500}, {300, 0, 500}, 50, 50));
}

// Port addition: the casings (casings.hpp).
void test_casings() {
    // BA-40 / BA-41 (0xB), RP-22 / RP-32 (1): casings; SG-A1 (2), AC-88 (0xD):
    // shells; explosives (AR-7 0xA, GL-303 3) and energy weapons: none.
    CHECK(ejection_of(0xB) == Ejection::Casing && ejection_of(1) == Ejection::Casing);
    CHECK(ejection_of(2) == Ejection::Shell && ejection_of(0xD) == Ejection::Shell);
    CHECK(ejection_of(0xA) == Ejection::None && ejection_of(3) == Ejection::None && ejection_of(6) == Ejection::None);
    // Lying: a casing of two brass pixels, a shell of three (its head
    // brass), each with a pixel of shadow.
    for (std::uint32_t seed = 0; seed < 4; ++seed) {
        const auto casing = mark_pattern(MarkKind::Casing, 1, true, seed);
        const auto shell = mark_pattern(MarkKind::Shell, 1, true, seed);
        CHECK(casing.size() == 3 && shell.size() == 4);
        CHECK(casing[0].shade == DamageMarks::kBrassLight && casing[2].shade == 1);
        CHECK(shell[1].shade == DamageMarks::kShellRed && shell[2].shade == DamageMarks::kBrass);
    }

    // A floor of 5 x 5 tiles (shape 8, 64 x 64) over x, y 832..1152; the
    // shooter (shape 6) at (1000, 1000), another at (3000, 3000) over nothing.
    std::vector<ShapeInfo> tf = test_typeflags();
    tf[8].footpad_x = 4;
    tf[8].footpad_y = 4;
    World w(tf);
    const auto place = [&](std::uint16_t shape, std::int32_t x, std::int32_t y, std::int32_t z) {
        const ObjId id = w.create(shape, 0);
        w.pop_to_coords(x, y, z);
        return id;
    };
    for (int i = 0; i < 5; ++i)
        for (int j = 0; j < 5; ++j) place(8, 896 + 64 * i, 896 + 64 * j, 0);
    const ObjId shooter = place(6, 1000, 1000, 0);
    const ObjId alone = place(6, 3000, 3000, 0);
    const auto count = [](const DamageMarks& m, MarkKind kind) {
        return std::count_if(m.marks().begin(), m.marks().end(), [&](const auto& k) { return k.kind == kind; });
    };

    // Facing +x (direction 4): out to the right (+y), a little back, up;
    // then down on the floor, a casing mark.
    Casings casings;
    DamageMarks marks;
    casings.eject(w, shooter, 16, 0, 24, 4, Ejection::Casing, 100);
    casings.eject(w, shooter, 16, 0, 24, 4, Ejection::None, 100);
    CHECK(casings.flying().size() == 1);
    casings.advance(w, 110, marks);
    CHECK(casings.flying().size() == 1);
    if (casings.flying().size() == 1) {
        const Casings::Flying& f = casings.flying().front();
        CHECK(f.y > 1005 && f.x < 1009.6 && f.z > 24 && f.ground == 0 && f.age == 10);
    }
    casings.advance(w, 300, marks);
    CHECK(casings.flying().empty() && marks.size() == 1 && count(marks, MarkKind::Casing) == 1);
    if (marks.size() == 1) CHECK(marks.marks().front().flat && w.get(marks.marks().front().host)->shape == 8);
    // A shell; nothing where there is no floor; nothing when time went back.
    casings.eject(w, shooter, 16, 0, 24, 4, Ejection::Shell, 300);
    casings.eject(w, alone, 16, 0, 24, 4, Ejection::Casing, 300);
    casings.advance(w, 500, marks);
    CHECK(casings.flying().empty() && count(marks, MarkKind::Shell) == 1 && marks.size() == 2);
    casings.eject(w, shooter, 16, 0, 24, 4, Ejection::Casing, 600);
    casings.advance(w, 400, marks);
    CHECK(casings.flying().empty() && marks.size() == 2);

    // Drawn in flight next to its shooter, in brass; not with another item.
    Palette pal;
    for (int c = 0; c < 256; ++c) {
        const auto v = static_cast<std::uint8_t>(c);
        pal.colors[c] = {v, v, v};
    }
    marks.prepare(w, pal);
    casings.eject(w, shooter, 16, 0, 24, 4, Ejection::Casing, 700);
    casings.advance(w, 702, marks);
    Surface8 screen(64, 64, 200);
    DrawItem d{};
    d.item = w.get(alone);
    d.sx = 32;
    d.sy = 32;
    casings.draw(screen, d, marks);
    const auto changed = [&] {
        int n = 0;
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x) n += screen.row(y)[x] != 200;
        return n;
    };
    CHECK(changed() == 0);
    d.item = w.get(shooter);
    casings.draw(screen, d, marks);
    CHECK(changed() == 2);

    // At most kMaxCasings on the floor, the oldest go; the other marks stay.
    marks.record(w, 0, {1000, 1000, 0}, 1);
    for (std::uint32_t k = 0; k < DamageMarks::kMaxCasings + 20; ++k)
        marks.lay_casing(w, {960 + static_cast<std::int32_t>(k % 64), 1000, 0}, false, k);
    CHECK(count(marks, MarkKind::Casing) + count(marks, MarkKind::Shell) ==
              static_cast<std::ptrdiff_t>(DamageMarks::kMaxCasings) &&
          count(marks, MarkKind::Bullet) == 1);
    // Switched off, the casings go, the rest stays.
    marks.prepare(w, pal, true, true, false);
    CHECK(count(marks, MarkKind::Casing) + count(marks, MarkKind::Shell) == 0 && count(marks, MarkKind::Bullet) == 1);

    // The landing sounds (the port's own samples, tag Casings::kLandingTag):
    // only with the ask and with audio, one drop at a time.
    {
        // Without the ask: lands as silently as it flies.
        Audio audio(SoundFlex{});
        w.set_audio(&audio);
        Casings quiet;
        DamageMarks m2;
        quiet.eject(w, shooter, 16, 0, 24, 4, Ejection::Casing, 5000);
        quiet.advance(w, 5100, m2);
        CHECK(quiet.flying().empty() && count(m2, MarkKind::Casing) == 1);
        CHECK(audio.voices.handle_playing(Casings::kLandingTag) == SoundManager::kNoHandle);
        w.set_audio(nullptr);
    }
    {
        // Without audio: silent even when asked.
        Audio audio(SoundFlex{});  // not the world's
        Casings mute;
        DamageMarks m2;
        mute.eject(w, shooter, 16, 0, 24, 4, Ejection::Casing, 7000);
        mute.advance(w, 7100, m2, true);
        CHECK(mute.flying().empty() && count(m2, MarkKind::Casing) == 1);
        CHECK(audio.voices.handle_playing(Casings::kLandingTag) == SoundManager::kNoHandle);
    }
    {
        // With the ask and audio: the drop sounds when it lands.
        Audio audio(SoundFlex{});
        w.set_audio(&audio);
        Casings loud;
        DamageMarks m2;
        loud.eject(w, shooter, 16, 0, 24, 4, Ejection::Casing, 6000);
        std::uint32_t landed = 0;
        for (std::uint32_t t = 6001; t <= 6000 + Casings::kMaxTicks && !loud.flying().empty(); ++t) {
            loud.advance(w, t, m2, true);
            if (loud.flying().empty()) landed = t;
        }
        CHECK(landed != 0);
        CHECK(audio.voices.handle_playing(Casings::kLandingTag) != SoundManager::kNoHandle);
        w.set_audio(nullptr);
    }
    {
        // A minigun's rate: two drops landing in the same step sound once;
        // one landing kSoundGap ticks or more later sounds again.
        Audio audio(SoundFlex{});
        w.set_audio(&audio);
        const auto sounding = [&] {
            int n = 0;
            for (int v = 0; v < SoundManager::kOneShotVoices; ++v) n += audio.mixer.busy(v) ? 1 : 0;
            return n;
        };
        Casings burst;
        DamageMarks m2;
        burst.eject(w, shooter, 16, 0, 24, 4, Ejection::Casing, 8000);
        burst.eject(w, shooter, 16, 0, 24, 4, Ejection::Casing, 8000);
        burst.advance(w, 8100, m2, true);  // both landed by then
        CHECK(burst.flying().empty() && count(m2, MarkKind::Casing) == 2);
        CHECK(sounding() == 1);
        burst.eject(w, shooter, 16, 0, 24, 4, Ejection::Casing, 8200);
        for (std::uint32_t t = 8201; t <= 8200 + Casings::kMaxTicks && !burst.flying().empty(); ++t)
            burst.advance(w, t, m2, true);
        CHECK(burst.flying().empty());
        CHECK(sounding() == 2);
        w.set_audio(nullptr);
    }
}

int main() {
    test_rail_distortion();
    test_impact_marks();
    test_blood_marks();
    test_casings();
    test_flash_out_of_box();
    test_beam_meets();
    test_ceiling_lights();
    test_typeflag_decode();
    test_world_ids();
    test_create_npc_reuses_a_slot();
    test_created_npc_teleport();
    test_stale_npc_cell_chain();
    test_item_intrinsics();
    test_item_cast_argument();
    test_stasis_leaves_combat();
    test_pending_stack();
    test_position_intrinsics();
    test_fast_area();
    test_directions();
    test_on_screen();
    test_item_search();
    test_surface_search();
    test_footprint_intrinsics();
    test_collisions();
    test_walk_alignment();
    test_pathfinder_test_walk();
    test_pathfinder_follows_wall();
    test_walk_activity_blocked();
    test_scripted_camera();
    test_support_and_fall();
    test_gravity_step();
    test_gravity_step();
    test_random_range();
    test_save_fresh_slots();
    test_christmas_rockets();
    test_christmas_trees();
    test_christmas_snow();
    std::printf(failures ? "%d failure(s)\n" : "all world checks passed\n", failures);
    return failures ? 1 : 0;
}
