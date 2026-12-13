#include "engine/audio/it_player.hpp"

#include <algorithm>
#include <cmath>

namespace crusader {

namespace {

enum Command : std::uint8_t {
    kA = 1, kB, kC, kD, kE, kF, kG, kH, kI, kJ, kK, kL, kM, kN, kO, kP, kQ, kR, kS, kT, kU, kV, kW, kX, kY, kZ
};

constexpr int kRamp = 64;  // samples a volume change is ramped over (about 3 ms)
// Volume column G (193..202): the speeds of the Gxx it stands for.
constexpr std::array<std::uint8_t, 10> kVolumePorta = {0, 1, 4, 8, 16, 32, 64, 96, 128, 255};

double sine(std::uint8_t pos) { return std::sin(pos * (2.0 * 3.14159265358979323846 / 256.0)); }

bool is_note(std::uint8_t note) { return note < 120; }

}  // namespace

// @orig none: port addition (the Christmas music)
ItPlayer::ItPlayer(int mix_rate) : mix_rate_(mix_rate) {}

// @orig none: port addition (the Christmas music)
void ItPlayer::load(std::shared_ptr<const ItModule> module) {
    module_ = std::move(module);
    fading_.clear();
    channels_ = {};
    tick_fraction_ = 0;
    if (module_) restart();
}

// @orig none: port addition (the Christmas music)
void ItPlayer::stop() {
    module_.reset();
    fading_.clear();
    channels_ = {};
}

// @orig none: port addition (the Christmas music)
void ItPlayer::restart() {
    // The notes still sounding (the song looping) fade out.
    for (Channel& ch : channels_) {
        if (!ch.voice.active) continue;
        ch.voice.target = 0;
        fading_.push_back(ch.voice);
    }
    channels_ = {};
    for (std::size_t c = 0; c < channels_.size(); ++c) channels_[c].channel_volume = module_->channel_volume[c];
    order_ = 0;
    pattern_ = -1;
    row_ = -1;
    tick_ = 0;
    speed_ = module_->speed;
    tempo_ = module_->tempo;
    global_volume_ = module_->global_volume;
    next_order_ = next_row_ = -1;
}

// @orig none: port addition (the Christmas music)
int ItPlayer::tick_length() {
    const double exact = mix_rate_ * 2.5 / tempo_ + tick_fraction_;
    const int n = std::max(1, static_cast<int>(exact));
    tick_fraction_ = exact - n;
    return n;
}

// @orig none: port addition (the Christmas music)
void ItPlayer::tick() {
    if (!module_) return;
    if (tick_ == 0) next_row();
    if (!module_) return;
    for (int c = 0; c < ItModule::kChannels; ++c) {
        tick_effects(c);
        update_voice(channels_[static_cast<std::size_t>(c)]);
    }
    if (++tick_ >= speed_) tick_ = 0;
}

// @orig none: port addition (the Christmas music)
void ItPlayer::next_row() {
    const auto& orders = module_->orders;
    if (next_order_ >= 0 || next_row_ >= 0) {
        if (next_order_ >= 0) order_ = next_order_;
        row_ = std::max(next_row_, 0);
        pattern_ = -1;  // looked up again below
        next_order_ = next_row_ = -1;
    } else {
        ++row_;
        if (pattern_ >= 0 && row_ >= module_->patterns[static_cast<std::size_t>(pattern_)].rows) {
            ++order_;
            row_ = 0;
            pattern_ = -1;
        }
    }
    if (pattern_ < 0) {
        // The next order that names a pattern; past the end, the song starts
        // again (a missing pattern is skipped, as OpenMPT does).
        for (int tries = 0;; ++tries) {
            if (tries > 2 * static_cast<int>(orders.size()) + 2) {
                stop();
                return;
            }
            if (order_ >= static_cast<int>(orders.size()) || orders[static_cast<std::size_t>(order_)] == ItModule::kEndOrder) {
                restart();
                row_ = 0;
                continue;
            }
            const std::uint8_t p = orders[static_cast<std::size_t>(order_)];
            if (p == ItModule::kSkipOrder || p >= module_->patterns.size()) {
                ++order_;
                row_ = 0;
                continue;
            }
            pattern_ = p;
            break;
        }
        if (row_ >= module_->patterns[static_cast<std::size_t>(pattern_)].rows) row_ = 0;
    }
    const ItPattern& pattern = module_->patterns[static_cast<std::size_t>(pattern_)];
    for (int c = 0; c < ItModule::kChannels; ++c) {
        Channel& ch = channels_[static_cast<std::size_t>(c)];
        const ItCell& cell = pattern.cell(row_, c);
        ch.command = 0;
        ch.param = 0;
        ch.volume_column = ItCell::kNone;
        ch.delay = -1;
        ch.cut = -1;
        if (cell.command == kS && (cell.param >> 4) == 0xD && (cell.param & 0xF) != 0) {
            ch.delayed = cell;
            ch.delay = cell.param & 0xF;
            continue;
        }
        read_cell(c, cell);
    }
}

// @orig none: port addition (the Christmas music)
void ItPlayer::read_cell(int c, const ItCell& cell) {
    Channel& ch = channels_[static_cast<std::size_t>(c)];
    const std::uint8_t cmd = cell.command;
    std::uint8_t p = cell.param;
    ch.command = cmd;
    ch.param = p;
    ch.volume_column = cell.volume;
    if (cell.sample != 0 && cell.sample <= module_->samples.size()) {
        ch.sample = cell.sample;
        ch.volume = module_->samples[cell.sample - 1u].volume;
    }
    // Memories: a zero parameter takes the last one.
    switch (cmd) {
    case kD: case kK: case kL:
        if (p) ch.mem_d = p;
        break;
    case kE: case kF: case kG:
        if (p) ch.mem_efg = p;  // shared (no "compatible Gxx")
        break;
    case kH: case kU:
        if (p >> 4) ch.mem_h = static_cast<std::uint8_t>((ch.mem_h & 0x0F) | (p & 0xF0));
        if (p & 0x0F) ch.mem_h = static_cast<std::uint8_t>((ch.mem_h & 0xF0) | (p & 0x0F));
        break;
    case kJ:
        if (p) ch.mem_j = p;
        break;
    case kN:
        if (p) ch.mem_n = p;
        break;
    case kO:
        if (p) ch.mem_o = p;
        break;
    default:
        break;
    }
    const std::uint8_t vc = cell.volume;
    const bool volume_porta = vc >= 193 && vc <= 202;
    if (is_note(cell.note)) {
        if ((cmd == kG || cmd == kL || volume_porta) && ch.voice.active) {
            ch.target = cell.note;
        } else {
            int offset = 0;
            if (cmd == kO) offset = ch.mem_o * 256 + ch.high_offset * 65536;
            trigger(ch, cell.note, offset);
        }
    } else if (cell.note == 254 || cell.note == 255 || cell.note == 246) {
        if (ch.voice.active) {
            ch.voice.target = 0;
            fading_.push_back(ch.voice);
            ch.voice.active = false;
        }
    }
    // The volume column.
    if (vc <= 64) {
        ch.volume = vc;
    } else if (vc >= 65 && vc <= 84) {  // fine slides
        const int x = (vc - 65) % 10;
        if (x) ch.mem_vol_slide = static_cast<std::uint8_t>(x);
        const int amount = ch.mem_vol_slide;
        ch.volume = std::clamp(ch.volume + (vc < 75 ? amount : -amount), 0, 64);
    } else if (vc >= 85 && vc <= 104) {
        const int x = (vc - 85) % 10;
        if (x) ch.mem_vol_slide = static_cast<std::uint8_t>(x);
    } else if (vc >= 203 && vc <= 212) {
        if (vc > 203) ch.mem_h = static_cast<std::uint8_t>((ch.mem_h & 0xF0) | (vc - 203));
    }
    // The effects of the row's first tick.
    switch (cmd) {
    case kA:
        if (p) speed_ = p;
        break;
    case kB:
        next_order_ = p;
        if (next_row_ < 0) next_row_ = 0;
        break;
    case kC:
        next_row_ = (p >> 4) * 10 + (p & 0xF);
        if (next_order_ < 0) next_order_ = order_ + 1;
        break;
    case kD: case kK: case kL:
        volume_slide(ch, ch.mem_d, true);
        break;
    case kE: case kF:
        pitch_slide(ch, cmd, ch.mem_efg, true);
        break;
    case kM:
        ch.channel_volume = std::min<int>(p, 64);
        break;
    case kN: {
        const int x = ch.mem_n >> 4, y = ch.mem_n & 0xF;
        if (x == 0xF && y) ch.channel_volume = std::max(ch.channel_volume - y, 0);
        else if (y == 0xF && x) ch.channel_volume = std::min(ch.channel_volume + x, 64);
        break;
    }
    case kS:
        p = static_cast<std::uint8_t>(p & 0xF);
        if ((ch.param >> 4) == 0xA) ch.high_offset = p;
        else if ((ch.param >> 4) == 0xC) ch.cut = std::max<int>(p, 1);
        break;
    case kT:
        if (p >= 0x20) tempo_ = p;
        break;
    case kV:
        global_volume_ = std::min<int>(p, 128);
        break;
    case kW: {
        const int x = p >> 4, y = p & 0xF;
        if (x == 0xF && y) global_volume_ = std::max(global_volume_ - y, 0);
        else if (y == 0xF && x) global_volume_ = std::min(global_volume_ + x, 128);
        break;
    }
    default:
        break;
    }
}

// @orig none: port addition (the Christmas music)
void ItPlayer::trigger(Channel& ch, int note, int offset) {
    const bool valid = ch.sample > 0 && ch.sample <= static_cast<int>(module_->samples.size());
    const ItSample* s = valid ? &module_->samples[static_cast<std::size_t>(ch.sample - 1)] : nullptr;
    if (ch.voice.active && ch.voice.gain > 0) {
        // The note it cuts fades out instead of clicking.
        Voice old = ch.voice;
        old.target = 0;
        fading_.push_back(old);
    }
    ch.voice.active = false;
    if (!s || s->pcm.empty()) return;
    ch.voice.sample = s;
    ch.voice.active = true;
    ch.voice.pos = offset < static_cast<int>(s->pcm.size()) ? offset : 0;
    ch.voice.dir = 1;
    ch.voice.gain = 0;
    ch.pitch = note;
    ch.target = -1;
    ch.vibrato_pos = 0;
}

// @orig none: port addition (the Christmas music)
void ItPlayer::tick_effects(int c) {
    Channel& ch = channels_[static_cast<std::size_t>(c)];
    if (tick_ == ch.delay) read_cell(c, ch.delayed);
    if (tick_ == ch.cut) ch.volume = 0;
    const bool first = tick_ == 0;
    ch.vibrato = 0;
    ch.arpeggio = 0;
    const std::uint8_t vc = ch.volume_column;
    if (!first) {
        switch (ch.command) {
        case kD:
            volume_slide(ch, ch.mem_d, false);
            break;
        case kE: case kF:
            pitch_slide(ch, ch.command, ch.mem_efg, false);
            break;
        case kG:
            tone_portamento(ch, ch.mem_efg);
            break;
        case kK:
            volume_slide(ch, ch.mem_d, false);
            break;
        case kL:
            volume_slide(ch, ch.mem_d, false);
            tone_portamento(ch, ch.mem_efg);
            break;
        case kN: {
            const int x = ch.mem_n >> 4, y = ch.mem_n & 0xF;
            if (x == 0) ch.channel_volume = std::max(ch.channel_volume - y, 0);
            else if (y == 0) ch.channel_volume = std::min(ch.channel_volume + x, 64);
            break;
        }
        case kT:
            if (ch.param < 0x10) tempo_ = std::max(tempo_ - (ch.param & 0xF), 32);
            else if (ch.param < 0x20) tempo_ = std::min(tempo_ + (ch.param & 0xF), 255);
            break;
        case kW: {
            const int x = ch.param >> 4, y = ch.param & 0xF;
            if (x == 0) global_volume_ = std::max(global_volume_ - y, 0);
            else if (y == 0) global_volume_ = std::min(global_volume_ + x, 128);
            break;
        }
        default:
            break;
        }
        if (vc >= 85 && vc <= 94) ch.volume = std::min(ch.volume + ch.mem_vol_slide, 64);
        else if (vc >= 95 && vc <= 104) ch.volume = std::max(ch.volume - ch.mem_vol_slide, 0);
        else if (vc >= 193 && vc <= 202) tone_portamento(ch, kVolumePorta[vc - 193u]);
    }
    if (ch.command == kH || ch.command == kK || (vc >= 203 && vc <= 212)) vibrato(ch, ch.mem_h, 4);
    else if (ch.command == kU) vibrato(ch, ch.mem_h, 1);
    if (ch.command == kJ) {
        const int step = tick_ % 3;
        ch.arpeggio = step == 1 ? ch.mem_j >> 4 : step == 2 ? ch.mem_j & 0xF : 0;
    }
}

// @orig none: port addition (the Christmas music)
void ItPlayer::volume_slide(Channel& ch, std::uint8_t param, bool first_tick) {
    const int x = param >> 4, y = param & 0xF;
    if (x == 0xF && y != 0) {
        if (first_tick) ch.volume = std::max(ch.volume - y, 0);
    } else if (y == 0xF && x != 0) {
        if (first_tick) ch.volume = std::min(ch.volume + x, 64);
    } else if (!first_tick) {
        if (x == 0) ch.volume = std::max(ch.volume - y, 0);
        else if (y == 0) ch.volume = std::min(ch.volume + x, 64);
    }
}

// Linear slides: 64 units a semitone.
// @orig none: port addition (the Christmas music)
void ItPlayer::pitch_slide(Channel& ch, std::uint8_t command, std::uint8_t param, bool first_tick) {
    int units = 0;
    if (param >= 0xF0) {
        if (first_tick) units = (param & 0xF) * 4;
    } else if (param >= 0xE0) {
        if (first_tick) units = param & 0xF;
    } else if (!first_tick) {
        units = param * 4;
    }
    ch.pitch += (command == kF ? units : -units) / 64.0;
}

// @orig none: port addition (the Christmas music)
void ItPlayer::tone_portamento(Channel& ch, int speed) {
    if (ch.target < 0) return;
    const double step = speed * 4 / 64.0;
    ch.pitch = ch.pitch < ch.target ? std::min(ch.target, ch.pitch + step) : std::max(ch.target, ch.pitch - step);
}

// Hxy: depth y sixteenths of a semitone at the peak (Uxy: a quarter of it).
// @orig none: port addition (the Christmas music)
void ItPlayer::vibrato(Channel& ch, std::uint8_t param, int scale) {
    const int speed = param >> 4, depth = param & 0xF;
    ch.vibrato = sine(ch.vibrato_pos) * depth * scale / 64.0;
    if (tick_ != 0) ch.vibrato_pos = static_cast<std::uint8_t>(ch.vibrato_pos + speed * 4);
}

// @orig none: port addition (the Christmas music)
void ItPlayer::update_voice(Channel& ch) {
    Voice& v = ch.voice;
    if (!v.active) return;
    const double pitch = ch.pitch + ch.vibrato + ch.arpeggio;
    v.step = v.sample->c5_speed * std::pow(2.0, (pitch - 60.0) / 12.0) / mix_rate_;
    v.target = static_cast<float>(ch.volume / 64.0 * global_volume_ / 128.0 * v.sample->global_volume / 64.0 *
                                  ch.channel_volume / 64.0);
}

// @orig none: port addition (the Christmas music)
void ItPlayer::mix_voice(Voice& v, std::int32_t* sum, std::size_t count, float scale) const {
    const ItSample& s = *v.sample;
    const auto length = static_cast<double>(s.pcm.size());
    const auto loop_begin = static_cast<double>(s.loop_begin);
    const auto loop_end = static_cast<double>(s.loop_end);
    const std::size_t ramp = std::min<std::size_t>(count, kRamp);
    const float from = v.gain;
    float g = from;
    for (std::size_t i = 0; i < count; ++i) {
        if (i < ramp) g = from + (v.target - from) * static_cast<float>(i + 1) / static_cast<float>(ramp);
        const auto at = static_cast<std::size_t>(v.pos);
        const double frac = v.pos - static_cast<double>(at);
        const float s0 = s.pcm[at];
        float s1 = s0;
        if (at + 1 < s.pcm.size() && (!s.loop || at + 1 < s.loop_end)) s1 = s.pcm[at + 1];
        else if (s.loop && !s.ping_pong) s1 = s.pcm[s.loop_begin];
        sum[i] += static_cast<std::int32_t>((s0 + (s1 - s0) * static_cast<float>(frac)) * g * scale);
        v.pos += v.step * v.dir;
        if (s.loop) {
            if (s.ping_pong) {
                const double top = loop_end - 1;
                if (v.dir > 0 && v.pos >= top) {
                    v.pos = std::max(loop_begin, 2 * top - v.pos);
                    v.dir = -1;
                } else if (v.dir < 0 && v.pos < loop_begin) {
                    v.pos = std::min(top, 2 * loop_begin - v.pos);
                    v.dir = 1;
                }
            } else if (v.pos >= loop_end) {
                v.pos = loop_begin + std::fmod(v.pos - loop_begin, loop_end - loop_begin);
            }
        } else if (v.pos >= length) {
            v.active = false;
            break;
        }
    }
    v.gain = ramp == count ? g : v.target;
}

// @orig none: port addition (the Christmas music)
void ItPlayer::mix(std::int32_t* sum, std::size_t count, int music_volume) {
    if (!module_) return;
    // pcm (8-bit units * 256) * gain * volume 64 * music volume / 64 / 2.
    const float scale = static_cast<float>(music_volume) / 512.0f;
    for (Channel& ch : channels_) {
        if (ch.voice.active) mix_voice(ch.voice, sum, count, scale);
    }
    for (Voice& v : fading_) {
        if (v.active) mix_voice(v, sum, count, scale);
    }
    std::erase_if(fading_, [](const Voice& v) { return !v.active || v.gain <= 0; });
}

}  // namespace crusader
