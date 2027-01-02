#include "png.h"

#include <algorithm>
#include <array>
#include <cstddef>

namespace worldgen {

namespace {

void put32(std::vector<uint8_t>& to, uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8)
        to.push_back(static_cast<uint8_t>(v >> shift));
}

// Writes deflate's codes, lowest bit first.
class Bits {
   public:
    explicit Bits(std::vector<uint8_t>& to) : to_(to) {}
    void put(uint32_t value, int count) {
        kept_ |= uint64_t{value} << held_;
        held_ += count;
        while (held_ >= 8) {
            to_.push_back(static_cast<uint8_t>(kept_ & 0xFFu));
            kept_ >>= 8;
            held_ -= 8;
        }
    }
    // The fixed codes of RFC 1951, 3.2.6; these go highest bit first.
    void symbol(uint32_t s) {
        if (s < 144)
            code(0x30 + s, 8);
        else if (s < 256)
            code(0x190 + s - 144, 9);
        else if (s < 280)
            code(s - 256, 7);
        else
            code(0xC0 + s - 280, 8);
    }
    void code(uint32_t value, int count) {
        uint32_t turned = 0;
        for (int k = 0; k < count; ++k)
            turned |= ((value >> k) & 1u) << (count - 1 - k);
        put(turned, count);
    }
    void end() {
        if (held_ > 0)
            put(0, 8 - held_);
    }

   private:
    std::vector<uint8_t>& to_;
    uint64_t kept_ = 0;
    int held_ = 0;
};

// Shortens only pixels that are the same as the one before them. That is little work, needs no
// compression library, and is most of what there is to gain in maps of water or of snow.
std::vector<uint8_t> with_runs(const std::vector<uint8_t>& raw, std::size_t back) {
    static constexpr std::array<uint32_t, 29> kFrom = {3,  4,  5,  6,   7,   8,   9,   10,  11, 13,
                                                       15, 17, 19, 23,  27,  31,  35,  43,  51, 59,
                                                       67, 83, 99, 115, 131, 163, 195, 227, 258};
    static constexpr std::array<int, 29> kMore = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                                  2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    std::vector<uint8_t> out;
    Bits bits(out);
    bits.put(1, 1);  // the last block
    bits.put(1, 2);  // with the fixed codes
    for (std::size_t i = 0; i < raw.size();) {
        std::size_t run = 0;
        if (i >= back) {
            while (run < 258 && i + run < raw.size() && raw[i + run] == raw[i + run - back])
                ++run;
        }
        if (run < 3) {
            bits.symbol(raw[i++]);
            continue;
        }
        std::size_t k = kFrom.size() - 1;
        while (kFrom[k] > run)
            --k;
        bits.symbol(257 + static_cast<uint32_t>(k));
        bits.put(static_cast<uint32_t>(run) - kFrom[k], kMore[k]);
        bits.code(static_cast<uint32_t>(back) - 1, 5);  // distances 1 to 4 have codes 0 to 3
        i += run;
    }
    bits.symbol(256);
    bits.end();
    return out;
}

std::vector<uint8_t> stored(const std::vector<uint8_t>& raw) {
    std::vector<uint8_t> out;
    out.reserve(raw.size() + raw.size() / 65535 * 5 + 5);
    for (std::size_t from = 0; from < raw.size(); from += 65535) {
        const std::size_t size = std::min<std::size_t>(65535, raw.size() - from);
        out.push_back(from + size == raw.size() ? 1 : 0);
        out.push_back(static_cast<uint8_t>(size & 0xFFu));
        out.push_back(static_cast<uint8_t>(size >> 8));
        out.push_back(static_cast<uint8_t>(~size & 0xFFu));
        out.push_back(static_cast<uint8_t>((~size >> 8) & 0xFFu));
        const auto begin = raw.begin() + static_cast<std::ptrdiff_t>(from);
        out.insert(out.end(), begin, begin + static_cast<std::ptrdiff_t>(size));
    }
    return out;
}

}  // namespace

std::vector<uint8_t> png_file(uint32_t width, uint32_t height, uint32_t channels, uint32_t bits,
                              const std::vector<uint8_t>& pixels) {
    std::vector<uint8_t> out = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::array<uint32_t, 256> table{};
    for (uint32_t n = 0; n < 256; ++n) {
        uint32_t c = n;
        for (int k = 0; k < 8; ++k)
            c = (c & 1u) != 0u ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        table[n] = c;
    }
    const auto chunk = [&](const char* type, const std::vector<uint8_t>& data) {
        put32(out, static_cast<uint32_t>(data.size()));
        const std::size_t begin = out.size();
        out.insert(out.end(), type, type + 4);
        out.insert(out.end(), data.begin(), data.end());
        uint32_t crc = 0xFFFFFFFFu;
        for (std::size_t i = begin; i < out.size(); ++i)
            crc = table[(crc ^ out[i]) & 0xFFu] ^ (crc >> 8);
        put32(out, crc ^ 0xFFFFFFFFu);
    };

    std::vector<uint8_t> header;
    put32(header, width);
    put32(header, height);
    header.insert(header.end(), {static_cast<uint8_t>(bits),
                                 static_cast<uint8_t>(channels == 3 ? 2 : 0), 0, 0, 0});
    chunk("IHDR", header);

    const std::size_t pixel = std::size_t{channels} * bits / 8, stride = width * pixel;
    std::vector<uint8_t> raw;
    raw.reserve((stride + 1) * height);
    for (uint32_t y = 0; y < height; ++y) {
        raw.push_back(0);
        const auto row = pixels.begin() + static_cast<std::ptrdiff_t>(y * stride);
        raw.insert(raw.end(), row, row + static_cast<std::ptrdiff_t>(stride));
    }
    uint32_t a = 1, b = 0;
    for (const uint8_t v : raw) {
        a = (a + v) % 65521;
        b = (b + a) % 65521;
    }
    std::vector<uint8_t> packed = with_runs(raw, pixel);
    if (packed.size() > raw.size())
        packed = stored(raw);
    packed.insert(packed.begin(), {0x78, 0x01});
    put32(packed, (b << 16) | a);
    chunk("IDAT", packed);
    chunk("IEND", {});
    return out;
}

}  // namespace worldgen
