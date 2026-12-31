// crusader: runs the game from a saved game (milestone 1: the world runs, the
// camera moves with the arrow keys).
//
//   crusader [data | game.iso | GAME.GOG] [--mod DIR] [--save N | --new-game | --map N [--egg E]] [-laurie] [--christmas] [--fullscreen] [--auto-save-names]  (neither: the start-up movies, then the menu) [--movie NAME | --movie-overlay NAME] [--frames N [--scroll DX DY] [--walk] [--fire] [--laser | --laser-red | --laser-green | --laser-blue [--turn N]] [--face DIR] [--load FILE] [--use ID] [--hit ID] [--menu | --menu-load | --menu-credits | --menu-options | --menu-gamepad | --menu-display | --menu-voxels | --menu-new | --menu-no-limit] --png out.png [--wav out.wav] [--save-to FILE]]
//
// With --png, runs N frames of 1/60 s without a window, moving the camera by
// (DX, DY) usecode units per frame or making the player walk, and writes the
// last frame; --wav also writes the sound mixed meanwhile. --new-game starts
// the first mission instead of loading a saved game. --use uses an item
// (as Enter on the selected item) before the first frame, --hit shoots
// one (200 damage of fire type 2, from the player). --movie plays a
// cutscene (FLICS/NAME.AVI, as MovieGump::I_playMovieCutscene) right away,
// --movie-overlay as I_playMovieOverlay. --save-to writes a saved game of
// the state after the frames to FILE (named after it), e.g. with --map and
// --egg to make a save at a teleport egg.
// Online news and update notice (core/news.hpp): --offline leaves them out;
// --check-online fetches them, prints what the main menu would show and
// exits; --online-from DIR reads DIR/release.json (the GitHub API's answer)
// and DIR/news.json instead of the network, as if the player agreed
// (--online-ask: as if not asked yet); --menu-news, with --png, opens the
// news from the menu.
// --laser switches the laser sight on (laser_sight.hpp, --laser-red,
// --laser-green or --laser-blue pick its colour) and draws it on the
// picture; --turn N then holds the right arrow (N > 0) or the left (N < 0)
// for the last |N| frames, turning the aim. --load FILE loads that saved game
// instead of a slot.
// --christmas turns the Christmas mode on whatever the date (christmas_hat.hpp,
// christmas_rockets.hpp).
// --perf shows the performance overlay from the start (F11 switches it in
// play): where a frame's time goes, the 3D lighting's part step by step.
// --original starts with the original game (F3 switches it in play: every
// enhancement off, Game::toggle_original_view).
// Self-update (core/self_update.hpp): the update button of the main menu installs
// the new version and restarts the game. --port-version V makes the program
// believe it is that version (to test with --online-from, whose DIR then also
// holds the files of the release: its assets are read there by name);
// --install-update DIR installs the latest release from the network into the
// folder DIR (which holds an install, e.g. a copy of this one), prints the
// steps and exits, without restarting.
// --mod loads a folder made by the level editor (crusader-no-remorse-editor): its
// files replace those of the data. --map starts a new game on that map, on
// its teleport egg E (frame 1, quality low byte E; 0x1E by default, where
// every mission starts). --auto-save-names (the PortMaster launcher, for
// consoles without a keyboard): the save screens propose the date and time
// as the name, confirmed with the pad's A.
//
// Controls of the original (CRUSADER.C 12CF): arrows (shift runs), keypad,
// Ctrl / Alt moves; see engine/world/avatar_mover.hpp. Escape opens the menu
// (keyboard or left mouse button; "quit" leaves).

#include "core/iso_image.hpp"
#include "core/language.hpp"
#include "core/no_regret.hpp"
#include "core/news.hpp"
#include "core/png_writer.hpp"
#include "platform/gl_lighting.hpp"
#include "core/self_update.hpp"
#include "platform/http_get.hpp"
#include "platform/process.hpp"
#include "crusader_version.hpp"
#include "engine/ui/christmas_hat.hpp"
#include "engine/ui/enhancements_screen.hpp"
#include "engine/world/ceiling_lights.hpp"
#include "engine/world/actor_anim.hpp"
#include "engine/world/attack.hpp"
#include "engine/world/inventory.hpp"
#include "engine/world/projectile.hpp"
#include "game/game.hpp"
#include "platform/key_remap.hpp"
#include "platform/real_shift.hpp"
#include "platform/sdl_audio.hpp"
#include "platform/sdl_gamepad.hpp"
#include "platform/sdl_input.hpp"
#include "platform/sdl_presenter.hpp"

#ifndef __ANDROID__
#define SDL_MAIN_HANDLED
#endif
#include <SDL.h>
#ifdef __ANDROID__
#include <SDL_system.h>
#include <jni.h>
#include <mutex>
#include <unistd.h>
#endif

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

using namespace crusader;

