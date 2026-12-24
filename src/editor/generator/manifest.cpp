#include "editor/generator/manifest.hpp"

#include "core/json.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <sstream>

namespace crusader::editor::gen {

namespace {

std::string quoted(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        if (static_cast<unsigned char>(c) < 0x20) continue;
        out += c;
    }
    return out + "\"";
}

}  // namespace

Options ManifestLevel::options() const {
    Options o;
    o.seed = seed;
    o.biome = biome;
    o.rooms = rooms;
    o.locks = locks;
    o.storeys = storeys;
    o.guards = guards;
    o.first_card = first_card;
    o.map = map;
    o.next_map = next_map;
    return o;
}

int ManifestLevel::zone_at(std::int32_t x, std::int32_t y) const {
    int nearest = -1;
    std::int64_t best = 0;
    for (std::size_t k = 0; k < zones.size(); ++k) {
        const Zone& z = zones[k];
        const std::int64_t dx = std::max({z.x0 - x, x - z.x1, 0}), dy = std::max({z.y0 - y, y - z.y1, 0});
        if (const std::int64_t d = dx * dx + dy * dy; nearest < 0 || d < best) nearest = static_cast<int>(k), best = d;
    }
    return nearest;
}

ManifestLevel manifest_level(const Options& options, const Result& result, const std::vector<Biome>& biomes) {
    ManifestLevel l;
    l.map = options.map;
    l.seed = options.seed;
    l.biome = options.biome;
    l.rooms = options.rooms;
    l.locks = options.locks;
    l.storeys = options.storeys;
    l.guards = options.guards;
    l.first_card = options.first_card;
    l.next_map = options.next_map;
    if (result.biome >= 0 && result.biome < static_cast<int>(biomes.size())) {
        l.biome_name = biomes[static_cast<std::size_t>(result.biome)].name();
    }
    l.room_count = static_cast<int>(result.rooms.size());
    return l;
}

std::optional<Manifest> Manifest::read(const std::filesystem::path& mod, std::string* error) {
    std::ifstream in(mod / kManifestFile, std::ios::binary);
    if (!in) {
        if (error) *error = "no " + std::string(kManifestFile);
        return std::nullopt;
    }
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    const auto json = parse_json(text, error);
    if (!json || !json->is_object()) return std::nullopt;
    Manifest m;
    m.version = static_cast<int>(json->number_at("version", 0));
    if (const JsonValue* levels = json->get("levels"); levels && levels->is_array()) {
        for (const JsonValue& v : levels->array) {
            if (!v.is_object()) continue;
            ManifestLevel l;
            l.map = static_cast<int>(v.number_at("map", 0));
            l.seed = static_cast<std::uint32_t>(v.number_at("seed", 0));
            l.biome = static_cast<int>(v.number_at("biome", -1));
            l.rooms = static_cast<int>(v.number_at("rooms", 0));
            l.locks = static_cast<int>(v.number_at("locks", -1));
            l.storeys = static_cast<int>(v.number_at("storeys", -1));
            l.guards = static_cast<int>(v.number_at("guards", -1));
            l.source_map = static_cast<int>(v.number_at("source_map", 0));
            l.first_card = static_cast<int>(v.number_at("first_card", 1));
            l.next_map = static_cast<int>(v.number_at("next_map", 0));
            l.biome_name = v.string_at("biome_name", "");
            l.room_count = static_cast<int>(v.number_at("room_count", 0));
            l.mission = static_cast<int>(v.number_at("mission", 1));
            if (const JsonValue* o = v.get("objective"); o && o->is_object()) {
                l.objective.kind = static_cast<int>(o->number_at("kind", 0));
                l.objective.count = static_cast<int>(o->number_at("count", 0));
                if (const JsonValue* targets = o->get("targets"); targets && targets->is_array()) {
                    for (const JsonValue& t : targets->array) {
                        if (!t.is_object()) continue;
                        const auto n = [&](const char* key) { return static_cast<std::int32_t>(t.number_at(key, 0)); };
                        l.objective.targets.push_back({static_cast<std::uint16_t>(n("shape")), n("x"), n("y"), n("z"), n("zone")});
                    }
                }
                if (l.objective.kind != Objective::kEnemies) l.objective.count = std::min(l.objective.count, static_cast<int>(l.objective.targets.size()));
            }
            if (const JsonValue* zones = v.get("zones"); zones && zones->is_array()) {
                for (const JsonValue& z : zones->array) {
                    if (!z.is_object()) continue;
                    const auto n = [&](const char* key) { return static_cast<std::int32_t>(z.number_at(key, 0)); };
                    l.zones.push_back({n("x0"), n("y0"), n("x1"), n("y1")});
                }
            }
            if (l.map > 0) m.levels.push_back(l);
        }
    }
    return m;
}

std::string Manifest::to_json() const {
    std::ostringstream out;
    out << "{\n  \"generator\": " << quoted(kGeneratorName) << ",\n  \"version\": " << version
        << ",\n  \"levels\": [";
    for (std::size_t i = 0; i < levels.size(); ++i) {
        const ManifestLevel& l = levels[i];
        out << (i ? ",\n" : "\n") << "    {\"map\": " << l.map << ", \"seed\": " << l.seed << ", \"biome\": " << l.biome
            << ", \"rooms\": " << l.rooms << ", \"locks\": " << l.locks << ", \"storeys\": " << l.storeys << ", \"guards\": " << l.guards << ", \"source_map\": " << l.source_map
            << ", \"first_card\": " << l.first_card << ", \"next_map\": " << l.next_map
            << ", \"biome_name\": " << quoted(l.biome_name) << ", \"room_count\": " << l.room_count << ", \"mission\": " << l.mission;
        if (l.objective.kind != Objective::kNone) {
            out << ",\n     \"objective\": {\"kind\": " << l.objective.kind << ", \"count\": " << l.objective.count << ", \"targets\": [";
            const char* comma = "";
            for (const Objective::Target& t : l.objective.targets) {
                out << comma << "{\"shape\": " << t.shape << ", \"x\": " << t.x << ", \"y\": " << t.y << ", \"z\": " << t.z << ", \"zone\": " << t.zone << "}";
                comma = ", ";
            }
            out << "]}";
        }
        if (!l.zones.empty()) {
            out << ",\n     \"zones\": [";
            const char* comma = "";
            for (const ManifestLevel::Zone& z : l.zones) {
                out << comma << "{\"x0\": " << z.x0 << ", \"y0\": " << z.y0 << ", \"x1\": " << z.x1 << ", \"y1\": " << z.y1 << "}";
                comma = ", ";
            }
            out << "]";
        }
        out << "}";
    }
    out << (levels.empty() ? "]\n}\n" : "\n  ]\n}\n");
    return out.str();
}

void Manifest::write(const std::filesystem::path& mod) const {
    std::filesystem::create_directories(mod);
    std::ofstream out(mod / kManifestFile, std::ios::binary);
    out << to_json();
}

void Manifest::set(const ManifestLevel& level) {
    auto it = std::find_if(levels.begin(), levels.end(), [&](const ManifestLevel& l) { return l.map == level.map; });
    if (it != levels.end()) *it = level;
    else levels.push_back(level);
}

const ManifestLevel* Manifest::find(int map) const {
    auto it = std::find_if(levels.begin(), levels.end(), [&](const ManifestLevel& l) { return l.map == map; });
    return it == levels.end() ? nullptr : &*it;
}

}  // namespace crusader::editor::gen
