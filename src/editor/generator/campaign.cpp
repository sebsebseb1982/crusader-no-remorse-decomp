#include "editor/generator/campaign.hpp"

#include "editor/generator/expedition.hpp"

#include "core/flex.hpp"
#include "core/palette.hpp"
#include "core/shape.hpp"

#include <map>

namespace crusader::editor::gen {

GameData GameData::load(const std::filesystem::path& data) {
    GameData d;
    d.shapes = load_typeflags(data / "STATIC/TYPEFLAG.DAT");
    const FlexEntries globs = FlexEntries::read((data / "STATIC/GLOB.FLX").string());
    for (const auto& e : globs.entries) d.globs.push_back(Glob::parse(e));
    const FlexEntries fixed = FlexEntries::read((data / "STATIC/FIXED.DAT").string());
    for (const auto& e : fixed.entries) d.maps.push_back(Level::parse(e));
    // Map 244 holds records that are no items.
    if (d.maps.size() > 244) d.maps[244] = Level{};
    // Class cid is entry cid + 2 of EUSECODE.FLX (docs/usecode.md).
    const FlexEntries usecode = FlexEntries::read((data / "USECODE/EUSECODE.FLX").string());
    d.scripted.assign(d.shapes.size(), false);
    for (std::size_t c = 0; c < d.scripted.size() && c + 2 < usecode.entries.size(); ++c) {
        d.scripted[c] = !usecode.entries[c + 2].empty();
    }
    // Class names: 13 bytes each from offset 4 of entry 1.
    d.class_names.assign(d.shapes.size(), {});
    if (usecode.entries.size() > 1) {
        const auto& names = usecode.entries[1];
        for (std::size_t c = 0; c < d.class_names.size(); ++c) {
            for (std::size_t i = 4 + 13 * c; i < 4 + 13 * (c + 1) && i < names.size() && names[i]; ++i) {
                d.class_names[c] += static_cast<char>(names[i]);
            }
        }
    }
    // Black frames: most of their pixels are near black in the game palette.
    const FlexArchive shapes = FlexArchive::open(data / "STATIC/SHAPES.FLX");
    const Palette palette = Palette::load(data / "STATIC/GAMEPAL.PAL");
    std::map<Piece, bool> black;
    auto is_black = [&](Piece p) {
        const auto it = black.find(p);
        if (it != black.end()) return it->second;
        bool result = false;
        if (p.shape < shapes.count() && !shapes.entry(p.shape).empty()) {
            const Shape shape = Shape::parse(shapes.entry(p.shape), ShapeLayout::World, true);
            if (p.frame < shape.frames().size()) {
                const ShapeFrame& f = shape.frames()[p.frame];
                int opaque = 0, dark = 0;
                for (int y = 0; y < f.height; ++y) {
                    for (int x = 0; x < f.width; ++x) {
                        const int c = f.pixel(x, y);
                        if (c < 0) continue;
                        ++opaque;
                        const Rgb& rgb = palette.colors[c];
                        if (rgb.r + rgb.g + rgb.b < 60) ++dark;
                    }
                }
                result = opaque > 0 && dark * 10 > opaque * 8;
            }
        }
        black[p] = result;
        return result;
    };
    d.biomes = learn_biomes({d.shapes, d.globs, d.maps, d.scripted, is_black});
    for (std::size_t s = 0; s < d.shapes.size() && s < shapes.count(); ++s) {
        int axis = 0, length = 0;
        if (d.scripted[s] || !wall_kind(d.shapes[s], axis, length) || shapes.entry(s).empty()) continue;
        const Shape shape = Shape::parse(shapes.entry(s), ShapeLayout::World, true);
        for (std::size_t f = 0; f < shape.frames().size() && f < 32; ++f) {
            const std::pair key{static_cast<std::uint16_t>(s), static_cast<std::uint8_t>(f)};
            // The colour of its top edge: each column's first opaque
            // pixel, averaged.
            const ShapeFrame& fr = shape.frames()[f];
            int r = 0, g = 0, b = 0, n = 0;
            for (int x = 0; x < fr.width; ++x) {
                for (int y = 0; y < fr.height; ++y) {
                    const int c = fr.pixel(x, y);
                    if (c < 0) continue;
                    r += palette.colors[c].r, g += palette.colors[c].g, b += palette.colors[c].b, ++n;
                    break;
                }
            }
            const Rgb top{static_cast<std::uint8_t>(n ? r / n : 0), static_cast<std::uint8_t>(n ? g / n : 0),
                          static_cast<std::uint8_t>(n ? b / n : 0)};
            if (n) d.wall_tops[key] = top;
            if (is_black({key.first, key.second})) {
                d.black_frames.emplace(key.first, key.second);
                d.black_wall_frames.insert(key);
                if (n) d.black_tops[key] = top;
            }
        }
    }
    for (const Glob& g : d.globs) {
        for (const GlobPiece& p : g.pieces) {
            if (p.shape < d.shapes.size() && d.shapes[p.shape].footpad_z == 0 && is_black({p.shape, p.frame})) {
                d.black_floors.insert({p.shape, p.frame});
            }
        }
    }
    for (std::size_t m = 1; m < 64 && m < d.maps.size(); ++m) {
        for (const LevelItem& i : d.maps[m].items) {
            if (i.shape < d.shapes.size() && d.shapes[i.shape].footpad_z == 0 && is_black({i.shape, i.frame})) {
                d.black_floors.insert({i.shape, i.frame});
            }
            if (i.shape >= d.shapes.size()) continue;
            const ShapeInfo& s = d.shapes[i.shape];
            if (s.is(ShapeInfo::kFixed) || s.is(ShapeInfo::kNpc) || s.is(ShapeInfo::kEditor)) continue;
            if (is_black({i.shape, i.frame})) d.black_loose.insert({i.shape, i.frame});
        }
    }
    return d;
}

std::vector<GeneratedLevel> generate_levels(Project& project, const GameData& data, std::uint32_t seed, int levels,
                                            int biome, std::string& error) {
    std::vector<int> maps;
    for (std::size_t m = 1; m < project.map_slots() && static_cast<int>(maps.size()) < levels; ++m) {
        if (!project.map_used(m)) maps.push_back(static_cast<int>(m));
    }
    if (static_cast<int>(maps.size()) < levels) {
        error = "FIXED.DAT has only " + std::to_string(maps.size()) + " free maps";
        return {};
    }
    std::vector<GeneratedLevel> out;
    for (int k = 0; k < levels; ++k) {
        Options o;
        o.seed = seed + static_cast<std::uint32_t>(k);
        o.biome = biome;
        o.map = maps[k];
        o.next_map = maps[(k + 1) % levels];
        // Cards stay with the player: each level numbers its own (up to 3).
        o.first_card = 1 + (3 * k) % 30;
        GeneratedLevel g{maps[k], generate(data.biomes, o), {}};
        g.entry = manifest_level(o, g.result, data.biomes);
        const std::string problem = check_solvable(g.result);
        if (!problem.empty()) {
            error = "seed " + std::to_string(o.seed) + ": " + problem;
            return {};
        }
        project.store_map(static_cast<std::size_t>(maps[k]), g.result.level);
        out.push_back(std::move(g));
    }
    return out;
}

std::vector<GeneratedLevel> regenerate_levels(Project& project, const GameData& data, const Manifest& manifest,
                                              std::string& error) {
    if (manifest.version != kGeneratorVersion) {
        error = std::string(kManifestFile) + " comes from generator version " + std::to_string(manifest.version) +
                ", this is version " + std::to_string(kGeneratorVersion) + ": its seeds would give other levels";
        return {};
    }
    std::vector<GeneratedLevel> out;
    for (const ManifestLevel& l : manifest.levels) {
        if (l.map <= 0 || static_cast<std::size_t>(l.map) >= project.map_slots()) {
            error = "map " + std::to_string(l.map) + " does not fit FIXED.DAT";
            return {};
        }
        if (l.source_map > 0) {
            // A mission: the same seed and source map give the same level.
            MissionOptions mo;
            mo.seed = l.seed;
            mo.source_map = l.source_map;
            mo.map = l.map;
            mo.next_map = l.next_map;
            mo.upstairs = no_limit_upstairs(mo.seed);
            GeneratedLevel g{l.map,
                             l.source_map == kExpeditionSource ? generate_expedition(data, {l.seed, l.map, l.next_map, 0x1E, l.mission})
                                                               : generate_mission(data, mission_steps(mo.seed, &mo.plan), mo),
                             l};
            if (g.result.rooms.empty()) {
                error = "seed " + std::to_string(l.seed) + ": " + (g.result.notes.empty() ? "no mission" : g.result.notes.front());
                return {};
            }
            out.push_back(std::move(g));
            continue;
        }
        const Options o = l.options();
        GeneratedLevel g{l.map, generate(data.biomes, o), {}};
        g.entry = manifest_level(o, g.result, data.biomes);
        const std::string problem = check_solvable(g.result);
        if (!problem.empty()) {
            error = "seed " + std::to_string(o.seed) + ": " + problem;
            return {};
        }
        out.push_back(std::move(g));
    }
    for (const GeneratedLevel& g : out) project.store_map(static_cast<std::size_t>(g.map), g.result.backdrop.empty() ? g.result.level : pack_backdrop(project, g.result));
    return out;
}

std::vector<GeneratedLevel> generate_mission_levels(Project& project, const GameData& data, std::uint32_t seed,
                                                    int source_map, std::string& error, int mission) {
    int map = 0;
    for (std::size_t m = 1; m < project.map_slots() && !map; ++m) {
        if (!project.map_used(m)) map = static_cast<int>(m);
    }
    if (!map) {
        error = "FIXED.DAT has no free map";
        return {};
    }
    MissionOptions o;
    o.seed = seed;
    o.source_map = source_map;
    o.map = map;
    o.next_map = map;
    o.upstairs = no_limit_upstairs(seed);
    GeneratedLevel g{map,
                     source_map == kExpeditionSource ? generate_expedition(data, {seed, map, map, 0x1E, mission})
                                                     : generate_mission(data, mission_steps(o.seed, &o.plan), o),
                     {}};
    g.entry.map = map;
    g.entry.seed = seed;
    g.entry.source_map = source_map;
    g.entry.next_map = map;
    g.entry.room_count = static_cast<int>(g.result.rooms.size());
    g.entry.objective = g.result.objective;
    g.entry.mission = mission;
    if (source_map == kExpeditionSource) {
        for (const Room& r : g.result.rooms) g.entry.zones.push_back({r.x0, r.y0, r.x1, r.y1});
    }
    if (g.result.biome >= 0 && g.result.biome < static_cast<int>(data.biomes.size())) {
        g.entry.biome_name = data.biomes[static_cast<std::size_t>(g.result.biome)].name();
    }
    if (g.result.rooms.empty()) {
        error.clear();
        for (const std::string& n : g.result.notes) error += (error.empty() ? "" : "\n") + n;
        if (error.empty()) error = "no mission";
        return {};
    }
    const std::string problem = check_solvable(g.result);
    if (!problem.empty()) {
        error = "seed " + std::to_string(seed) + ": " + problem;
        for (const Link& l : g.result.links) {
            error += " [" + std::to_string(l.a) + "-" + std::to_string(l.b) + " lock " + std::to_string(l.lock) + "]";
        }
        for (const Lock& k : g.result.locks) {
            error += " {room " + std::to_string(k.room) + " key " + std::to_string(k.key_room) + " link " +
                     std::to_string(k.link) + "}";
        }
        return {};
    }
    project.store_map(static_cast<std::size_t>(map), pack_backdrop(project, g.result));
    return {g};
}

void record_levels(const std::filesystem::path& mod, const std::vector<GeneratedLevel>& levels) {
    Manifest manifest = Manifest::read(mod).value_or(Manifest{});
    manifest.version = kGeneratorVersion;
    for (const GeneratedLevel& g : levels) manifest.set(g.entry);
    manifest.write(mod);
}

}  // namespace crusader::editor::gen