namespace {

constexpr std::uint32_t kFrameUs = 1'000'000 / 60;

// @orig none: the port's window title (taskbar, title bar)
constexpr const char* kWindowTitle = "Crusader: No Remorse — DECOMP";

// @orig none: start-up diagnostics of the port
std::string diagnostics(Game& game, const RenderStats& stats, double fps) {
    std::size_t unbound = 0;
    for (const auto& [n, calls] : game.machine().unbound_intrinsic_calls()) unbound += calls;
    const GameState& s = game.world().state;
    char text[256];
    std::snprintf(text, sizeof text,
                  "crusader  camera (%d, %d, %d)  %.0f fps  processes %zu  items %zu drawn %zu  "
                  "usecode faults %zu  missing intrinsic calls %zu",
                  s.camera_x, s.camera_y, s.camera_z, fps, game.kernel().process_count(), game.world().item_count(),
                  stats.drawn, game.machine().faults().size(), unbound);
    return text;
}

// Mono 16-bit PCM WAV.
// @orig none: WAV export for the tools
void write_wav(const std::string& path, const std::vector<std::int16_t>& samples, int rate) {
    std::ofstream out(path, std::ios::binary);
    auto u32 = [&](std::uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](std::uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
    const auto bytes = static_cast<std::uint32_t>(samples.size() * 2);
    out.write("RIFF", 4);
    u32(36 + bytes);
    out.write("WAVEfmt ", 8);
    u32(16);
    u16(1);
    u16(1);
    u32(static_cast<std::uint32_t>(rate));
    u32(static_cast<std::uint32_t>(rate * 2));
    u16(2);
    u16(16);
    out.write("data", 4);
    u32(bytes);
    out.write(reinterpret_cast<const char*>(samples.data()), bytes);
}

// --check-online: what the main menu would show, from the network.
// @orig none: port's online news
int check_online() {
    const auto release_json = http_get(kLatestReleaseUrl);
    const auto news_json = http_get(kNewsUrl);
    const auto current = parse_semver(CRUSADER_VERSION);
    std::printf("this version: %s\n", CRUSADER_VERSION);
    if (!release_json) std::printf("latest release: could not be fetched\n");
    else if (const auto latest = parse_latest_release(*release_json)) {
        std::printf("latest release: %s (%s)%s\n", latest->version.text().c_str(), latest->url.c_str(),
                    current && latest->version > *current ? " - newer, the menu tells it" : "");
    } else {
        std::printf("latest release: unreadable answer\n");
    }
    if (!news_json) {
        std::printf("news: could not be fetched\n");
        return 1;
    }
    for (const char* language : {"en", "fr", "de"}) {
        const auto news = select_news(*news_json, static_cast<std::int64_t>(std::time(nullptr)), current, language);
        std::printf("news (%s): %zu\n", language, news.size());
        for (const NewsItem& n : news) std::printf("  %s  %s\n", format_day(n.date).c_str(), n.title.c_str());
    }
    return release_json ? 0 : 1;
}

// The network as the self-update uses it, or the files of `from` when it is
// given (--online-from): the asset a URL names is the file of that name.
// @orig none: port's self-update
UpdateHooks update_hooks(const std::filesystem::path& from) {
    UpdateHooks hooks;
    if (from.empty()) {
        hooks.fetch = [](const std::string& url) { return http_get(url); };
        hooks.download = [](const std::string& url, const std::filesystem::path& file, std::uint64_t size,
                            const std::function<bool(std::uint64_t)>& progress) {
            return http_download(url, file, size, progress);
        };
        return hooks;
    }
    hooks.fetch = [from](const std::string& url) -> std::optional<std::string> {
        std::ifstream in(from / std::filesystem::path(url.substr(url.rfind('/') + 1)), std::ios::binary);
        if (!in) return std::nullopt;
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    hooks.download = [from](const std::string& url, const std::filesystem::path& file, std::uint64_t,
                            const std::function<bool(std::uint64_t)>& progress) {
        std::ifstream in(from / std::filesystem::path(url.substr(url.rfind('/') + 1)), std::ios::binary);
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        if (!in || !out) return false;
        std::vector<char> buffer(1 << 16);
        std::uint64_t written = 0;
        while (in) {
            in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            out.write(buffer.data(), in.gcount());
            written += static_cast<std::uint64_t>(in.gcount());
            if (!progress(written)) return false;
        }
        return static_cast<bool>(out);
    };
    return hooks;
}

// --install-update DIR: the latest release, installed into DIR.
// @orig none: port's self-update
int install_update(const std::filesystem::path& dir, const std::string& exe_name) {
    const auto release_json = http_get(kLatestReleaseUrl);
    const auto release = release_json ? parse_latest_release(*release_json) : std::nullopt;
    if (!release) {
        std::fprintf(stderr, "cannot read the latest release\n");
        return 1;
    }
    const char* suffix = platform_archive_suffix();
    SelfUpdater updater(update_hooks({}), dir, exe_name, suffix ? suffix : "");
    if (!updater.can_install(*release)) {
        std::fprintf(stderr, "release %s has no package for this system\n", release->version.text().c_str());
        return 1;
    }
    std::printf("installing %s into %s (replacing %s)\n", release->version.text().c_str(), dir.string().c_str(),
                exe_name.c_str());
    updater.start(*release);
    for (UpdatePhase last = UpdatePhase::kIdle;;) {
        const UpdateStatus status = updater.status();
        if (status.phase != last || status.phase == UpdatePhase::kDownloading) {
            std::printf("\rphase %d: %llu / %llu bytes   ", static_cast<int>(status.phase),
                        static_cast<unsigned long long>(status.done), static_cast<unsigned long long>(status.total));
            std::fflush(stdout);
            last = status.phase;
        }
        if (status.phase == UpdatePhase::kDone) {
            std::printf("\ndone: the old files are kept as .old, listed in .update-backup.txt\n");
            return 0;
        }
        if (status.phase == UpdatePhase::kFailed) {
            std::printf("\nfailed (%d): %s\n", static_cast<int>(status.failure), status.detail.c_str());
            return 1;
        }
        SDL_Delay(50);
    }
}

// The browser, on a page (the release of the update notice).
// @orig none: port's online news
void open_url(const std::string& url) {
#if SDL_VERSION_ATLEAST(2, 0, 14)
    if (SDL_OpenURL(url.c_str()) != 0) std::fprintf(stderr, "cannot open %s: %s\n", url.c_str(), SDL_GetError());
#else
    std::fprintf(stderr, "cannot open %s: SDL too old\n", url.c_str());
#endif
}

// Port addition (issue #59): holds the frames to a rate of their own
// (GameConfig::frame_limit), on the performance counter: each frame starts a
// period after the one before, whatever the frame took (a frame more than a
// period late starts the count again).
class FramePacer {
public:
    // @orig none: port's frame rate limit
    void wait(int fps) {
        const std::uint64_t freq = SDL_GetPerformanceFrequency();
        const std::uint64_t period = freq / static_cast<std::uint64_t>(fps);
        std::uint64_t now = SDL_GetPerformanceCounter();
        if (fps != fps_ || next_ == 0 || now > next_ + period) {
            next_ = now;
            fps_ = fps;
        }
        while (now < next_) {
            // Asleep but for the last 2 ms, which SDL_Delay could overshoot.
            const double ms = 1000.0 * static_cast<double>(next_ - now) / static_cast<double>(freq);
            if (ms > 2.0) SDL_Delay(static_cast<Uint32>(ms - 2.0));
            now = SDL_GetPerformanceCounter();
        }
        next_ += period;
    }
    void reset() { next_ = 0; }

private:
    std::uint64_t next_ = 0;
    int fps_ = 0;
};

// The performance overlay (F11, or --perf at start; No Remorse issue #35):
// where a frame's time goes, averaged over half a second, in the top left
// corner of the screen. Drawn over the world, so never lit.
class PerfOverlay {
public:
    // One frame's milliseconds: the game's update, the world drawn (with the
    // lighting's capture), the lighting's shade, the picture presented (with
    // the wait for the screen's refresh when vsync is on).
    struct Frame {
        double total = 0, update = 0, draw = 0, light = 0, present = 0;
    };

    // @orig none: port's performance overlay
    void add(const Frame& f, const WorldLighting* lighting) {
        sum_.total += f.total, sum_.update += f.update, sum_.draw += f.draw, sum_.light += f.light;
        sum_.present += f.present;
        worst_ = std::max(worst_, f.total);
        if (lighting && lighting->captured()) {
            const LightingTimes& t = lighting->times();
            light_.capture += t.capture, light_.gather += t.gather, light_.prepare += t.prepare, light_.cpu += t.cpu;
            light_.gpu.upload += t.gpu.upload, light_.gpu.draw += t.gpu.draw, light_.gpu.readback += t.gpu.readback;
            light_.used_gpu = t.used_gpu;
            light_.lights = t.lights, light_.boxes = t.boxes, light_.puffs = t.puffs;
            light_.max_tile_lights = t.max_tile_lights;
            ++lit_frames_;
        }
        ++frames_;
        if (sum_.total < 500) return;
        const double n = double(frames_), m = double(std::max(lit_frames_, 1));
        lines_.clear();
        char text[160];
        std::snprintf(text, sizeof text, "%.0f FPS  FRAME %.1f MS  WORST %.1f", 1000.0 * n / sum_.total,
                      sum_.total / n, worst_);
        lines_.push_back(text);
        std::snprintf(text, sizeof text, "GAME %.1f  DRAW %.1f  LIGHT %.1f  SHOW %.1f", sum_.update / n, sum_.draw / n,
                      sum_.light / n, sum_.present / n);
        lines_.push_back(text);
        if (lit_frames_ > 0) {
            std::snprintf(text, sizeof text, "CAPTURE %.1f  GATHER %.1f  %s %.1f", light_.capture / m,
                          light_.gather / m, light_.used_gpu ? "PREPARE" : "PROCESSOR",
                          (light_.used_gpu ? light_.prepare : light_.cpu) / m);
            lines_.push_back(text);
            if (light_.used_gpu) {
                std::snprintf(text, sizeof text, "GPU: SEND %.1f  SHADE %.1f  READ %.1f", light_.gpu.upload / m,
                              light_.gpu.draw / m, light_.gpu.readback / m);
                lines_.push_back(text);
            }
            std::snprintf(text, sizeof text, "LIGHTS %zu  BOXES %zu  PUFFS %zu  TILE %d", light_.lights,
                          light_.boxes, light_.puffs, light_.max_tile_lights);
            lines_.push_back(text);
        }
        sum_ = {};
        light_ = {};
        worst_ = 0;
        frames_ = lit_frames_ = 0;
    }

    // `extra`: lines under the figures (quality, view size, GPU).
    // @orig none: port's performance overlay
    void draw(Surface8& screen, const FontSet& fonts, const Palette& palette, const std::vector<std::string>& extra) const {
        // The brightest and darkest colours that do not cycle (palette_cycle.hpp).
        int bright = 15, dark = 0;
        const auto lum = [&](int i) {
            const Rgb& c = palette.colors[i];
            return c.r * 3 + c.g * 6 + c.b;
        };
        for (int i = 15; i < 256; ++i) {
            if (lum(i) > lum(bright)) bright = i;
            if (lum(i) < lum(dark)) dark = i;
        }
        std::vector<std::string> all = lines_;
        all.insert(all.end(), extra.begin(), extra.end());
        if (all.empty()) return;
        constexpr int kFont = 6, kLine = 12, kX = 6, kY = 6;
        int width = 0;
        for (const std::string& line : all) width = std::max(width, TextWriter(fonts, kFont).measure(line).width);
        fill_rect(screen, kX - 4, kY - 3, std::min(kX + width + 4, screen.width - 1),
                  std::min(kY + kLine * static_cast<int>(all.size()) + 2, screen.height - 1),
                  static_cast<std::uint8_t>(dark));
        int y = kY + TextWriter(fonts, kFont).baseline();
        for (const std::string& line : all) {
            print_tinted(screen, fonts, kFont, kX, y, line, bright);
            y += kLine;
        }
    }

private:
    Frame sum_;
    LightingTimes light_;
    double worst_ = 0;
    int frames_ = 0, lit_frames_ = 0;
    std::vector<std::string> lines_;
};

// The overlay's lines under the figures: the lighting's quality, the view's
// size, the GPU.
// @orig none: port's performance overlay
std::vector<std::string> perf_details(const Game& game, const Surface8& screen, const GlLighting* gpu) {
    std::vector<std::string> lines;
    char text[200];
    static const char* const kQualities[] = {"LOW", "MEDIUM", "HIGH"};
    if (game.config().lighting) {
        std::snprintf(text, sizeof text, "VIEW %dX%d  LIGHTING %s", screen.width, screen.height,
                      kQualities[std::clamp(game.config().lighting_quality, 0, 2)]);
    } else {
        std::snprintf(text, sizeof text, "VIEW %dX%d  LIGHTING OFF", screen.width, screen.height);
    }
    lines.push_back(text);
    if (gpu && game.config().lighting) {
        std::string name = gpu->description();
        for (char& c : name) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        lines.push_back(name.substr(0, 60));
    }
    return lines;
}

void print_faults(Game& game) {
    for (const auto& f : game.machine().faults()) {
        std::fprintf(stderr, "usecode fault: %s (class 0x%04X ip 0x%04X)\n", f.message.c_str(), f.class_id, f.ip);
    }
}

}  // namespace

#ifdef __ANDROID__
namespace {

struct VirtualPadEvent {
    bool is_axis;
    int code;
    int value;
};

std::mutex g_virtual_pad_mutex;
std::vector<VirtualPadEvent> g_virtual_pad_queue;

// @orig none: the Android port tells its activity whether the touch overlay shows
void notify_android_ui_state(bool in_play, bool physical_pad) {
    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    jobject activity = static_cast<jobject>(SDL_AndroidGetActivity());
    if (!env || !activity) return;
    jclass cls = env->GetObjectClass(activity);
    if (cls) {
        jmethodID mid = env->GetMethodID(cls, "onGameUiStateChanged", "(ZZ)V");
        if (mid) {
            env->CallVoidMethod(activity, mid, in_play ? JNI_TRUE : JNI_FALSE,
                                physical_pad ? JNI_TRUE : JNI_FALSE);
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(cls);
    }
    env->DeleteLocalRef(activity);
}

}  // namespace

extern "C" JNIEXPORT void JNICALL
Java_org_crusader_noremorse_CrusaderActivity_nativePadButton(JNIEnv*, jclass, jint button, jboolean pressed) {
    const std::lock_guard<std::mutex> lock(g_virtual_pad_mutex);
    g_virtual_pad_queue.push_back({false, static_cast<int>(button), pressed ? 1 : 0});
}

extern "C" JNIEXPORT void JNICALL
Java_org_crusader_noremorse_CrusaderActivity_nativePadAxis(JNIEnv*, jclass, jint axis, jint value) {
    const std::lock_guard<std::mutex> lock(g_virtual_pad_mutex);
    g_virtual_pad_queue.push_back({true, static_cast<int>(axis), static_cast<int>(value)});
}
#endif

// @orig none: command line and SDL start-up of the port
int main(int argc, char** argv) {
#ifndef __ANDROID__
    SDL_SetMainReady();
#endif
    // The file this program runs from, before anything renames it (an update).
    const std::filesystem::path exe = current_executable();
    std::string port_version = CRUSADER_VERSION;  // --port-version
    std::filesystem::path install_update_dir;     // --install-update
    bool restart = false;                         // an update was installed: start again
    std::filesystem::path data = "data", iso, mod;
    int start_map = 0, start_egg = 0x1E;
    int save = 1, frames = 0;
    bool new_game = false, save_given = false, fullscreen = false, debug_title = false, auto_save_names = false;
    int png_width = Game::kScreenWidth, png_height = Game::kScreenHeight;
    bool classic = false;  // --classic: the original 640 x 480 view, stretched to the window
    bool lighting = false;  // --lighting: the 3D lighting on for this run (GameConfig::lighting)
    bool cpu_lighting = false;  // --cpu-lighting: the 3D lighting on the processor, not the GPU
    bool sync_lighting = false;  // --sync-lighting: each frame's GPU lighting waited for (no overlap)
    bool perf = false;          // --perf: the performance overlay shown from the start (F11 switches it)
    bool original_view = false; // --original: the original game (F3 in play), for before / after pictures
    bool laurie = false;
    double gamma = 1.0;
    std::int32_t scroll_x = 0, scroll_y = 0;
    bool laser = false, laser_red = false, laser_green = false, laser_blue = false;
    bool christmas = false;
    int turn = 0;
    int face = -1;  // --face N: the aim held to direction N (0..15) for the whole run
    int fire_hold = 0;  // --fire-hold N: the fire key held for the first N frames, then released
    std::string load_file;
    bool walk = false, fire = false, menu = false, menu_load = false, menu_credits = false, menu_options = false, menu_gamepad = false, menu_display = false, menu_voxels = false,
         menu_new = false, menu_no_limit = false, menu_news = false;
    bool offline = false, online_ask = false;
    std::filesystem::path voxel_model;
    bool generate_voxels = false;  // --generate-voxels: the Silencer voxel library generated, then exit
#ifdef __ANDROID__
    offline = true;
#endif
    std::filesystem::path online_from;  // --online-from DIR: release.json and news.json, not the network
    std::string png, wav, movie;
    std::filesystem::path save_to;  // --save-to FILE: the state after the frames, saved there
    int use = 0;
    int hit = 0;  // --hit ID: the item shot (200 damage of fire type 2, from the player) before the frames
    MovieKind movie_kind = MovieKind::kCutscene;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--version") == 0) {
            std::printf("crusader-no-remorse %s\n", CRUSADER_VERSION);
            return 0;
        }
        if (std::strcmp(argv[i], "--save") == 0 && i + 1 < argc) save = std::stoi(argv[++i]), save_given = true;
        else if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) frames = std::stoi(argv[++i]);
        else if (std::strcmp(argv[i], "--png") == 0 && i + 1 < argc) png = argv[++i];
        else if (std::strcmp(argv[i], "--wav") == 0 && i + 1 < argc) wav = argv[++i];
        else if (std::strcmp(argv[i], "--save-to") == 0 && i + 1 < argc) save_to = argv[++i];
        else if (std::strcmp(argv[i], "--new-game") == 0) new_game = true;
        else if (std::strcmp(argv[i], "--mod") == 0 && i + 1 < argc) mod = argv[++i];
        else if (std::strcmp(argv[i], "--map") == 0 && i + 1 < argc) start_map = std::stoi(argv[++i], nullptr, 0), new_game = true;
        else if (std::strcmp(argv[i], "--egg") == 0 && i + 1 < argc) start_egg = std::stoi(argv[++i], nullptr, 0);
        else if (std::strcmp(argv[i], "--fullscreen") == 0) fullscreen = true;
        else if (std::strcmp(argv[i], "--auto-save-names") == 0) auto_save_names = true;  // consoles without a keyboard
        else if (std::strcmp(argv[i], "--debug-title") == 0) debug_title = true;  // diagnostics in the window title
        else if (std::strcmp(argv[i], "--classic") == 0) classic = true;
        else if (std::strcmp(argv[i], "--size") == 0 && i + 1 < argc) {  // with --png: the screen's size, e.g. 960x540
            std::sscanf(argv[++i], "%dx%d", &png_width, &png_height);
        }
        else if (std::strcmp(argv[i], "--gamma") == 0 && i + 1 < argc) gamma = std::stod(argv[++i]);
        else if (std::strcmp(argv[i], "--movie") == 0 && i + 1 < argc) movie = argv[++i];
        else if (std::strcmp(argv[i], "--movie-overlay") == 0 && i + 1 < argc) {
            movie = argv[++i];
            movie_kind = MovieKind::kOverlay;
        }
        else if (std::strcmp(argv[i], "--walk") == 0) walk = true;
        else if (std::strcmp(argv[i], "--fire") == 0) fire = true;
        else if (std::strcmp(argv[i], "--fire-hold") == 0 && i + 1 < argc) fire_hold = std::stoi(argv[++i]);
        else if (std::strcmp(argv[i], "--laser") == 0) laser = true;
        else if (std::strcmp(argv[i], "--laser-red") == 0) laser = laser_red = true;
        else if (std::strcmp(argv[i], "--laser-green") == 0) laser = laser_green = true;
        else if (std::strcmp(argv[i], "--laser-blue") == 0) laser = laser_blue = true;
        else if (std::strcmp(argv[i], "--christmas") == 0) christmas = true;
        else if (std::strcmp(argv[i], "--turn") == 0 && i + 1 < argc) turn = std::stoi(argv[++i]);
        else if (std::strcmp(argv[i], "--face") == 0 && i + 1 < argc) face = std::stoi(argv[++i]);
        else if (std::strcmp(argv[i], "--load") == 0 && i + 1 < argc) load_file = argv[++i], save_given = true;
        else if (std::strcmp(argv[i], "--lighting") == 0) lighting = true;
        else if (std::strcmp(argv[i], "--cpu-lighting") == 0) cpu_lighting = true;
        else if (std::strcmp(argv[i], "--sync-lighting") == 0) sync_lighting = true;
        else if (std::strcmp(argv[i], "--perf") == 0) perf = true;
        else if (std::strcmp(argv[i], "--original") == 0) original_view = true;
        else if (std::strcmp(argv[i], "--use") == 0 && i + 1 < argc) use = std::stoi(argv[++i]);
        else if (std::strcmp(argv[i], "--hit") == 0 && i + 1 < argc) hit = std::stoi(argv[++i]);
        else if (std::strcmp(argv[i], "--menu") == 0) menu = true;
        else if (std::strcmp(argv[i], "--menu-load") == 0) menu = menu_load = true;
        else if (std::strcmp(argv[i], "--menu-credits") == 0) menu = menu_credits = true;
        else if (std::strcmp(argv[i], "--menu-options") == 0) menu = menu_options = true;
        else if (std::strcmp(argv[i], "--menu-gamepad") == 0) menu = menu_options = menu_gamepad = true;
        else if (std::strcmp(argv[i], "--menu-display") == 0) menu = menu_options = menu_display = true;
        else if (std::strcmp(argv[i], "--menu-voxels") == 0) menu = menu_options = menu_voxels = true;
        else if (std::strcmp(argv[i], "--menu-new") == 0) menu = menu_new = true;
        else if (std::strcmp(argv[i], "--menu-no-limit") == 0) menu = menu_no_limit = true;
        else if (std::strcmp(argv[i], "--menu-news") == 0) menu = menu_news = true;
        else if (std::strcmp(argv[i], "--offline") == 0) offline = true;
        else if (std::strcmp(argv[i], "--voxel-silencer") == 0 && i + 1 < argc) voxel_model = argv[++i];
        else if (std::strcmp(argv[i], "--generate-voxels") == 0) generate_voxels = true;
        else if (std::strcmp(argv[i], "--check-online") == 0) return check_online();
        else if (std::strcmp(argv[i], "--online-from") == 0 && i + 1 < argc) online_from = argv[++i];
        else if (std::strcmp(argv[i], "--port-version") == 0 && i + 1 < argc) port_version = argv[++i];
        else if (std::strcmp(argv[i], "--install-update") == 0 && i + 1 < argc) install_update_dir = argv[++i];
        else if (std::strcmp(argv[i], "--online-ask") == 0) online_ask = true;
        else if (std::strcmp(argv[i], "--scroll") == 0 && i + 2 < argc) {
            scroll_x = std::stoi(argv[++i]);
            scroll_y = std::stoi(argv[++i]);
        }
        else if (std::strncmp(argv[i], "-laurie", 7) == 0) laurie = true;  // CRUSYS_1050_093D: the cheats enabled
        else if (std::filesystem::path p = argv[i]; is_disc_image(p)) iso = p;
        else data = argv[i];
    }

