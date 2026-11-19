// SPDX-License-Identifier: GPL-3.0-or-later
// Host check of the file-read path: a short profiles.dat must fail ReadObject instead of reading
// past the mapping, and ReadAt must report only the bytes that are actually there.
#include <array>
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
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
        std::array<unsigned char, 0x650> record{};
        // This is the condition profile_manager.cpp uses to enter its "smaller than expected"
        // recovery path. Without the bound check the mmap copy walks past the short mapping.
        assert(!input.ReadObject(record));
    }

    {
        IOFile input(file, FileAccessMode::Read, FileType::BinaryFile);
        assert(input.IsOpen());
        std::array<unsigned char, 16> tail{};
        assert(input.ReadAt(tail.data(), tail.size(), 0xF8) == 8);
        assert(input.ReadAt(tail.data(), tail.size(), 0x100) == 0);
    }

    std::filesystem::remove_all(folder);
    std::puts("IOFile: short profiles.dat fails ReadObject and ReadAt returns the bytes at EOF PASS");
    return 0;
}
