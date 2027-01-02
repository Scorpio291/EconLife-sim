#pragma once

#include <cstdint>
#include <vector>

namespace worldgen {

// A PNG file. `pixels` holds the rows from the top, without gaps; values of 16 bits come with
// their high byte first, as PNG wants them. `channels` is 1 for grey or 3 for colour.
std::vector<uint8_t> png_file(uint32_t width, uint32_t height, uint32_t channels, uint32_t bits,
                              const std::vector<uint8_t>& pixels);

}  // namespace worldgen