    if (!install_update_dir.empty()) {
        SDL_Init(SDL_INIT_TIMER);  // SDL_Delay
        return install_update(install_update_dir, exe.filename().string());
    }

    try {
        // The data folder holds an install of the game, or an ISO of the CD
        // that is extracted into it on the first launch.
#ifdef __ANDROID__
        auto_save_names = true;
        EnhancementsScreen::set_widescreen_option(true);
        if (const std::filesystem::path base = data.parent_path(); !base.empty()) {
            if (chdir(base.c_str()) != 0) {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "chdir(%s) failed", base.c_str());
            }
        }
#endif

        prepare_game_data(data, iso);
        if (!std::filesystem::exists(data / "STATIC")) {
            throw std::runtime_error("no game data in '" + data.string() +
                                     "': copy the files of an install of the game (French 1.08, US 1.23 or English 1.01) there, or its .iso image (GAME.GOG in the GOG release)");
        }
        // The language files (port addition): the "languages" folder next to
        // the executable, else in the current folder.
        {
            std::filesystem::path languages = "languages";
            if (char* base = SDL_GetBasePath()) {
                const std::filesystem::path beside = std::filesystem::path(base) / "languages";
                SDL_free(base);
                if (std::error_code error; std::filesystem::is_directory(beside, error)) languages = beside;
            }
            set_languages_dir(languages);
        }
        // The No Regret data (port addition, GitHub issue #25,
        // core/no_regret.hpp): after CRUSADER.CFG's "noregret", the "noregret"
        // folder next to the executable, then in the current folder, then the
        // "isos" folders likewise.
        {
            std::vector<std::filesystem::path> dirs;
            std::filesystem::path beside;
            if (char* base = SDL_GetBasePath()) {
                beside = base;
                SDL_free(base);
            }
            if (!beside.empty()) dirs.push_back(beside / "noregret");
            dirs.push_back("noregret");
            if (!beside.empty()) dirs.push_back(beside / "isos");
            dirs.push_back("isos");
            set_no_regret_dirs(std::move(dirs));
        }
        // The ceiling lights (port addition, engine/world/ceiling_lights.hpp):
        // the "ceiling_lights" folder of the mod, then the one next to the
        // executable, else in the current folder.
        {
            std::vector<std::filesystem::path> dirs;
            if (!mod.empty()) dirs.push_back(mod / "ceiling_lights");
            if (char* base = SDL_GetBasePath()) {
                dirs.push_back(std::filesystem::path(base) / "ceiling_lights");
                SDL_free(base);
            }
            dirs.push_back("ceiling_lights");
            set_ceiling_lights_dirs(std::move(dirs));
        }
        // SDL_Quit runs last, after the destructors of the window, the audio, the
        // controller and the GPU lighting, which still call SDL (and the GL library
        // it unloads): closing the controller after SDL_Quit crashed with
        // sdl2-compat (SDL3) on exit (issue #23), deleting the GL objects after it
        // crashed too (issue #28). Declared first, so destroyed last.
        struct SdlQuitLast {
            ~SdlQuitLast() { SDL_Quit(); }
        } sdl_quit_last;
        Game game(data, {}, mod);
        if (generate_voxels) return game.generate_voxel_library_now();
        if (!voxel_model.empty()) game.load_voxel_silencer(voxel_model);
        game.allow_voxel_generation();
        game.set_port_version(port_version);
        // Port addition: at the first launch, the main menu asks which game
        // to play, original or enhanced.
        game.enable_edition_choice();
        // The online news and update notice (port addition): in play, from
        // the network once the player agreed; --online-from reads files.
        if (!online_from.empty()) {
            game.config().check_updates = game.config().check_news = online_ask ? -1 : 1;
            game.enable_online(
                [online_from](const std::string& url) -> std::optional<std::string> {
                    std::ifstream in(online_from / (url == kLatestReleaseUrl ? "release.json" : "news.json"),
                                     std::ios::binary);
                    if (!in) return std::nullopt;
                    return std::string(std::istreambuf_iterator<char>(in), {});
                },
                open_url, true);
        } else if (!offline && png.empty()) {
            game.enable_online([](const std::string& url) { return http_get(url); }, open_url);
        }
        // The self-update (port addition): the folder of the executable; first
        // the files an earlier update left (its ".old" files, now unused).
        if (!exe.empty() && !offline && png.empty()) {
            clean_after_update(exe.parent_path());
            game.enable_self_update(update_hooks(online_from), exe.parent_path(), exe.filename().string(),
                                    platform_archive_suffix());
        } else if (!exe.empty() && !online_from.empty()) {  // tools: no thread
            game.enable_self_update(update_hooks(online_from), exe.parent_path(), exe.filename().string(),
                                    platform_archive_suffix(), true);
        }

