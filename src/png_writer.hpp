#pragma once

#include <zlib.h>

#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

namespace coverio {

// Minimal, zero-stb RGBA8 PNG writer powered by system zlib.
class PngWriter {
public:
    static bool write_rgba(const std::string& path, int width, int height,
                           const std::vector<uint8_t>& rgba) {
        if (width <= 0 || height <= 0 ||
            rgba.size() < static_cast<size_t>(width) * static_cast<size_t>(height) * 4) {
            return false;
        }

        // Prepare filtered scanlines (filter type 1 = Sub for strong compression on flat dark areas).
        const size_t row_bytes = static_cast<size_t>(width) * 4;
        std::vector<uint8_t> raw(static_cast<size_t>(height) * (row_bytes + 1));

        for (int y = 0; y < height; ++y) {
            uint8_t* dst = raw.data() + static_cast<size_t>(y) * (row_bytes + 1);
            const uint8_t* src = rgba.data() + static_cast<size_t>(y) * row_bytes;
            dst[0] = 1;  // Sub filter
            for (size_t x = 0; x < row_bytes; ++x) {
                uint8_t left = (x >= 4) ? src[x - 4] : 0;
                dst[x + 1] = static_cast<uint8_t>(src[x] - left);
            }
        }

        uLongf comp_bound = compressBound(static_cast<uLong>(raw.size()));
        std::vector<uint8_t> compressed(comp_bound);
        int zres = compress2(compressed.data(), &comp_bound,
                             raw.data(), static_cast<uLong>(raw.size()),
                             Z_BEST_SPEED);
        if (zres != Z_OK) {
            return false;
        }
        compressed.resize(comp_bound);

        std::ofstream out(path, std::ios::binary);
        if (!out) return false;

        static const uint8_t kSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
        out.write(reinterpret_cast<const char*>(kSig), 8);

        // IHDR
        uint8_t ihdr[13];
        put_be32(ihdr + 0, static_cast<uint32_t>(width));
        put_be32(ihdr + 4, static_cast<uint32_t>(height));
        ihdr[8] = 8;   // bit depth
        ihdr[9] = 6;   // RGBA
        ihdr[10] = 0;  // deflate
        ihdr[11] = 0;  // adaptive filtering
        ihdr[12] = 0;  // no interlace
        write_chunk(out, "IHDR", ihdr, 13);

        // IDAT
        write_chunk(out, "IDAT", compressed.data(), compressed.size());

        // IEND
        write_chunk(out, "IEND", nullptr, 0);

        return static_cast<bool>(out);
    }

private:
    static void put_be32(uint8_t* dst, uint32_t v) {
        dst[0] = static_cast<uint8_t>((v >> 24) & 0xFF);
        dst[1] = static_cast<uint8_t>((v >> 16) & 0xFF);
        dst[2] = static_cast<uint8_t>((v >> 8) & 0xFF);
        dst[3] = static_cast<uint8_t>(v & 0xFF);
    }

    static void write_chunk(std::ofstream& out, const char type[4],
                            const uint8_t* data, size_t len) {
        uint8_t len_be[4];
        put_be32(len_be, static_cast<uint32_t>(len));
        out.write(reinterpret_cast<const char*>(len_be), 4);
        out.write(type, 4);
        if (len > 0 && data != nullptr) {
            out.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(len));
        }

        uLong crc = crc32(0L, Z_NULL, 0);
        crc = crc32(crc, reinterpret_cast<const Bytef*>(type), 4);
        if (len > 0 && data != nullptr) {
            crc = crc32(crc, data, static_cast<uInt>(len));
        }
        uint8_t crc_be[4];
        put_be32(crc_be, static_cast<uint32_t>(crc));
        out.write(reinterpret_cast<const char*>(crc_be), 4);
    }
};

}  // namespace coverio
