// SPDX-License-Identifier: GPL-3.0-or-later
// Host check of the file-read path: a short profiles.dat must fail ReadObject instead of reading
// past the mapping, ReadSpan must return only the complete elements that are actually there,
// sequential reads must advance the mmap cursor, and a mapping must still be made when open()
// returns descriptor 0.
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <fcntl.h>
#include <unistd.h>

#include "common/fs/file.h"

int main() {
    using Common::FS::FileAccessMode;
    using Common::FS::FileType;
    using Common::FS::IOFile;

    char folder[] = "/tmp/eden-iofile-XXXXXX";
    assert(mkdtemp(folder));
    const std::filesystem::path file = std::filesystem::path(folder) / "profiles.dat";

    // Non-empty, but smaller than the 0x650-byte profile record Eden reads.
    std::array<unsigned char, 0x100> bytes{};
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        bytes[i] = static_cast<unsigned char>(i);
    }
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        assert(out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    }

    {
        IOFile input(file, FileAccessMode::Read, FileType::BinaryFile);
        assert(input.IsOpen());
        assert(input.IsMappedFile());
        std::array<unsigned char, 0x650> record{};
        // This is the condition profile_manager.cpp uses to enter its "smaller than expected"
        // recovery path. Without the bound check the mmap copy walks past the short mapping.
        assert(!input.ReadObject(record));
        assert(input.Tell() == 0);
    }

    {
        IOFile input(file, FileAccessMode::Read, FileType::BinaryFile);
        assert(input.IsOpen());
        assert(input.IsMappedFile());
        std::array<unsigned char, 16> tail{};
        assert(input.ReadAt(tail.data(), tail.size(), 0xF8) == 8);
        assert(input.ReadAt(tail.data(), tail.size(), 0x100) == 0);
    }

    // Two distinct records: each sequential read must move on to the next one, and Tell() must
    // report the same position the reads consumed.
    const std::filesystem::path records_file = std::filesystem::path(folder) / "records.dat";
    struct Record {
        std::uint64_t value;
        std::uint64_t tag;
    };
    const std::array<Record, 2> records{{
        {0x1111222233334444ULL, 0xA},
        {0x5555666677778888ULL, 0xB},
    }};
    {
        std::ofstream out(records_file, std::ios::binary | std::ios::trunc);
        assert(out.write(reinterpret_cast<const char*>(records.data()), sizeof(records)));
    }

    {
        IOFile input(records_file, FileAccessMode::Read, FileType::BinaryFile);
        assert(input.IsOpen());
        assert(input.IsMappedFile());
        assert(input.Tell() == 0);

        Record first{};
        assert(input.ReadObject(first));
        assert(first.value == records[0].value && first.tag == records[0].tag);
        assert(input.Tell() == static_cast<s64>(sizeof(Record)));

        Record second{};
        assert(input.ReadObject(second));
        assert(second.value == records[1].value && second.tag == records[1].tag);
        assert(input.Tell() == static_cast<s64>(sizeof(records)));

        Record past_end{};
        assert(!input.ReadObject(past_end));
        assert(input.Tell() == static_cast<s64>(sizeof(records)));
    }

    {
        IOFile input(records_file, FileAccessMode::Read, FileType::BinaryFile);
        assert(input.IsOpen());
        assert(input.IsMappedFile());
        assert(input.Tell() == 0);

        std::array<Record, 1> first{};
        assert(input.ReadSpan<Record>(first) == 1);
        assert(first[0].value == records[0].value && first[0].tag == records[0].tag);
        assert(input.Tell() == static_cast<s64>(sizeof(Record)));

        std::array<Record, 1> second{};
        assert(input.ReadSpan<Record>(second) == 1);
        assert(second[0].value == records[1].value && second[0].tag == records[1].tag);
        assert(input.Tell() == static_cast<s64>(sizeof(records)));
    }

    // A span request that runs past the mapping must copy only the complete elements that fit and
    // report that count. 0xF8 leaves 8 bytes; a uint32_t element is 4 bytes.
    {
        IOFile input(file, FileAccessMode::Read, FileType::BinaryFile);
        assert(input.IsOpen());
        assert(input.IsMappedFile());
        assert(input.Seek(0xF8));

        std::array<std::uint32_t, 16> tail{};
        tail.fill(0xA5A5A5A5U);
        assert(input.ReadSpan<std::uint32_t>(tail) == 2);

        std::array<std::uint32_t, 2> expected{};
        std::memcpy(expected.data(), bytes.data() + 0xF8, sizeof(expected));
        assert(tail[0] == expected[0] && tail[1] == expected[1]);
        for (std::size_t i = 2; i < tail.size(); ++i) {
            assert(tail[i] == 0xA5A5A5A5U);
        }
        assert(input.Tell() == 0x100);

        // Exactly at the end: nothing more can be read, and the cursor stays put.
        tail.fill(0xA5A5A5A5U);
        assert(input.ReadSpan<std::uint32_t>(tail) == 0);
        assert(tail[0] == 0xA5A5A5A5U);
        assert(input.Tell() == 0x100);

        // 6 bytes remain at 0xFA: one complete uint32_t, not one and a half.
        assert(input.Seek(0xFA));
        tail.fill(0xA5A5A5A5U);
        assert(input.ReadSpan<std::uint32_t>(tail) == 1);
        assert(input.Tell() == 0xFE);
    }

    // With standard input closed, open() hands out descriptor 0. That is a valid mapping
    // descriptor: the file must still report open, have its real size, and read its contents.
    {
        const int closed = ::close(STDIN_FILENO);
        assert(closed == 0);
        {
            IOFile input(file, FileAccessMode::Read, FileType::BinaryFile);
            assert(input.IsOpen());
            assert(input.IsMappedFile());
            assert(input.GetSize() == bytes.size());
            std::array<unsigned char, 8> head{};
            assert(input.ReadObject(head));
            assert(std::memcmp(head.data(), bytes.data(), head.size()) == 0);
        }
        const int null_fd = ::open("/dev/null", O_RDONLY);
        assert(null_fd == STDIN_FILENO);
    }

    std::filesystem::remove_all(folder);
    std::puts("IOFile: mmap short reads, sequential offsets and descriptor 0 PASS");
    return 0;
}