        if (lighting) game.config().lighting = true;
        // The 3D lighting on the GPU when there is one (else on the processor),
        // made the first time the option is on; --cpu-lighting keeps it on the
        // processor.
        std::unique_ptr<GlLighting> lighting_gpu;
        bool lighting_gpu_tried = cpu_lighting;
        auto start_lighting_gpu = [&] {
            if (lighting_gpu_tried || !game.config().lighting) return;
            lighting_gpu_tried = true;
            std::string why;
            lighting_gpu = GlLighting::create(&why);
            if (lighting_gpu) game.set_lighting_gpu(lighting_gpu.get());
            else std::fprintf(stderr, "3D lighting on the processor: %s\n", why.c_str());
        };
        start_lighting_gpu();
        game.set_auto_save_names(auto_save_names);
        {
            const std::time_t now = std::time(nullptr);
            std::tm date{};
#ifdef _WIN32
            const bool known = localtime_s(&date, &now) == 0;
#else
            const bool known = localtime_r(&now, &date) != nullptr;
#endif
            const bool december = christmas || (known && is_christmas(date));
            game.set_christmas(december);
            EnhancementsScreen::set_christmas_option(december);
        }
        if (start_map > 0) game.set_start(start_map, static_cast<std::uint16_t>(start_egg));
        if (laurie) game.enable_cheats();
        // No game asked for: the start-up, as when the original is launched
        // (the movies, then the menu). The tools (--png, --movie) keep
        // loading save 1.
        const bool start_up = !new_game && !save_given && png.empty() && movie.empty();
        if (new_game) game.new_game(0);
        else if (start_up) game.start_up();
        else if (!load_file.empty()) game.load_save_file(load_file);
        else game.load_save(save);
        if (laser) game.config().laser_sight = true;
        if (laser_red) game.config().laser_colour = 0;
        if (laser_green) game.config().laser_colour = 1;
        if (laser_blue) game.config().laser_colour = 2;
        if (original_view) game.toggle_original_view();
        if (!movie.empty()) game.play_movie(movie, movie_kind);
        Surface8 screen(png_width, png_height);
        RenderStats stats;

