#pragma once
// Port addition: a player of Impulse Tracker modules (core/it_module.hpp) for
// the Christmas mode's music, mixed by AsylumMixer in place of the Asylum
// player (asylum_music.hpp): one tick per mixer buffer, mono, every channel
// of the module (no limit of 8), linear interpolation.
//
// The tick lasts 2.5 / tempo seconds; a row lasts `speed` ticks. On the first
// tick of a row the cells are read; the slides run on the other ticks. Past
// the last order the song starts again from the first, with the module's
// initial speed, tempo and global volume.
//
// Handled, with linear slides (Amiga slides are taken as linear):
//   notes (254: cut, 255 / 246: cut too: no envelopes in sample mode), a
//   sample number resetting the volume to the sample's, the volume column
//   (volume, fine and plain slides, G and H);
//   A speed, B order jump, C pattern break, D volume slide (fine too), E/F
//   pitch slides (fine and extra fine too, memory shared with G), G tone
//   portamento, H vibrato, J arpeggio, K (H + D), L (G + D), M / N channel
//   volume (slide), O sample offset (with SAx), SCx note cut, SDx note
//   delay, T tempo (and slides), U fine vibrato, V / W global volume.
// Ignored: the panning (X, P, S8x, Y: the output is mono), I tremor, Q
// retrigger, R tremolo, S other than A/C/D, Z.
//
// Level: a voice adds sample * volume * global volumes * music volume / 64 /
// 2 (8-bit units), as an Asylum voice does (asylum_voice.hpp), so a module
// sounds about as loud as the game's.

#include "core/it_module.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace crusader {

class ItPlayer {
public:
    explicit ItPlayer(int mix_rate);

    void load(std::shared_ptr<const ItModule> module);  // and start
    void stop();
    bool playing() const { return module_ != nullptr; }

    // The samples of the next tick (2.5 / tempo seconds; the fractions add up).
    int tick_length();
    // One tick: the cells on the first tick of a row, the effects on the others.
    void tick();
    // Adds the tick's `count` samples to `sum`, at music volume 0..64.
    void mix(std::int32_t* sum, std::size_t count, int music_volume);

    // For tests: the position, and a channel's pitch (semitones, C-5 = 60)
    // and volume (0..64).
    int order() const { return order_; }
    int row() const { return row_; }
    int speed() const { return speed_; }
    int tempo() const { return tempo_; }
    double pitch(int channel) const { return channels_[static_cast<std::size_t>(channel)].pitch; }
    int volume(int channel) const { return channels_[static_cast<std::size_t>(channel)].volume; }
    bool active(int channel) const { return channels_[static_cast<std::size_t>(channel)].voice.active; }

private:
    struct Voice {
        const ItSample* sample = nullptr;
        bool active = false;
        double pos = 0;
        int dir = 1;
        double step = 0;      // frames per output sample
        float gain = 0;       // current
        float target = 0;     // at the end of the ramp
    };
    struct Channel {
        Voice voice;
        int sample = 0;       // 1-based
        double pitch = 60;    // semitones
        double target = -1;   // tone portamento target, -1: none
        int volume = 0;       // 0..64
        int channel_volume = 64;
        // The row's effect.
        std::uint8_t command = 0;
        std::uint8_t param = 0;
        std::uint8_t volume_column = ItCell::kNone;
        ItCell delayed;       // SDx: the cell, read at tick `delay`
        int delay = -1;
        int cut = -1;         // SCx: the tick of the cut
        // Memories.
        std::uint8_t mem_d = 0, mem_efg = 0, mem_o = 0, mem_h = 0, mem_j = 0, mem_n = 0, mem_vol_slide = 0;
        std::uint8_t high_offset = 0;
        std::uint8_t vibrato_pos = 0;
        double vibrato = 0;   // semitones added this tick
        int arpeggio = 0;     // semitones added this tick
    };

    void restart();
    void next_row();
    void read_cell(int c, const ItCell& cell);
    void trigger(Channel& ch, int note, int offset);
    void tick_effects(int c);
    void volume_slide(Channel& ch, std::uint8_t param, bool first_tick);
    void pitch_slide(Channel& ch, std::uint8_t command, std::uint8_t param, bool first_tick);
    void tone_portamento(Channel& ch, int speed);
    void vibrato(Channel& ch, std::uint8_t param, int scale);
    void update_voice(Channel& ch);
    void mix_voice(Voice& v, std::int32_t* sum, std::size_t count, float scale) const;

    int mix_rate_;
    std::shared_ptr<const ItModule> module_;
    std::array<Channel, ItModule::kChannels> channels_{};
    std::vector<Voice> fading_;  // notes cut by a new one, faded out
    int order_ = 0;
    int pattern_ = -1;
    int row_ = -1;
    int tick_ = 0;
    int speed_ = 6;
    int tempo_ = 125;
    int global_volume_ = 128;
    int next_order_ = -1;  // B / C, at the end of the row
    int next_row_ = -1;
    double tick_fraction_ = 0;
};

}  // namespace crusader
