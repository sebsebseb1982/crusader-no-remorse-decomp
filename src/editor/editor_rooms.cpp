// The editor's rooms (Rooms tab, handles, door tool) and the drag and drop
// from the palettes. The model is generator/room_kit.hpp.

#include "editor/editor_app.hpp"

#include "core/language.hpp"
#include "core/shape.hpp"
#include "core/surface.hpp"

#include <SDL.h>
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace crusader::editor {

namespace {

constexpr float kHandleReach = 14.0f;  // pixels from a handle's centre
constexpr std::int32_t kRoomStep = 16; // rooms keep to the footprint grid

ImTextureID tex_id(SDL_Texture* t) { return static_cast<ImTextureID>(reinterpret_cast<std::intptr_t>(t)); }

std::int32_t to_step(std::int32_t v) {
    return static_cast<std::int32_t>(std::lround(static_cast<double>(v) / kRoomStep)) * kRoomStep;
}

const char* theme_label(int theme) {
    switch (theme) {
        case gen::kStorage: return tr("entrepôt", "storage");
        case gen::kOffice: return tr("bureaux", "offices");
        case gen::kMachines: return tr("machines", "machines");
        case gen::kSecurity: return tr("sécurité", "security");
        default: return tr("peu importe", "any");
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// Drag and drop

bool EditorApp::pointer_over_view() const {
    const ImVec2 m = ImGui::GetIO().MousePos;
    if (m.x < view_x_ || m.y < view_y_ || m.x >= view_x_ + view_w_ || m.y >= view_y_ + view_h_) return false;
    // (While a palette's item is held, ImGui wants the mouse everywhere.)
    return !ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
           (brush_dragged_ || !ImGui::GetIO().WantCaptureMouse);
}

bool EditorApp::palette_drag(const Brush& brush) {
    if (brush_dragged_ || drag_cancelled_) return false;
    if (!ImGui::IsItemActive() || !ImGui::IsMouseDragging(ImGuiMouseButton_Left, 6.0f)) return false;
    brush_ = brush;
    brush_dragged_ = true;
    link_source_ = 0;
    return true;
}

Point3 EditorApp::drop_point(float mx, float my) const {
    std::int32_t z = work_z_;
    if (land_on_top_ && world_ && brush_.kind != BrushKind::Glob && brush_.kind != BrushKind::Room &&
        brush_.kind != BrushKind::Door) {
        // The surface the pointer shows: the highest solid top along the
        // line of sight (not the top edge of a wall or a railing).
        int best = -1;
        world_->for_each([&](const Item& i) {
            if (i.shape >= typeflags_.size() || i.z > z_cut_) return;
            const ShapeInfo& s = typeflags_[i.shape];
            if (!s.is(ShapeInfo::kSolid) || s.is(ShapeInfo::kEditor) || s.footpad_x < 2 || s.footpad_y < 2) return;
            const int top = i.z + s.footpad_z * 8;
            if (top <= best || top > 255) return;
            const auto [x, y] = to_world(mx, my, top);
            const bool mirrored = (i.flags & kFlagMirrored) != 0;
            const std::int32_t fx = (mirrored ? s.footpad_y : s.footpad_x) * 16, fy = (mirrored ? s.footpad_x : s.footpad_y) * 16;
            if (x > i.x - fx && x <= i.x && y > i.y - fy && y <= i.y) best = top;
        });
        if (best >= 0) z = best;
    }
    const auto [x, y] = to_world(mx, my, z);
    return {snap(x), snap(y), z};
}

// ---------------------------------------------------------------------------
// Rooms: data

const gen::GameData& EditorApp::game_data() {
    if (!generator_data_) generator_data_ = std::make_unique<gen::GameData>(gen::GameData::load(project_->data()));
    return *generator_data_;
}

gen::GlobSource EditorApp::glob_source() {
    return [this](std::uint16_t g) -> const Glob& { return glob_cached(g); };
}

const std::vector<gen::WallPiece>& EditorApp::walls() {
    if (walls_dirty_) {
        walls_ = gen::level_walls(level_, game_data(), glob_source());
        walls_dirty_ = false;
    }
    return walls_;
}

const std::vector<gen::RoomPiece>& EditorApp::rooms_of_look(int look) {
    if (const auto it = look_rooms_.find(look); it != look_rooms_.end()) return it->second;
    std::vector<gen::RoomPiece> rooms;
    for (const int m : gen::donor_maps(game_data(), look)) {
        for (const std::int32_t z : {0, 96}) {
            for (gen::RoomPiece& p : gen::extract_rooms(game_data(), m, z)) {
                if (!gen::complete_room(p) || p.furniture < 2) continue;
                // The same room on a variant of the map (map 60 repeats map 1).
                const bool twin = std::any_of(rooms.begin(), rooms.end(), [&](const gen::RoomPiece& o) {
                    return o.z == p.z && std::abs(o.x0 - p.x0) <= 64 && std::abs(o.y0 - p.y0) <= 64 &&
                           std::abs(o.x1 - p.x1) <= 64 && std::abs(o.y1 - p.y1) <= 64;
                });
                if (!twin) rooms.push_back(std::move(p));
            }
        }
    }
    return look_rooms_[look] = std::move(rooms);
}

const gen::KitRoom& EditorApp::kit_room(const RoomSource& source) {
    if (kit_cache_ && kit_cache_->first == source) return kit_cache_->second;
    gen::KitRoom room;
    if (source.generated) {
        room = gen::generate_room(game_data(), rooms_of_look(source.spec.biome), source.spec);
    } else {
        const auto& rooms = rooms_of_look(source.look);
        if (source.index < rooms.size()) room = gen::room_from_piece(game_data(), rooms[source.index], source.guards);
    }
    kit_cache_ = {source, std::move(room)};
    return kit_cache_->second;
}

EditorApp::Picture EditorApp::render_items(const std::vector<LevelItem>& items, const Point3& origin) {
    Picture picture;
    std::vector<ShapeInfo> flags = typeflags_;
    World world(std::move(flags));
    int l = 1 << 30, t = 1 << 30, r = -(1 << 30), b = -(1 << 30);
    for (const LevelItem& i : items) {
        if (i.shape == 0 || i.shape >= typeflags_.size()) continue;
        Item w;
        w.shape = i.shape, w.frame = i.frame;
        w.x = i.x, w.y = i.y, w.z = i.z & 0xFF;
        w.flags = static_cast<std::uint16_t>(i.flags & ~kFlagContained);
        world.add(std::move(w));
        const ShapeInfo& s = typeflags_[i.shape];
        const int fx = s.footpad_x * 16, fy = s.footpad_y * 16;
        l = std::min(l, (i.x - fx - i.y) / 2), r = std::max(r, (i.x - i.y + fy) / 2);
        t = std::min(t, (i.x - fx + i.y - fy) / 4 - i.z - s.footpad_z * 8), b = std::max(b, (i.x + i.y) / 4 - i.z);
    }
    if (r < l) return picture;
    // (Sprites overflow their box a little.)
    l -= 48, t -= 64, r += 48, b += 48;
    const int sw = std::min(r - l, 4096), sh = std::min(b - t, 4096);
    const auto list = build_display_list(world, *shapes_, View{l, t}, sw, sh);
    // Drawn on two backgrounds: what differs is the background.
    Surface8 one(sw, sh, 0), two(sw, sh, 255);
    draw_display_list(one, list, xform_ ? &*xform_ : nullptr);
    draw_display_list(two, list, xform_ ? &*xform_ : nullptr);
    std::vector<std::uint32_t> px(static_cast<std::size_t>(sw) * sh, 0);
    for (int y = 0; y < sh; ++y) {
        const std::uint8_t *p = one.row(y), *q = two.row(y);
        for (int x = 0; x < sw; ++x) {
            if (p[x] == 0 && q[x] == 255) continue;
            const Rgb& c = palette_.colors[p[x]];
            px[static_cast<std::size_t>(y) * sw + x] =
                0xFF000000u | std::uint32_t{c.b} << 16 | std::uint32_t{c.g} << 8 | c.r;
        }
    }
    picture.texture = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, sw, sh);
    if (picture.texture) {
        SDL_UpdateTexture(picture.texture, nullptr, px.data(), sw * 4);
        SDL_SetTextureBlendMode(picture.texture, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(picture.texture, SDL_ScaleModeLinear);
    }
    picture.w = sw, picture.h = sh;
    picture.ox = (origin.x - origin.y) / 2 - l, picture.oy = (origin.x + origin.y) / 4 - origin.z - t;
    return picture;
}

const EditorApp::Picture& EditorApp::room_picture(const RoomSource& source) {
    if (hand_picture_ && hand_picture_->first == source) return hand_picture_->second;
    if (hand_picture_ && hand_picture_->second.texture) SDL_DestroyTexture(hand_picture_->second.texture);
    const gen::KitRoom& room = kit_room(source);
    hand_picture_ = {source, render_items(room.items, {room.x0, room.y0, room.z})};
    return hand_picture_->second;
}

// ---------------------------------------------------------------------------
// Rooms: placing

void EditorApp::take_room(const RoomSource& source) {
    room_in_hand_ = source;
    link_source_ = 0;
}

std::pair<std::int32_t, std::int32_t> EditorApp::room_place_at(float mx, float my, const gen::KitRoom& room,
                                                               const std::vector<gen::WallPiece>& walls, std::int32_t z,
                                                               bool* snapped) {
    // Held by its middle.
    const auto [wx, wy] = to_world(mx, my, z);
    gen::KitRoom at = room;
    at.items.clear();
    at.move(to_step(wx - (room.x0 + room.x1) / 2), to_step(wy - (room.y0 + room.y1) / 2), z - room.z);
    std::pair<std::int32_t, std::int32_t> d{0, 0};
    if (!ImGui::GetIO().KeyAlt) d = gen::snap_room(walls, at);
    if (snapped) *snapped = d.first || d.second || (!ImGui::GetIO().KeyAlt && gen::beside_wall(walls, at));
    // On the map, walls included.
    const std::int32_t w = room.x1 - room.x0, h = room.y1 - room.y0;
    return {std::clamp(at.x0 + d.first, 256, kMapSize - 256 - w), std::clamp(at.y0 + d.second, 256, kMapSize - 256 - h)};
}

void EditorApp::place_room_at(const RoomSource& source, std::int32_t x, std::int32_t y, std::int32_t z) {
    if (!kit_room(source).valid()) {
        message(tr("Cette salle est vide.", "This room is empty."));
        return;
    }
    push_undo();
    ActiveRoom a;
    a.source = source;
    a.base = level_;
    a.walls = walls();
    a.x = x, a.y = y, a.z = z;
    active_room_ = std::move(a);
    apply_active_room();
}

void EditorApp::apply_active_room() {
    if (!active_room_) return;
    ActiveRoom& a = *active_room_;
    gen::KitRoom room = kit_room(a.source);
    room.move(a.x - room.x0, a.y - room.y0, a.z - room.z);
    level_ = a.base;
    a.report = gen::place_room(level_, game_data(), glob_source(), level_info(), room,
                               a.source.generated ? a.source.spec.doors : std::array<bool, 4>{}, room_connect_);
    a.room = std::move(room);
    if (a.start) {
        // The mission starts in it.
        LevelItem start;
        start.uid = new_uid();
        start.shape = kShapeTeleportEgg;
        start.frame = 1;
        start.quality = kStartEgg;
        const auto at = gen::standing_place(level_, game_data(), glob_source(), a.room);
        start.x = at ? at->first : (a.room.x0 + a.room.x1) / 2;
        start.y = at ? at->second : (a.room.y0 + a.room.y1) / 2;
        start.z = a.z;
        level_.items.push_back(start);
    }
    selection_.clear();
    primary_ = 0;
    level_dirty_ = world_dirty_ = true;
    std::string text = std::string(tr("Salle posée : ", "Room placed: ")) + std::to_string(a.room.furniture) +
                       tr(" meubles et objets", " things in it");
    if (a.report.doors) text += ", " + std::to_string(a.report.doors) + tr(" porte(s)", " door(s)");
    if (a.report.doors_failed) {
        text += ", " + std::to_string(a.report.doors_failed) + tr(" porte(s) sans place dégagée", " door(s) with no clear place");
    }
    if (a.report.blocked) {
        text += tr(". Pas de porte vers la salle voisine : des meubles longent le mur (déplacez-les, puis D)",
                   ". No door to the room beside it: furniture all along the wall (move it, then D)");
    }
    if (a.report.covered) {
        text += std::string(tr(". Attention : elle recouvre ", ". Beware: it covers ")) + std::to_string(a.report.covered) +
                tr(" objet(s) de la carte", " item(s) of the map");
    }
    message(text + ".");
}

void EditorApp::new_room_map() {
    commit_map();
    const std::size_t slot = project_->free_map();
    if (slot == 0) {
        message(tr("Plus d'emplacement de carte libre.", "No free map slot left."));
        return;
    }
    // (An empty entry is a free slot: the start egg holds it until the room is there.)
    LevelItem start;
    start.uid = new_uid();
    start.shape = kShapeTeleportEgg;
    start.frame = 1;
    start.quality = kStartEgg;
    start.x = start.y = kMapSize / 2;
    Level level;
    level.items.push_back(start);
    project_->store_map(slot, level);
    maps_changed();
    open_map(static_cast<int>(slot));
    level_.items.clear();
    walls_dirty_ = true;
    ActiveRoom a;
    a.source.spec = room_spec_;
    a.x = a.y = kMapSize / 2;
    a.start = true;
    a.base = level_;
    active_room_ = std::move(a);
    apply_active_room();
    const gen::KitRoom& r = active_room_->room;
    center_on((r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2, 0);
    message(std::string(tr("Nouvelle carte ", "New map ")) + std::to_string(slot) +
            tr(" : une salle et le départ de mission. Glissez-en d'autres à côté.",
               ": a room and the mission start. Drag others beside it."));
}

std::vector<std::pair<int, Point3>> EditorApp::room_handles() const {
    std::vector<std::pair<int, Point3>> handles;
    if (!active_room_) return handles;
    const gen::KitRoom& r = active_room_->room;
    const std::int32_t mx = (r.x0 + r.x1) / 2, my = (r.y0 + r.y1) / 2;
    handles.push_back({1, {mx, my, r.z}});
    if (active_room_->source.generated) {
        handles.push_back({2, {r.x1, my, r.z}});
        handles.push_back({3, {mx, r.y1, r.z}});
    }
    return handles;
}

bool EditorApp::handle_room_input(bool in_view) {
    if (!active_room_) {
        room_handle_ = 0;
        return false;
    }
    const ImVec2 m = ImGui::GetIO().MousePos;
    if (in_view && brush_.kind == BrushKind::None && !link_source_ && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        for (const auto& [handle, at] : room_handles()) {
            const ScreenPoint p = to_screen(at.x, at.y, at.z);
            if (std::hypot(m.x - p.x, m.y - p.y) > kHandleReach) continue;
            room_handle_ = handle;
            const auto [wx, wy] = to_world(m.x, m.y, at.z);
            handle_grab_ = {wx - at.x, wy - at.y};
            break;
        }
    }
    if (!room_handle_) return false;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        room_handle_ = 0;
        return true;
    }
    ActiveRoom& a = *active_room_;
    if (room_handle_ == 1) {
        const ScreenPoint grab = to_screen(handle_grab_.first, handle_grab_.second, 0), zero = to_screen(0, 0, 0);
        const auto [x, y] = room_place_at(m.x - (grab.x - zero.x), m.y - (grab.y - zero.y), kit_room(a.source), a.walls, a.z, nullptr);
        if (x != a.x || y != a.y) {
            a.x = x, a.y = y;
            apply_active_room();
        }
        return true;
    }
    // A side: whole floor tiles, the far sides staying where they are.
    const auto [wx, wy] = to_world(m.x, m.y, a.z);
    auto tiles = [](std::int32_t length) {
        return std::clamp(static_cast<int>(std::lround((length + 32) / 256.0)), gen::kMinTiles, gen::kMaxTiles);
    };
    gen::RoomSpec spec = a.source.spec;
    if (room_handle_ == 2) spec.tiles_x = tiles(wx - handle_grab_.first - a.x);
    else spec.tiles_y = tiles(wy - handle_grab_.second - a.y);
    if (!(spec == a.source.spec)) {
        a.source.spec = room_spec_ = spec;
        apply_active_room();
    }
    return true;
}

// ---------------------------------------------------------------------------
// Doors

std::optional<gen::DoorSpot> EditorApp::door_under(float mx, float my) {
    const double px = (mx - view_x_) / zoom_ + view_corner_.left;
    auto spot_in = [&](const gen::WallPiece& w) {
        // On the face the camera sees, the screen's column gives the place
        // along the wall whatever the height.
        const bool along_x = w.units_y == 1;
        const double at = along_x ? 2 * px + w.y : w.x - 2 * px;
        return gen::door_spot(walls(), w, static_cast<std::int32_t>(std::lround(at)));
    };
    const auto hits = pick(display_, static_cast<int>((mx - view_x_) / zoom_), static_cast<int>((my - view_y_) / zoom_));
    for (auto it = hits.rbegin(); it != hits.rend(); ++it) {
        const Item& i = *display_[*it].item;
        for (const gen::WallPiece& w : walls()) {
            if (w.shape != i.shape || w.x != i.x || w.y != i.y || w.z != i.z || w.post()) continue;
            if (auto spot = spot_in(w)) return spot;
        }
    }
    // The foot of a wall: a near side is a thin black frame, hard to click.
    const gen::WallPiece* near = nullptr;
    std::int32_t best = 40;
    for (const gen::WallPiece& w : walls()) {
        if (w.post() || w.z > z_cut_) continue;
        const auto [x, y] = to_world(mx, my, w.z);
        const bool along_x = w.units_y == 1;
        const std::int32_t along = along_x ? x : y, across = std::abs((along_x ? y : x) - w.line(along_x) + 8);
        if (along < w.from(along_x) || along >= w.to(along_x) || across >= best) continue;
        best = across, near = &w;
    }
    return near ? spot_in(*near) : std::nullopt;
}

// ---------------------------------------------------------------------------
// The Rooms tab

void EditorApp::tab_rooms() {
    const gen::GameData& data = game_data();
    ImGui::BeginChild("rooms_tab");
    ImGui::TextWrapped("%s", tr("Glissez une salle sur la carte. À côté d'une autre, elle s'aligne sur ses murs et une "
                                "porte les relie.",
                                "Drag a room onto the map. Beside another one, it lines up with its walls and a door "
                                "joins them."));

    // The look, for both kinds of rooms.
    const int looks = static_cast<int>(data.biomes.size());
    room_spec_.biome = std::clamp(room_spec_.biome, 0, std::max(0, looks - 1));
    gen::RoomSpec spec = room_spec_;
    ImGui::SetNextItemWidth(190);
    if (ImGui::BeginCombo(tr("Style", "Look"), (std::string(tr("style ", "look ")) + std::to_string(spec.biome + 1)).c_str(),
                          ImGuiComboFlags_HeightLarge)) {
        for (int b = 0; b < looks; ++b) {
            ImGui::PushID(b);
            const gen::Biome& biome = data.biomes[static_cast<std::size_t>(b)];
            const ImVec2 at = ImGui::GetCursorPos();
            if (ImGui::Selectable("##look", b == spec.biome, 0, ImVec2(0, 58))) spec.biome = b;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", biome.name().c_str());
            ImGui::SetCursorPos(at);
            shape_thumbnail(biome.floor.shape, biome.floor.frame, 96);
            ImGui::SameLine();
            const gen::Piece wall = biome.walls[gen::kBack][gen::kAlongX][3];
            shape_thumbnail(wall.shape, wall.frame, 56);
            ImGui::SameLine();
            ImGui::Text("%d", b + 1);
            ImGui::SetCursorPos(ImVec2(at.x, at.y + 62));
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::Checkbox(tr("Porte vers la salle voisine", "Door to the room beside it"), &room_connect_);
    if (ImGui::IsItemDeactivatedAfterEdit() && active_room_) apply_active_room();
    ImGui::SameLine();
    if (ImGui::Button(tr("Percer une porte (D)", "Open a door (D)"))) brush_ = {BrushKind::Door, 0, 0, 0};
    if (brush_.kind == BrushKind::Door) {
        int kind = brush_.value;
        ImGui::RadioButton(tr("automatique", "automatic"), &kind, static_cast<int>(gen::DoorKind::kAutomatic));
        ImGui::SameLine();
        ImGui::RadioButton(tr("fermée", "closed"), &kind, static_cast<int>(gen::DoorKind::kClosed));
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("À relier ensuite à un interrupteur ou un panneau (L).",
                                       "To link to a switch or a panel afterwards (L)."));
        }
        ImGui::SameLine();
        ImGui::RadioButton(tr("passage", "opening"), &kind, static_cast<int>(gen::DoorKind::kOpening));
        brush_.value = static_cast<std::uint16_t>(kind);
    }

    const bool tweaking = active_room_ && active_room_->source.generated;
    ImGui::SeparatorText(tweaking ? tr("La salle posée", "The room just placed") : tr("Une salle nouvelle", "A new room"));
    {
        RoomSource source;
        source.spec = spec;
        const float width = ImGui::GetContentRegionAvail().x, height = 170.0f;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("new_room", ImVec2(width, height));
        const bool hot = ImGui::IsItemHovered();
        if (hot && !brush_dragged_) ImGui::SetTooltip("%s", tr("Glissez-la sur la carte.", "Drag it onto the map."));
        // Another one after the room placed: with a seed of its own.
        const bool taken = ImGui::IsItemDeactivated() && hot && !brush_dragged_;
        const bool dragged = palette_drag({BrushKind::Room, 0, 0, 0});
        if (taken) brush_ = {BrushKind::Room, 0, 0, 0};
        if (taken || dragged) {
            if (tweaking) settle_room(), source.spec.seed = room_spec_.seed = ++spec.seed;
            take_room(source);
        }
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(p, ImVec2(p.x + width, p.y + height), hot ? IM_COL32(44, 44, 54, 255) : IM_COL32(26, 26, 32, 255), 4.0f);
        // (The picture kept is the one in hand or under the settings.)
        const Picture& pic = room_picture(source);
        if (pic.texture) {
            const float k = std::min({width / pic.w, height / pic.h, 1.0f});
            const ImVec2 o(p.x + (width - pic.w * k) / 2, p.y + (height - pic.h * k) / 2);
            dl->AddImage(tex_id(pic.texture), o, ImVec2(o.x + pic.w * k, o.y + pic.h * k));
        }
    }
    if (ImGui::Button(tr("Autre tirage", "Another one"))) ++spec.seed;
    ImGui::SameLine();
    int seed = static_cast<int>(spec.seed);
    ImGui::SetNextItemWidth(110);
    if (ImGui::InputInt(tr("graine", "seed"), &seed)) spec.seed = static_cast<std::uint32_t>(std::max(0, seed));
    ImGui::SetNextItemWidth(170);
    if (ImGui::BeginCombo(tr("Ameublement", "Furnished as"), theme_label(spec.theme))) {
        for (int t = -1; t < gen::kTagCount; ++t) {
            if (ImGui::Selectable(theme_label(t), t == spec.theme)) spec.theme = t;
        }
        ImGui::EndCombo();
    }
    ImGui::SetNextItemWidth(170);
    ImGui::SliderInt(tr("Meubles (%)", "Furniture (%)"), &spec.furniture, 0, 100, "%d", ImGuiSliderFlags_AlwaysClamp);
    int size[2] = {spec.tiles_x, spec.tiles_y};
    ImGui::SetNextItemWidth(170);
    if (ImGui::SliderInt2(tr("Taille (dalles)", "Size (tiles)"), size, gen::kMinTiles, gen::kMaxTiles, "%d", ImGuiSliderFlags_AlwaysClamp)) {
        spec.tiles_x = size[0], spec.tiles_y = size[1];
    }
    ImGui::SetNextItemWidth(170);
    ImGui::SliderInt(tr("Gardes", "Guards"), &spec.guards, 0, 8, "%d", ImGuiSliderFlags_AlwaysClamp);
    ImGui::TextUnformatted(tr("Portes :", "Doors:"));
    // Where each side is on the screen.
    const char* sides[4] = {tr("haut-droite", "top right"), tr("bas-droite", "bottom right"), tr("bas-gauche", "bottom left"),
                            tr("haut-gauche", "top left")};
    for (const int side : {gen::kWest, gen::kNorth, gen::kSouth, gen::kEast}) {
        if (side == gen::kNorth || side == gen::kEast) ImGui::SameLine(160);
        ImGui::Checkbox(sides[side], &spec.doors[static_cast<std::size_t>(side)]);
    }
    if (!(spec == room_spec_)) {
        room_spec_ = spec;
        if (tweaking && active_room_) {
            active_room_->source.spec = spec;
            apply_active_room();
        }
    }

    ImGui::SeparatorText(tr("Salles des cartes d'origine", "Rooms of the original maps"));
    ImGui::Checkbox(tr("Avec leurs PNJ", "With their NPCs"), &room_guards_);
    const std::vector<gen::RoomPiece>& rooms = rooms_of_look(room_spec_.biome);
    ImGui::SameLine();
    ImGui::TextDisabled("%zu", rooms.size());
    const float cell = 142.0f;
    const int columns = std::max(1, static_cast<int>(ImGui::GetContentRegionAvail().x / (cell + 8)));
    int drawn = 0;  // new pictures this frame
    for (std::size_t k = 0; k < rooms.size(); ++k) {
        const gen::RoomPiece& r = rooms[k];
        if (k % static_cast<std::size_t>(columns)) ImGui::SameLine();
        ImGui::PushID(static_cast<int>(k));
        const ImVec2 p = ImGui::GetCursorScreenPos();
        RoomSource source;
        source.generated = false;
        source.look = room_spec_.biome;
        source.index = k;
        source.guards = room_guards_;
        if (ImGui::InvisibleButton("room", ImVec2(cell, cell * 0.72f))) {
            brush_ = {BrushKind::Room, 0, 0, 0};
            take_room(source);
        }
        if (palette_drag({BrushKind::Room, 0, 0, 0})) take_room(source);
        if (ImGui::IsItemVisible()) {
            const auto key = std::pair{source.look, k};
            auto it = room_pictures_.find(key);
            // One new picture a frame, so that scrolling stays smooth.
            if (it == room_pictures_.end() && drawn++ == 0) {
                const gen::KitRoom room = gen::room_from_piece(data, r, false);
                it = room_pictures_.emplace(key, render_items(room.items, {room.x0, room.y0, room.z})).first;
            }
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const bool chosen = brush_.kind == BrushKind::Room && room_in_hand_ == source;
            dl->AddRectFilled(p, ImVec2(p.x + cell, p.y + cell * 0.72f),
                              chosen ? IM_COL32(90, 90, 30, 255) : ImGui::IsItemHovered() ? IM_COL32(60, 60, 70, 255) : IM_COL32(30, 30, 36, 255), 4.0f);
            if (it != room_pictures_.end() && it->second.texture) {
                const Picture& pic = it->second;
                const float s = std::min({cell / pic.w, cell * 0.72f / pic.h, 1.0f});
                const ImVec2 o(p.x + (cell - pic.w * s) / 2, p.y + (cell * 0.72f - pic.h * s) / 2);
                dl->AddImage(tex_id(pic.texture), o, ImVec2(o.x + pic.w * s, o.y + pic.h * s));
            }
        }
        if (!brush_dragged_ && ImGui::BeginItemTooltip()) {
            ImGui::Text("%s %d, %d x %d", tr("carte", "map"), r.map, r.x1 - r.x0, r.y1 - r.y0);
            ImGui::Text("%d %s, %d %s", r.furniture, tr("meubles", "pieces of furniture"), r.npcs, tr("PNJ", "NPCs"));
            for (int t = 0; t < gen::kTagCount; ++t) {
                if (r.tags[static_cast<std::size_t>(t)]) ImGui::TextDisabled("%s : %d", theme_label(t), r.tags[static_cast<std::size_t>(t)]);
            }
            ImGui::EndTooltip();
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
}

}  // namespace crusader::editor