        if (!png.empty()) {
            // --walk: the up arrow is held for the whole run.
            if (walk) game.key(0x48, true, true, 0);
            game.capture_sound(!wav.empty());
            if (use) use_item(game.world(), static_cast<ObjId>(use));
            if (hit) apply_damage(game.kernel(), game.world(), game.animations(), static_cast<ObjId>(hit), 1, 0, 200, 2);
            for (int i = 0; i < frames; ++i) {
                if (scroll_x || scroll_y) game.move_camera(scroll_x, scroll_y);
                // --face N: the aim held to direction N (diagnostics): the
                // combat stance and the NPC's direction, each frame (an
                // animation of the save would turn it back).
                if (face >= 0) {
                    auto record = game.world().npc_record(1);
                    if (!record.empty()) {
                        record[npc::kCombatFlags] = static_cast<std::uint8_t>(record[npc::kCombatFlags] | 0x08);
                        record[npc::kDirection] = static_cast<std::uint8_t>(face & 15);
                        record[npc::kLastAnim] = static_cast<std::uint8_t>(static_cast<std::uint16_t>(ActorAction::kCombatStand));
                        record[npc::kLastAnim + 1] = 0;
                        record[npc::kAnimFrame] = 0;
                    }
                }
                // --fire: space tapped every 40 frames
                if (fire && i % 40 == 0) {
                    game.key(0x39, false, true, 0, ' ');
                    game.key(0x39, false, false, 0);
                }
                // --fire-hold: space held for the first N frames.
                if (fire_hold > 0 && i == 0) game.key(0x39, false, true, 0, ' ');
                if (fire_hold > 0 && i == fire_hold) game.key(0x39, false, false, 0);
                // --turn: an arrow held for the last |N| frames.
                if (turn != 0 && i == frames - std::abs(turn)) game.key(turn > 0 ? 0x4D : 0x4B, true, true, 0);
                game.update(kFrameUs);
                // The lighting's smoke starts from what each frame shows, and
                // each frame is lit, as in play.
                if (lighting) {
                    game.render(screen, &stats);
                    std::vector<std::uint32_t> lit_now;
                    game.render_lit(screen, lit_now);
                }
            }
            if (!wav.empty()) write_wav(wav, game.captured_sound(), AsylumMixer::kMixRate);
            if (!save_to.empty()) {
                // Saved in slot 1 of a scratch folder (the game's own slots
                // untouched), then moved to FILE.
                const auto dir = std::filesystem::temp_directory_path() / "crusader-save-to";
                std::filesystem::remove_all(dir);
                std::filesystem::create_directories(dir);
                game.set_save_dir(dir);
                game.set_save_name(1, save_to.stem().string());
                game.save_game(1);
                std::filesystem::copy_file(dir / "SAVEGAME.1", save_to, std::filesystem::copy_options::overwrite_existing);
                std::filesystem::remove_all(dir);
            }
            if (menu) {  // --menu: Escape, as pressed in play
                game.key(0x01, false, true, 0, 0x1B);
                game.mouse_move(320, 240);
            }
            if (menu_news) {  // right to "options", up to "news", Enter
                for (const std::uint8_t scancode : {std::uint8_t{0x4D}, std::uint8_t{0x48}}) {
                    game.key(scancode, true, true, 0);
                    game.key(scancode, true, false, 0);
                }
                game.key(0x1C, false, true, 0, 0x0D);
                game.key(0x1C, false, false, 0);
            }
            if (menu_load) {  // then down to "load" and Enter
                game.key(0x50, true, true, 0);
                game.key(0x1C, false, true, 0, 0x0D);
            }
            if (menu_credits || menu_no_limit) {  // right, down to "crusader / no limit"
                game.key(0x4D, true, true, 0);
                game.key(0x4D, true, false, 0);
                game.key(0x50, true, true, 0);
                game.key(0x50, true, false, 0);
            }
            if (menu_credits) {  // down to "credits", Enter, then --frames N
                game.key(0x50, true, true, 0);
                game.key(0x50, true, false, 0);
                game.key(0x1C, false, true, 0, 0x0D);
                game.key(0x1C, false, false, 0);
                for (int i = 0; i < frames; ++i) game.update(kFrameUs);
            }
            if (menu_options) {  // right to "options", Enter
                game.key(0x4D, true, true, 0);
                game.key(0x4D, true, false, 0);
                game.key(0x1C, false, true, 0, 0x0D);
                game.key(0x1C, false, false, 0);
            }
            if (menu_gamepad || menu_display || menu_voxels) {  // then the enhancements button, clicked
                game.mouse_move(440, 330);
                game.mouse_button(1, true, 440, 330);
                game.mouse_button(1, false, 440, 330);
                auto press = [&](std::uint8_t scancode, std::uint8_t ascii) {
                    game.key(scancode, scancode != 0x1C, true, 0, ascii);
                    game.key(scancode, scancode != 0x1C, false, 0);
                };
                if (menu_display) press(0x50, 0);  // down to DISPLAY
                if (menu_voxels)
                    for (int i = 0; i < 3; ++i) press(0x50, 0);  // down to GAME
                press(0x1C, 0x0D);                 // the page (CONTROLS first)
                if (menu_gamepad) {  // CONTROLLER, the second row (KEYBOARD AND MOUSE first)
                    press(0x50, 0);
                    press(0x1C, 0x0D);
                }
                if (menu_voxels) {  // VOXEL SILENCER switched on: its library generated for 5 s
                    for (int i = 0; i < 4; ++i) press(0x50, 0);
                    press(0x1C, 0x0D);
                    for (int i = 0; i < 300; ++i) {
                        game.update(kFrameUs);
                        std::this_thread::sleep_for(std::chrono::milliseconds(16));
                    }
                }
            }
            if (menu_new) {  // Enter on "new game": the difficulty screen
                game.key(0x1C, false, true, 0, 0x0D);
                game.key(0x1C, false, false, 0);
            }
            game.render(screen, &stats);
            if (perf) {  // what the overlay looks like (its figures: those of the last frame)
                PerfOverlay overlay;
                std::vector<std::uint32_t> lit;
                const std::uint64_t t0 = SDL_GetPerformanceCounter();
                game.render_lit(screen, lit);
                const double light_ms =
                    1000.0 * double(SDL_GetPerformanceCounter() - t0) / double(SDL_GetPerformanceFrequency());
                overlay.add({500, 0, 0, light_ms, 0}, game.lighting());
                overlay.draw(screen, game.fonts(), game.palette(), perf_details(game, screen, lighting_gpu.get()));
            }
            std::vector<std::uint32_t> lit;
            const bool lit_frame = game.render_lit(screen, lit);
            const bool argb_frame = game.frame_overlays(screen, lit_frame).draw(lit, lit_frame);
            if (argb_frame) {
                std::vector<std::uint8_t> rgb(lit.size() * 3);
                for (std::size_t i = 0; i < lit.size(); ++i) {
                    rgb[i * 3] = static_cast<std::uint8_t>(lit[i] >> 16);
                    rgb[i * 3 + 1] = static_cast<std::uint8_t>(lit[i] >> 8);
                    rgb[i * 3 + 2] = static_cast<std::uint8_t>(lit[i]);
                }
                write_png_rgb(png, screen.width, screen.height, rgb.data());
            } else {
                write_png(png, screen, game.palette());
            }
            std::printf("%s\n", diagnostics(game, stats, 0).c_str());
            for (const auto& [n, calls] : game.machine().unbound_intrinsic_calls()) {
                std::printf("  missing intrinsic 0x%03X: %u calls\n", n, calls);
            }
            print_faults(game);
            return game.machine().faults().empty() ? 0 : 2;
        }

