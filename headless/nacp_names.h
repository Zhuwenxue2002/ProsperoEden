// SPDX-License-Identifier: GPL-3.0-or-later
// The title table of a compressed NACP: raw DEFLATE data in the NACP's language-entry buffer.
// A record is 0x300 bytes (a 0x200 application name and a 0x100 developer name); the table holds
// one per language. The stream is decoded into at most 32 records and must end inside that buffer,
// with no partial record left over.
#pragma once
#include <array>
#include <cstddef>
#include <string>
#include <vector>
#include <zlib.h>

namespace Eden {
inline constexpr std::size_t kNacpRecordSize = 0x300;
inline constexpr std::size_t kNacpNameSize = 0x200;
inline constexpr std::size_t kNacpMaxRecords = 32;
inline constexpr std::size_t kNacpCompressedSize = 0x2FFE;

// names: the application names of the records, in NACP language order; cleared when the stream is
// not a complete raw-DEFLATE stream, is larger than the NACP buffer, or leaves a partial record.
inline bool ReadCompressedNacpNames(const unsigned char* compressed, std::size_t size,
                                    std::vector<std::string>& names) {
    names.clear();
    if (!compressed || size == 0 || size > kNacpCompressedSize) return false;

    std::array<unsigned char, kNacpMaxRecords * kNacpRecordSize> output{};
    z_stream stream{};
    if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) return false;
    stream.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(compressed));
    stream.avail_in = static_cast<uInt>(size);
    stream.next_out = output.data();
    stream.avail_out = static_cast<uInt>(output.size());
    const int result = inflate(&stream, Z_FINISH);
    const std::size_t produced = static_cast<std::size_t>(stream.total_out);
    inflateEnd(&stream);

    if (result != Z_STREAM_END || produced % kNacpRecordSize != 0) return false;
    const std::size_t count = produced / kNacpRecordSize;
    if (count > kNacpMaxRecords) return false;
    names.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const unsigned char* record = output.data() + i * kNacpRecordSize;
        std::size_t length = 0;
        while (length < kNacpNameSize && record[length] != '\0') ++length;
        names.emplace_back(reinterpret_cast<const char*>(record), length);
    }
    return true;
}
} // namespace Eden
