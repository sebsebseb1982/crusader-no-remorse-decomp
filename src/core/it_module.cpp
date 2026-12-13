#include "core/it_module.hpp"

#include <algorithm>
#include <cstring>

namespace crusader {

namespace {

struct Reader {
    std::span<const std::uint8_t> d;
    bool ok = true;
    // @orig none: port addition (bounds-checked reads)
    std::uint8_t u8(std::size_t at) {
        if (at >= d.size()) {
            ok = false;
            return 0;
        }
        return d[at];
    }
    std::uint16_t u16(std::size_t at) { return static_cast<std::uint16_t>(u8(at) | u8(at + 1) << 8); }
    std::uint32_t u32(std::size_t at) { return u16(at) | static_cast<std::uint32_t>(u16(at + 2)) << 16; }
};

// IT 2.14 / 2.15 compressed samples: blocks of 0x8000 frames (0x4000 for 16
// bits), each a u16 byte count then a bit stream of deltas whose width
// changes on escape codes; IT 2.15 deltas are of the deltas.
// @orig none: port addition (ITTECH.TXT, Impulse Tracker 2.14 sample compression)
bool decompress(Reader& r, std::size_t pos, std::size_t length, bool is16, bool it215, std::vector<std::int16_t>& out) {
    const int bits = is16 ? 16 : 8;
    const int max_width = bits + 1;
    out.clear();
    out.reserve(length);
    while (out.size() < length) {
        const std::size_t block_len = r.u16(pos);
        pos += 2;
        if (!r.ok || pos + block_len > r.d.size()) return false;
        const std::uint8_t* block = r.d.data() + pos;
        pos += block_len;
        std::size_t bit = 0;
        const auto read = [&](int n) {
            std::uint32_t v = 0;
            for (int i = 0; i < n; ++i, ++bit) {
                const std::size_t byte = bit >> 3;
                if (byte < block_len && (block[byte] >> (bit & 7) & 1)) v |= 1u << i;
            }
            return v;
        };
        const std::size_t count = std::min<std::size_t>(is16 ? 0x4000 : 0x8000, length - out.size());
        int width = max_width;
        std::int32_t d1 = 0;
        std::int32_t d2 = 0;
        std::size_t n = 0;
        while (n < count) {
            if (bit > block_len * 8) return false;
            std::uint32_t v = read(width);
            if (width < 7) {
                if (v == 1u << (width - 1)) {
                    const int w = static_cast<int>(read(is16 ? 4 : 3)) + 1;
                    width = w < width ? w : w + 1;
                    continue;
                }
            } else if (width < max_width) {
                const std::uint32_t border = ((is16 ? 0xFFFFu : 0xFFu) >> (max_width - width)) - (is16 ? 8 : 4);
                if (v > border && v <= border + (is16 ? 16 : 8)) {
                    const int w = static_cast<int>(v - border);
                    width = w < width ? w : w + 1;
                    continue;
                }
            } else if (v & (1u << bits)) {
                width = static_cast<int>((v + 1) & 0xFF);
                if (width < 1 || width > max_width) return false;
                continue;
            }
            // Sign-extend the value from its width.
            std::int32_t delta;
            if (width < max_width) {
                const int shift = 32 - width;
                delta = static_cast<std::int32_t>(v << shift) >> shift;
            } else {
                delta = static_cast<std::int32_t>(v << (32 - bits)) >> (32 - bits);
            }
            const auto wrap = [&](std::int32_t x) {
                return is16 ? static_cast<std::int32_t>(static_cast<std::int16_t>(x))
                            : static_cast<std::int32_t>(static_cast<std::int8_t>(x));
            };
            d1 = wrap(d1 + delta);
            d2 = wrap(d2 + d1);
            const std::int32_t s = it215 ? d2 : d1;
            out.push_back(static_cast<std::int16_t>(is16 ? s : s * 256));
            ++n;
        }
    }
    return true;
}

}  // namespace

const ItCell& ItPattern::cell(int row, int channel) const {
    static const ItCell kEmpty;
    const std::size_t at = static_cast<std::size_t>(row) * ItModule::kChannels + static_cast<std::size_t>(channel);
    return at < cells.size() ? cells[at] : kEmpty;
}

// @orig none: port addition (ITTECH.TXT)
std::optional<ItModule> ItModule::parse(std::span<const std::uint8_t> data) {
    Reader r{data};
    if (data.size() < 0xC0 || std::memcmp(data.data(), "IMPM", 4) != 0) return std::nullopt;
    const std::uint16_t order_count = r.u16(0x20);
    const std::uint16_t instrument_count = r.u16(0x22);
    const std::uint16_t sample_count = r.u16(0x24);
    const std::uint16_t pattern_count = r.u16(0x26);
    const std::uint16_t flags = r.u16(0x2C);
    if (flags & 4) return std::nullopt;  // instrument mode
    ItModule m;
    m.linear_slides = (flags & 8) != 0;
    m.global_volume = std::min<std::uint8_t>(r.u8(0x30), 128);
    m.speed = r.u8(0x32) ? r.u8(0x32) : 6;
    m.tempo = r.u8(0x33) >= 32 ? r.u8(0x33) : 125;
    for (int c = 0; c < kChannels; ++c) {
        // Bit 7 of the panning: the channel is off.
        const bool off = (r.u8(0x40 + static_cast<std::size_t>(c)) & 0x80) != 0;
        m.channel_volume[static_cast<std::size_t>(c)] = off ? 0 : std::min<std::uint8_t>(r.u8(0x80 + static_cast<std::size_t>(c)), 64);
    }
    std::size_t at = 0xC0;
    for (std::size_t i = 0; i < order_count; ++i) m.orders.push_back(r.u8(at + i));
    at += order_count + instrument_count * 4u;
    const std::size_t sample_table = at;
    const std::size_t pattern_table = at + sample_count * 4u;
    for (std::size_t i = 0; i < sample_count; ++i) {
        const std::size_t s = r.u32(sample_table + i * 4);
        if (r.u8(s) != 'I' || r.u8(s + 1) != 'M' || r.u8(s + 2) != 'P' || r.u8(s + 3) != 'S') return std::nullopt;
        ItSample smp;
        const std::uint8_t sflags = r.u8(s + 0x12);
        smp.global_volume = std::min<std::uint8_t>(r.u8(s + 0x11), 64);
        smp.volume = std::min<std::uint8_t>(r.u8(s + 0x13), 64);
        const std::uint8_t convert = r.u8(s + 0x2E);
        const std::uint32_t length = r.u32(s + 0x30);
        smp.loop_begin = r.u32(s + 0x34);
        smp.loop_end = r.u32(s + 0x38);
        smp.c5_speed = r.u32(s + 0x3C);
        const std::uint32_t pointer = r.u32(s + 0x48);
        const bool is16 = (sflags & 2) != 0;
        if ((sflags & 1) && length > 0 && length < (1u << 24)) {
            if (sflags & 8) {
                if (!decompress(r, pointer, length, is16, (convert & 4) != 0, smp.pcm)) return std::nullopt;
            } else {
                const std::size_t bytes = length * (is16 ? 2u : 1u);
                if (pointer + bytes > data.size()) return std::nullopt;
                smp.pcm.resize(length);
                const bool is_signed = (convert & 1) != 0;
                for (std::size_t k = 0; k < length; ++k) {
                    int v = is16 ? r.u16(pointer + 2 * k) : r.u8(pointer + k);
                    if (is16) v = is_signed ? static_cast<std::int16_t>(v) : v - 0x8000;
                    else v = (is_signed ? static_cast<std::int8_t>(v) : v - 0x80) * 256;
                    smp.pcm[k] = static_cast<std::int16_t>(v);
                }
            }
        }
        smp.loop = (sflags & 0x10) && smp.loop_end > smp.loop_begin && smp.loop_end <= smp.pcm.size();
        smp.ping_pong = (sflags & 0x40) != 0;
        m.samples.push_back(std::move(smp));
    }
    for (std::size_t i = 0; i < pattern_count; ++i) {
        ItPattern p;
        const std::size_t offset = r.u32(pattern_table + i * 4);
        if (offset == 0) {  // an empty pattern of 64 rows
            m.patterns.push_back(std::move(p));
            continue;
        }
        const std::size_t length = r.u16(offset);
        p.rows = r.u16(offset + 2);
        if (p.rows < 1 || p.rows > 200) return std::nullopt;
        p.cells.assign(static_cast<std::size_t>(p.rows) * kChannels, ItCell{});
        std::array<std::uint8_t, kChannels> mask{};
        std::array<ItCell, kChannels> last{};
        std::size_t pos = offset + 8;
        const std::size_t end = pos + length;
        int row = 0;
        while (row < p.rows && pos < end) {
            const std::uint8_t what = r.u8(pos++);
            if (what == 0) {
                ++row;
                continue;
            }
            const std::size_t c = (what - 1u) & 63u;
            if (what & 0x80) mask[c] = r.u8(pos++);
            ItCell& prev = last[c];
            ItCell& cell = p.cells[static_cast<std::size_t>(row) * kChannels + c];
            const std::uint8_t mk = mask[c];
            if (mk & 1) prev.note = r.u8(pos++);
            if (mk & 2) prev.sample = r.u8(pos++);
            if (mk & 4) prev.volume = r.u8(pos++);
            if (mk & 8) {
                prev.command = r.u8(pos++);
                prev.param = r.u8(pos++);
            }
            if (mk & 0x11) cell.note = prev.note;
            if (mk & 0x22) cell.sample = prev.sample;
            if (mk & 0x44) cell.volume = prev.volume;
            if (mk & 0x88) {
                cell.command = prev.command;
                cell.param = prev.param;
            }
        }
        if (!r.ok) return std::nullopt;
        m.patterns.push_back(std::move(p));
    }
    if (!r.ok) return std::nullopt;
    return m;
}

}  // namespace crusader