        // The options screen saves its settings, as the original does.
        game.set_config_file(data / "CRUSADER.CFG");
        // The window mode the player last chose with Alt+Enter (issue #40).
        if (game.config().fullscreen) fullscreen = true;
        // Gamescope (Steam Deck Gaming mode, issue #58) has no window manager:
        // the window is never maximised, stays 640 x 480 x 2 and is shown 4:3
        // whatever the resolution. Fullscreen takes the size of its output.
        if (const char* desktop = std::getenv("XDG_CURRENT_DESKTOP");
            std::getenv("GAMESCOPE_WAYLAND_DISPLAY") || (desktop && std::strstr(desktop, "gamescope"))) {
            fullscreen = true;
        }
#ifdef __ANDROID__
        SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
        // Issue #62: a window that is not fullscreen keeps the status and
        // navigation bars, and its surface is smaller than the screen SDL
        // draws for (the picture was cut at the top). Fullscreen is SDL's
        // immersive mode, the bars hidden until swiped in.
        fullscreen = true;
#endif
        SdlPresenter presenter(kWindowTitle, Game::kScreenWidth, Game::kScreenHeight, 2, fullscreen);
        presenter.set_gamma(gamma);
        install_real_shift();  // Windows: Shift + keypad with Num Lock on (issue #14)
        if (!classic && !fullscreen) presenter.maximize();
        // Started in fullscreen: the first return to a window is maximised too
        // (SDL would give back the small window it was created with).
        bool maximize_on_window = !classic && fullscreen;
        // Native resolution: the game is drawn at the largest whole fraction of
        // the window that is still 640 x 480 or more, so the pixels keep their
        // shape and a wider window shows more of the surroundings.
        std::vector<std::uint32_t> lit;  // the lit frame (GameConfig::lighting)
        auto fit_screen = [&]() {
#ifdef __ANDROID__
            if (!classic && game.played_config().widescreen_16_9) {
                constexpr int kWideW = 854;  // 480 * 16 / 9, even for exact ui_x_ = 107
                constexpr int kWideH = Game::kScreenHeight;
                game.set_view_zoom_limit(100);
                if (screen.width != kWideW || screen.height != kWideH) {
                    screen = Surface8(kWideW, kWideH);
                    presenter.resize(kWideW, kWideH);
                }
                return;
            }
#endif
            int w = 0, h = 0;
            presenter.output_size(&w, &h);
            if (classic || !game.played_config().native_resolution) w = Game::kScreenWidth, h = Game::kScreenHeight;
            // Pixel size in hundredths: the biggest the window allows (x1 at least), then
            // the one chosen (x1.5 fits a 1360 x 768 screen, where the whole multiple is 1).
            const int limit = std::max(100, std::min(w * 100 / Game::kScreenWidth, h * 100 / Game::kScreenHeight));
            game.set_view_zoom_limit(limit);
            int scale = limit / 100 * 100;  // AUTO: whole multiples only
            if (const int zoom = game.played_config().view_zoom_pct) scale = zoom <= limit ? zoom : scale;
            const int vw = std::max(Game::kScreenWidth, w * 100 / scale), vh = std::max(Game::kScreenHeight, h * 100 / scale);
            if (vw != screen.width || vh != screen.height) {
                screen = Surface8(vw, vh);
                presenter.resize(vw, vh);
            }
        };
        std::unique_ptr<SdlAudio> audio;
        if (game.audio()) {
            audio = std::make_unique<SdlAudio>(game.audio()->mixer);
            game.set_audio_device(audio->ok());
        }
        SDL_ShowCursor(SDL_DISABLE);  // the game draws its own cursor
        // In play the game puts the mouse back at (320, 200) after each move
        // (world_mouse.hpp): SDL's relative mode gives the same motion
        // without warping the system pointer.
        bool relative_mouse = false;
        Gamepad gamepad;
        gamepad.init();
        game.set_vibration_handler([&gamepad](std::uint16_t low, std::uint16_t high, std::uint32_t duration) {
            gamepad.rumble(low, high, duration);
        });
        const bool pad_debug = std::getenv("CRUSADER_PAD_DEBUG") != nullptr;  // see sdl_gamepad.cpp
        // Unbuffered: MSVC has no line buffering (_IOLBF is full buffering) and
        // rejects a size of 0 with it, which ended the game at once.
        if (pad_debug) std::setvbuf(stdout, nullptr, _IONBF, 0);
        gamepad.set_settings(&game.config().pad);
        // The player's keyboard and mouse bindings (issue #34).
        KeyRemap remap;
        remap.set_settings(&game.config().keys);
        key_char_hook = &key_char;
        std::uint64_t last = SDL_GetPerformanceCounter();
        const double freq = static_cast<double>(SDL_GetPerformanceFrequency());
        double fps = 0;
        PerfOverlay overlay;
        PerfOverlay::Frame frame_times;
        const auto ms = [freq](std::uint64_t from, std::uint64_t to) { return 1000.0 * double(to - from) / freq; };
        // Port addition (overlapped lighting): the frame whose lit picture
        // the GPU is making, shown at the next one (once it is made and
        // handed over): what goes over it, as it was then.
        std::optional<FrameOverlays> in_flight;
        std::vector<std::uint32_t> shown_argb;
        const auto show_in_flight = [&] {
            if (!in_flight) return;
            const bool lit_ok = lighting_gpu && lighting_gpu->collect(shown_argb);
            if (!lit_ok) game.lighting_gpu_failed();  // shown unlit, the atlas sent again
            if (in_flight->draw(shown_argb, lit_ok) || lit_ok) {
                presenter.present_argb(shown_argb.data(), in_flight->width, in_flight->height);
            } else {
                Surface8 unlit(in_flight->width, in_flight->height);
                unlit.pixels.assign(in_flight->final_layer, in_flight->final_layer + unlit.pixels.size());
                presenter.present(unlit, in_flight->palette);
            }
            in_flight.reset();
        };
#ifdef __ANDROID__
        bool ui_state_sent = false;
        bool last_in_play = false;
        bool last_physical_pad = false;
        bool vpad_aim_was_active = false;
        int vpad_right_x = 0, vpad_right_y = 0;
#endif
        bool running = true;
        FramePacer pacer;
        while (running) {
            // Port addition (issue #59): the frame rate limit, waited for
            // before the events so that they are fresh. A screen at that rate
            // or below needs no clock: its vertical sync already holds the
            // game to it, and a clock of our own would beat against it.
            const int frame_limit = game.config().frame_limit;
            const int refresh = presenter.refresh_rate();
            if (frame_limit > 0 && !(refresh > 0 && refresh <= frame_limit + 1)) pacer.wait(frame_limit);
            else pacer.reset();
            const bool analogue_movement = game.analogue_movement_enabled();
            gamepad.set_roll_combo(game.roll_combo_available());
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                remap.set_play(game.mouse_in_play());
                if (ev.type == SDL_QUIT || ev.type == SDL_APP_TERMINATING) running = false;
#ifdef __ANDROID__
                if ((ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) && ev.key.keysym.scancode == SDL_SCANCODE_AC_BACK) {
                    if (!ev.key.repeat) game.key(0x01, false, ev.type == SDL_KEYDOWN, 0, 0x1B);
                    continue;
                }
#endif
                if (gamepad.feed(ev)) {
                    if (gamepad.quit_requested()) running = false;
                    continue;
                }
                // F11: the performance overlay on / off, not sent to the game.
                if ((ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) && ev.key.keysym.scancode == SDL_SCANCODE_F11) {
                    if (ev.type == SDL_KEYDOWN && !ev.key.repeat) perf = !perf;
                    continue;
                }
                // Alt+Enter: fullscreen on / off, not sent to the game; the
                // next start opens the same way (issue #40).
                if ((ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) && ev.key.keysym.sym == SDLK_RETURN &&
                    (ev.key.keysym.mod & KMOD_ALT)) {
                    if (ev.type == SDL_KEYDOWN && !ev.key.repeat) {
                        const bool on = presenter.toggle_fullscreen();
                        game.remember_fullscreen(on);
                        if (!on && maximize_on_window) {
                            presenter.maximize();
                            maximize_on_window = false;
                        }
                    }
                    continue;
                }
                // The keyboard screen waits for an input to bind: the next key
                // (but Escape, which cancels) or mouse button goes to it.
                if (game.waiting_for_key()) {
                    if (ev.type == SDL_KEYDOWN && !ev.key.repeat && ev.key.keysym.scancode != SDL_SCANCODE_ESCAPE) {
                        if (auto k = translate_key(ev)) {
                            game.key_input(key_input(k->scancode, k->extended));
                            continue;
                        }
                    }
                    if (ev.type == SDL_MOUSEBUTTONDOWN) {
                        if (auto m = translate_mouse(ev); m && m->button) {
                            game.key_input(kInputMouse + m->button);
                            continue;
                        }
                    }
                    if (ev.type == SDL_MOUSEWHEEL && ev.wheel.y != 0) {
                        game.key_input(kInputMouse + ((ev.wheel.y > 0) != (ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED)
                                                          ? kMouseWheelUp : kMouseWheelDown));
                        continue;
                    }
                }
                // The wheel, bound to an action: one key press per notch (issue #57).
                if (ev.type == SDL_MOUSEWHEEL && ev.wheel.y != 0) {
                    const bool up = (ev.wheel.y > 0) != (ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED);
                    for (int n = std::min(std::abs(ev.wheel.y), 4); n > 0; --n) {
                        std::vector<KeyEvent> keys;
                        if (!remap.wheel(up, &keys)) break;
                        for (const KeyEvent& r : keys) game.key(r.scancode, r.extended, r.pressed, r.flags, r.ascii);
                    }
                    continue;
                }
                if (auto k = translate_key(ev)) {
                    if (pad_debug) std::printf("[key] sdl keyboard %02x%s %s%s\n", k->scancode, k->extended ? " ext" : "", k->pressed ? "down" : "up", k->shift() ? " shift" : "");
                    for (const KeyEvent& r : remap.key(*k)) game.key(r.scancode, r.extended, r.pressed, r.flags, r.ascii);
                }
                if (auto m = translate_mouse(ev)) {
                    // A mouse button bound to an action sends its key instead.
                    if (m->kind != MouseEvent::Kind::Move) {
                        std::vector<KeyEvent> keys;
                        if (remap.mouse_button(m->button, m->kind == MouseEvent::Kind::ButtonDown, &keys)) {
                            for (const KeyEvent& r : keys) game.key(r.scancode, r.extended, r.pressed, r.flags, r.ascii);
                            continue;
                        }
                    }
                    if (relative_mouse) {
                        const bool move = m->kind == MouseEvent::Kind::Move;
                        m->x = game.cursor().x() + (move ? m->dx : 0);
                        m->y = game.cursor().y() + (move ? m->dy : 0);
                    } else {  // the menus are 640 x 480, centred in the screen
                        m->x -= game.ui_x();
                        m->y -= game.ui_y();
                    }
                    if (m->kind == MouseEvent::Kind::Move) game.mouse_move(m->x, m->y);
                    else game.mouse_button(m->button, m->kind == MouseEvent::Kind::ButtonDown, m->x, m->y);
                }
            }
            const std::uint64_t now = SDL_GetPerformanceCounter();
            const double seconds = static_cast<double>(now - last) / freq;
            last = now;
            fps = fps * 0.95 + (seconds > 0 ? 0.05 / seconds : 0);

#ifdef __ANDROID__
            {
                std::vector<VirtualPadEvent> vpad;
                {
                    const std::lock_guard<std::mutex> lock(g_virtual_pad_mutex);
                    vpad.swap(g_virtual_pad_queue);
                }
                for (const VirtualPadEvent& ve : vpad) {
                    if (ve.is_axis) {
                        if (ve.code == SDL_CONTROLLER_AXIS_RIGHTX) vpad_right_x = ve.value;
                        else if (ve.code == SDL_CONTROLLER_AXIS_RIGHTY) vpad_right_y = ve.value;
                        gamepad.inject_axis(ve.code, ve.value);
                    } else {
                        gamepad.inject_button(ve.code, ve.value != 0);
                    }
                }
                // Ready the weapon on the rising edge of the virtual aim stick even if
                // Directional Aim is turned off (when Directional Aim is on, draw_on_aim handles it).
                const bool vpad_aim_now = (vpad_right_x != 0 || vpad_right_y != 0);
                if (vpad_aim_now && !vpad_aim_was_active && game.mouse_in_play() && !game.weapon_out() &&
                    game.played_config().draw_on_aim && !game.played_config().directional_aim) {
                    game.key(0x39, false, true, 0, ' ');
                    game.key(0x39, false, false, 0);
                }
                vpad_aim_was_active = vpad_aim_now;

                const bool cur_in_play = game.mouse_in_play();
                const bool cur_physical_pad = gamepad.connected();
                if (!ui_state_sent || cur_in_play != last_in_play || cur_physical_pad != last_physical_pad) {
                    ui_state_sent = true;
                    last_in_play = cur_in_play;
                    last_physical_pad = cur_physical_pad;
                    notify_android_ui_state(cur_in_play, cur_physical_pad);
                }
            }
#endif
            // The controller: A/B confirm/cancel in menus, its stick moves the mouse.
            // A spider bomb: the left stick only turns it. The right stick still
            // aims it, except with analogue movement.
            const bool spider = game.spider_control_active();
            const bool hold_aim = analogue_movement && spider;
            const bool analogue_player = analogue_movement && game.world().state.controlled_npc == 1;
            const bool steer_player = analogue_player && !spider;
            gamepad.set_free_movement(steer_player);
            gamepad.update(SDL_GetTicks());  // the sticks, now that both axes of each are in
            gamepad.set_menu(!game.mouse_in_play());
            gamepad.set_question(game.asks_yes_no());
            gamepad.set_capture(game.waiting_for_pad());
            gamepad.set_directional(analogue_player || game.played_config().directional_move);
            gamepad.set_directional_aim(analogue_player || game.played_config().directional_aim);
            gamepad.set_spider_control(spider && game.mouse_in_play(), hold_aim && game.mouse_in_play());
            gamepad.set_weapon_out(game.weapon_out());
            double aim_deg = 0;
            const bool aim_pushed = gamepad.aim_stick(&aim_deg);  // (argument order is unspecified)
            game.set_aim_stick(aim_pushed, aim_deg);
            double move_deg = 0;
            std::uint8_t move_key = 0;
            const bool move_pushed = steer_player && gamepad.move_stick(&move_deg, &move_key);
            game.set_move_stick(move_pushed, move_deg, move_key);
            for (const PadInput& i : gamepad.take_captured()) game.pad_button(i);
            for (const KeyEvent& k : gamepad.take_keys()) {
                if (pad_debug) std::printf("[key] pad %02x%s %s\n", k.scancode, k.extended ? " ext" : "", k.pressed ? "down" : "up");
                game.key(k.scancode, k.extended, k.pressed, k.flags, k.ascii);
            }
            game.set_fire_partial(gamepad.fire_partial());
            game.update_roll_input(gamepad.roll_mode_held(), gamepad.take_roll_direction());
            if (int dx, dy; (gamepad.mouse_motion(seconds, &dx, &dy), dx || dy)) {
                game.mouse_move(game.cursor().x() + dx, game.cursor().y() + dy);
            }

