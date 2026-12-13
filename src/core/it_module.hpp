#pragma once
// Port addition: Impulse Tracker modules (.it), for the Christmas mode's
// music (engine/audio/music.hpp: "Silent Night" by Necros, the composer of
// the game's music), played by engine/audio/it_player.hpp. The game itself
// only plays AMF modules (amf_module.hpp).
//
// Read: the header (speeds, global and channel volumes, orders), the samples
// (8 or 16 bits, mono, plain or IT 2.14 / 2.15 compressed, loops forward or
// ping-pong) and the patterns. Modules in instrument mode, and the samples'
// sustain loops, auto-vibrato and stereo data, are not handled: parse()
// refuses the first, ignores the others.
//
// File layout (ITTECH.TXT): "IMPM" at 0, then at 0x20 u16 order, instrument,
// sample and pattern counts, created-with, compatible-with, flags (bit 2:
// instruments, bit 3: linear slides), special; at 0x30 u8 global volume
// (0..128), mix volume, initial speed, initial tempo; at 0x40 64 channel
// pannings, at 0x80 64 channel volumes (0..64); at 0xC0 the orders (255: end,
// 254: skip), then u32 offsets of the instruments, the samples and the
// patterns.

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace crusader {

struct ItSample {
    std::vector<std::int16_t> pcm;  // 8-bit data scaled by 256
    std::uint8_t global_volume = 64;  // 0..64
    std::uint8_t volume = 64;         // default volume, 0..64
    std::uint32_t c5_speed = 8363;    // frames per second at C-5
    bool loop = false;
    bool ping_pong = false;
    std::uint32_t loop_begin = 0;
    std::uint32_t loop_end = 0;
};

struct ItCell {
    static constexpr std::uint8_t kNoNote = 253;  // unused by IT (255 is a note off)
    static constexpr std::uint8_t kNone = 0xFF;   // no volume (the column stops at 212)
    std::uint8_t note = kNoNote;  // 0..119 (C-5 = 60), 254 cut, 255 off, 246 fade
    std::uint8_t sample = 0;      // 0: none
    std::uint8_t volume = kNone;  // volume column
    std::uint8_t command = 0;     // 1 = A ... 26 = Z
    std::uint8_t param = 0;
};

struct ItPattern {
    int rows = 64;
    std::vector<ItCell> cells;  // rows * kChannels
    const ItCell& cell(int row, int channel) const;
};

class ItModule {
public:
    static constexpr int kChannels = 64;
    static constexpr std::uint8_t kEndOrder = 255;
    static constexpr std::uint8_t kSkipOrder = 254;

    static std::optional<ItModule> parse(std::span<const std::uint8_t> data);

    std::uint8_t global_volume = 128;
    std::uint8_t speed = 6;
    std::uint8_t tempo = 125;
    bool linear_slides = true;
    std::array<std::uint8_t, kChannels> channel_volume{};
    std::vector<std::uint8_t> orders;
    std::vector<ItSample> samples;
    std::vector<ItPattern> patterns;
};

}  // namespace crusader
