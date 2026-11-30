#include "core/no_regret.hpp"

#include "core/bytes.hpp"
#include "core/iso_image.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <functional>
#include <memory>
#include <stdexcept>

namespace crusader {

namespace fs = std::filesystem;

namespace {

std::string upper(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

// The files of a folder or a CD image, by path ('/' separated, any case).
struct Source {
    std::function<std::vector<std::uint8_t>(const std::string& path, std::uint64_t offset, std::uint64_t size)> read;
};

// The entry of `dir` named `name` in any case (Linux installs may be in
// lower case), empty when there is none.
// @orig none: port addition (GitHub issue #25)
fs::path child(const fs::path& dir, const std::string& name) {
    std::error_code error;
    if (fs::exists(dir / name, error)) return dir / name;
    const std::string wanted = upper(name);
    for (const auto& entry : fs::directory_iterator(dir, error)) {
        if (upper(entry.path().filename().string()) == wanted) return entry.path();
    }
    return {};
}

// @orig none: port addition (GitHub issue #25)
Source folder_source(const fs::path& dir) {
    return {[dir](const std::string& path, std::uint64_t offset, std::uint64_t size) {
        fs::path p = dir;
        std::size_t start = 0;
        while (start <= path.size()) {
            const std::size_t end = std::min(path.find('/', start), path.size());
            p = child(p, path.substr(start, end - start));
            if (p.empty()) throw std::runtime_error("no " + path + " in " + dir.string());
            start = end + 1;
        }
        std::ifstream in(p, std::ios::binary);
        if (!in) throw std::runtime_error("cannot open " + p.string());
        in.seekg(0, std::ios::end);
        const std::uint64_t length = static_cast<std::uint64_t>(in.tellg());
        if (offset >= length) return std::vector<std::uint8_t>{};
        std::vector<std::uint8_t> out(static_cast<std::size_t>(std::min(size, length - offset)));
        in.seekg(static_cast<std::streamoff>(offset));
        in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (static_cast<std::size_t>(in.gcount()) != out.size()) throw std::runtime_error("cannot read " + p.string());
        return out;
    }};
}

// @orig none: port addition (GitHub issue #25)
Source image_source(const fs::path& image) {
    auto iso = std::make_shared<IsoImage>(IsoImage::open(image));
    return {[iso, image](const std::string& path, std::uint64_t offset, std::uint64_t size) {
        const IsoImage::Entry* e = iso->find(path);
        if (!e) throw std::runtime_error("no " + path + " in " + image.string());
        return iso->read_file(*e, offset, size);
    }};
}

// @orig none: port addition (GitHub issue #25)
std::optional<NoRegretFiles> read_from(const Source& source, const fs::path& where) {
    try {
        NoRegretFiles files;
        files.source = where;
        files.anim_dat = source.read("STATIC/ANIM.DAT", 0, UINT64_MAX);
        if (!is_no_regret_anim_dat(files.anim_dat)) return std::nullopt;
        files.weapon_overlay = source.read("STATIC/WPNOVLAY.DAT", 0, UINT64_MAX);
        // SHAPES.FLX (50 MB): its index entry 1, then that entry only.
        const auto head = source.read("STATIC/SHAPES.FLX", 0, 0x80 + 16);
        if (head.size() < 0x80 + 16 || read_u32(head, 0x54) < 2) return std::nullopt;
        const std::uint32_t offset = read_u32(head, 0x88), size = read_u32(head, 0x8C);
        if (offset == 0 || size == 0) return std::nullopt;
        files.silencer = source.read("STATIC/SHAPES.FLX", offset, size);
        if (files.silencer.size() != size || files.weapon_overlay.size() < 0x80) return std::nullopt;
        return files;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

bool is_image(const fs::path& path) {
    const std::string ext = upper(path.extension().string());
    return is_disc_image(path) || ext == ".IMG";
}

bool is_install(const fs::path& dir) {
    const fs::path s = child(dir, "STATIC");
    return !s.empty() && !child(s, "ANIM.DAT").empty();
}

// The entries of `dir`, by name.
// @orig none: port addition (GitHub issue #25)
std::vector<fs::path> sorted_entries(const fs::path& dir) {
    std::vector<fs::path> out;
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(dir, error)) out.push_back(entry.path());
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<fs::path> g_dirs;
bool g_detected = false;

}  // namespace

// @orig none: port addition (GitHub issue #25)
bool is_no_regret_anim_dat(std::span<const std::uint8_t> anim_dat) {
    try {
        const std::uint32_t table = read_u32(anim_dat, 4 * 1);
        return table != 0 && read_u32(anim_dat, table + 4 * 5) != 0;
    } catch (const std::exception&) {
        return false;
    }
}

// @orig none: port addition (GitHub issue #25)
std::optional<NoRegretFiles> read_no_regret(const fs::path& path) {
    std::error_code error;
    if (path.empty()) return std::nullopt;
    if (fs::is_regular_file(path, error)) {
        if (!is_image(path)) return std::nullopt;
        try {
            return read_from(image_source(path), path);
        } catch (const std::exception&) {
            return std::nullopt;
        }
    }
    if (!fs::is_directory(path, error)) return std::nullopt;
    if (is_install(path)) return read_from(folder_source(path), path);
    const auto entries = sorted_entries(path);
    for (const fs::path& p : entries) {
        if (fs::is_directory(p, error) && is_install(p)) {
            if (auto files = read_from(folder_source(p), p)) return files;
        }
    }
    for (const fs::path& p : entries) {
        if (!fs::is_regular_file(p, error) || !is_image(p)) continue;
        try {
            if (auto files = read_from(image_source(p), p)) return files;
        } catch (const std::exception&) {
        }
    }
    return std::nullopt;
}

void set_no_regret_dirs(std::vector<fs::path> dirs) { g_dirs = std::move(dirs); }

const std::vector<fs::path>& no_regret_dirs() { return g_dirs; }

// @orig none: port addition (GitHub issue #25)
std::optional<NoRegretFiles> find_no_regret(const fs::path& configured) {
    if (auto files = read_no_regret(configured)) return files;
    for (const fs::path& dir : g_dirs) {
        if (auto files = read_no_regret(dir)) return files;
    }
    return std::nullopt;
}

void set_no_regret_detected(bool detected) { g_detected = detected; }

bool no_regret_available() { return g_detected; }

}  // namespace crusader