            const std::uint64_t t_update = SDL_GetPerformanceCounter();
            // With the limit, a frame a period, so a tick a frame at 60: the
            // clock's jitter (a frame a little late, the next a little early)
            // would otherwise give a frame no tick and the next two. The
            // period rounded up, as the kernel's tick (Game::update).
            std::uint32_t elapsed_us = static_cast<std::uint32_t>(seconds * 1'000'000);
            if (frame_limit > 0 && std::abs(seconds * frame_limit - 1.0) < 0.25) {
                elapsed_us = static_cast<std::uint32_t>((1'000'000 + frame_limit - 1) / frame_limit);
            }
            game.update(elapsed_us);
            frame_times.update = ms(t_update, SDL_GetPerformanceCounter());
            if (game.quit_requested()) running = false;
            if (game.mouse_in_play() != relative_mouse) {
                relative_mouse = game.mouse_in_play();
                SDL_SetRelativeMouseMode(relative_mouse ? SDL_TRUE : SDL_FALSE);
                // Back in a menu: the system pointer where the game's is.
                if (!relative_mouse) presenter.warp_mouse(game.cursor().x() + game.ui_x(), game.cursor().y() + game.ui_y());
            }
            fit_screen();
            presenter.set_smooth(game.played_config().smooth_scaling);
            start_lighting_gpu();  // when the option has just been switched on
            const std::uint64_t t_draw = SDL_GetPerformanceCounter();
            game.render(screen, &stats);
            frame_times.draw = ms(t_draw, SDL_GetPerformanceCounter());
            // The last frame's figures: this one's are not known yet.
            if (perf) overlay.draw(screen, game.fonts(), game.palette(), perf_details(game, screen, lighting_gpu.get()));
            if (debug_title) {
                int ow = 0, oh = 0;
                presenter.output_size(&ow, &oh);
                char size[64];
                std::snprintf(size, sizeof size, "  view %dx%d in %dx%d", screen.width, screen.height, ow, oh);
                presenter.set_title(diagnostics(game, stats, fps) + size);
            }
            // Port addition (lighting option): the world lit in 3D, in true
            // colour. On the GPU, overlapped: this frame is handed over, the
            // one before it (lit meanwhile) shown, and the processor goes on
            // with the next while the GPU lights this one (a frame later on
            // the screen; --sync-lighting: each waited for).
            const std::uint64_t t_light = SDL_GetPerformanceCounter();
            const bool lit_frame = game.render_lit(screen, lit, lighting_gpu && !sync_lighting);
            // Port addition: the laser sight and the Christmas snow and
            // fireworks, in true colour over either (FrameOverlays).
            FrameOverlays overlays = game.frame_overlays(screen, lit_frame);
            const bool submitted = lit_frame && game.lit_submitted();
            const std::uint64_t t_present = SDL_GetPerformanceCounter();
            // The frame in flight first: the frames keep their order.
            show_in_flight();
            if (submitted) {
                overlays.own();
                in_flight = std::move(overlays);
            } else if (overlays.draw(lit, lit_frame)) {
                presenter.present_argb(lit.data(), screen.width, screen.height);
            } else {
                presenter.present(screen, game.palette());
            }
            frame_times.light = ms(t_light, t_present);
            frame_times.present = ms(t_present, SDL_GetPerformanceCounter());
            frame_times.total = seconds * 1000.0;
            overlay.add(frame_times, lit_frame ? game.lighting() : nullptr);
        }
        print_faults(game);
        restart = game.restart_requested();
        if (!restart) return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "crusader-no-remorse", e.what(), nullptr);
        return 1;
    }
    // An update was installed: the window, the audio and SDL are closed, the
    // new executable takes over (core/self_update.hpp).
    if (!relaunch(exe, argc, argv)) {
        std::fprintf(stderr, "the update is installed, but %s could not be started again: start it by hand\n",
                     exe.string().c_str());
        return 1;
    }
    return 0;
}
