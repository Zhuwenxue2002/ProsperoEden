// SPDX-License-Identifier: GPL-3.0-or-later
// Host check of the file-read path: a short profiles.dat must fail ReadObject instead of reading
// past the mapping, ReadSpan must return only the complete elements that are actually there,
// sequential reads must advance the mmap cursor, a mapping must still be made when open() returns
// descriptor 0, and RealVfsFile must not allocate its block cache for a mapped file.
#include <array>
#include <atomic>
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <new>
#include <optional>
#include <sys/syscall.h>
#include <unistd.h>
#include <vector>

#include "common/fs/file.h"
#include "core/file_sys/vfs/vfs_real.h"

// Count the bytes requested through C++ allocation while the mapped read runs. The block cache
// would ask for 1 MiB even when the caller reads a few bytes.
static std::atomic<std::size_t> allocated_bytes{};

void* operator new(std::size_t size) {
    if (auto* p = std::malloc(size ? size : 1)) {
        allocated_bytes.fetch_add(size, std::memory_order_relaxed);
        return p;
    }
    throw std::bad_alloc{};
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}
void* operator new[](std::size_t size) {
    return ::operator new(size);
}
void operator delete[](void* p) noexcept {
    ::operator delete(p);
}
void operator delete[](void* p, std::size_t) noexcept {
    ::operator delete(p);
}

// Make the "GetSize() says 8 bytes, pread returns 6" race deterministic. The first pread on the
// armed descriptor returns six bytes; every later one reports end-of-file, as a file truncated
// to six bytes between GetSize() and the read would.
namespace {
int short_pread_fd = -1;
bool short_pread_armed = false;
} // namespace

extern "C" ssize_t pread64(int fd, void* buffer, std::size_t count, off64_t offset) {
    if (fd == short_pread_fd) {
        if (short_pread_armed) {
            short_pread_armed = false;
            const std::size_t short_count = count < 6 ? count : 6;
            return static_cast<ssize_t>(
                ::syscall(SYS_pread64, fd, buffer, short_count, offset));
        }
        return 0;
    }
    return static_cast<ssize_t>(::syscall(SYS_pread64, fd, buffer, count, offset));
}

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

    const std::filesystem::path short_file = std::filesystem::path(folder) / "short.dat";
    const std::array<unsigned char, 8> short_bytes{0x5A, 0xA5, 0x11, 0x22,
                                                   0x33, 0x44, 0x55, 0x66};
    {
        std::ofstream out(short_file, std::ios::binary | std::ios::trunc);
        assert(out.write(reinterpret_cast<const char*>(short_bytes.data()), short_bytes.size()));
    }

    const std::filesystem::path truncated_file = std::filesystem::path(folder) / "truncated.dat";
    const std::filesystem::path rebuilt_file = std::filesystem::path(folder) / "rebuilt.dat";
    const std::filesystem::path seek_file = std::filesystem::path(folder) / "seek.dat";
    for (const auto& path : {truncated_file, rebuilt_file, seek_file}) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        assert(out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    }
    const std::filesystem::path growth_file = std::filesystem::path(folder) / "growth.dat";
    {
        std::ofstream out(growth_file, std::ios::binary | std::ios::trunc);
        assert(out.is_open());
    }
    const std::filesystem::path large_file = std::filesystem::path(folder) / "large.dat";
    constexpr std::size_t large_size = 1 << 20;
    {
        std::vector<char> contents(large_size);
        for (std::size_t i = 0; i < contents.size(); ++i) {
            contents[i] = static_cast<char>(i * 31);
        }
        std::ofstream out(large_file, std::ios::binary | std::ios::trunc);
        assert(out.write(contents.data(), static_cast<std::streamsize>(contents.size())));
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
        std::uint32_t expected_tail{};
        std::memcpy(&expected_tail, bytes.data() + 0xFA, sizeof(expected_tail));
        assert(tail[0] == expected_tail);
        assert(tail[1] == 0xA5A5A5A5U);
        assert(input.Tell() == 0xFE);
    }

    // Another handle can truncate the file between GetSize() and the descriptor read. Asking for
    // two uint32_t then must return one, advance by one element, and leave the second element's
    // sentinel untouched instead of writing the first bytes of the partial element into it.
    {
        IOFile input(short_file, FileAccessMode::Read, FileType::BinaryFile);
        assert(input.IsOpen());
        assert(input.IsMappedFile());
        assert(input.GetSize() == short_bytes.size());

        std::array<std::uint32_t, 2> pair{0xA5A5A5A5U, 0x5A5A5A5AU};
        short_pread_fd = input.mmap_fd;
        short_pread_armed = true;
        assert(input.ReadSpan<std::uint32_t>(pair) == 1);
        short_pread_fd = -1;

        std::uint32_t expected{};
        std::memcpy(&expected, short_bytes.data(), sizeof(expected));
        assert(pair[0] == expected);
        assert(pair[1] == 0x5A5A5A5AU);
        assert(input.Tell() == static_cast<s64>(sizeof(std::uint32_t)));
    }

    // A byte span is all whole elements: it must read straight into the caller's array instead
    // of allocating another buffer as large as the request. The wide span checks that the
    // bounded chunk buffer is stack storage too.
    {
        IOFile input(large_file, FileAccessMode::Read, FileType::BinaryFile);
        assert(input.IsOpen());
        assert(input.IsMappedFile());

        std::vector<char> bytes(large_size);
        auto before = allocated_bytes.load(std::memory_order_relaxed);
        assert(input.ReadSpan<char>(bytes) == large_size);
        assert(allocated_bytes.load(std::memory_order_relaxed) == before);
        assert(bytes.front() == static_cast<char>(0));
        assert(bytes.back() == static_cast<char>((large_size - 1) * 31));

        assert(input.Seek(0));
        std::vector<std::uint32_t> words(large_size / sizeof(std::uint32_t));
        before = allocated_bytes.load(std::memory_order_relaxed);
        assert(input.ReadSpan<std::uint32_t>(words) == words.size());
        assert(allocated_bytes.load(std::memory_order_relaxed) == before);
        assert(input.Tell() == static_cast<s64>(large_size));
    }

    // Reopening the same IOFile on another file starts at the new mapping's beginning.
    {
        IOFile input(file, FileAccessMode::Read, FileType::BinaryFile);
        assert(input.IsMappedFile());
        std::array<unsigned char, 0x10> first{};
        assert(input.ReadObject(first));
        assert(input.Tell() == 0x10);

        input.Open(short_file, FileAccessMode::Read, FileType::BinaryFile);
        assert(input.IsOpen());
        assert(input.IsMappedFile());
        assert(input.GetSize() == short_bytes.size());
        assert(input.Tell() == 0);

        unsigned char first_byte{};
        assert(input.ReadObject(first_byte));
        assert(first_byte == short_bytes[0]);
    }

    // Moving a mapped IOFile transfers the mapping and its cursor. Destroy the source before
    // reading from the moved-to object.
    {
        std::optional<IOFile> moved;
        {
            IOFile source(file, FileAccessMode::Read, FileType::BinaryFile);
            assert(source.IsMappedFile());
            std::array<unsigned char, 0x10> first{};
            assert(source.ReadObject(first));
            assert(std::memcmp(first.data(), bytes.data(), first.size()) == 0);
            assert(source.Tell() == 0x10);

            const int source_fd = source.mmap_fd;
            const auto* source_base = source.mmap_base;
            const auto source_size = source.mmap_size;
            moved.emplace(std::move(source));
            assert(moved->mmap_fd == source_fd);
            assert(moved->mmap_base == source_base);
            assert(moved->mmap_size == source_size);
            assert(!source.IsMappedFile());
            assert(source.mmap_fd == -1);
        }
        assert(moved->IsOpen());
        assert(moved->IsMappedFile());
        assert(moved->Tell() == 0x10);

        std::array<unsigned char, 0x10> second{};
        assert(moved->ReadObject(second));
        assert(std::memcmp(second.data(), bytes.data() + 0x10, second.size()) == 0);
        assert(moved->Tell() == 0x20);
    }

    // Move assignment must release the target's old mapping and take the source's mapping and
    // cursor.
    {
        IOFile target(file, FileAccessMode::Read, FileType::BinaryFile);
        assert(target.IsMappedFile());
        std::array<unsigned char, 0x10> old{};
        assert(target.ReadObject(old));
        const int old_fd = target.mmap_fd;
        assert(old_fd >= 0);

        IOFile source(short_file, FileAccessMode::Read, FileType::BinaryFile);
        assert(source.IsMappedFile());
        std::array<unsigned char, 4> first{};
        assert(source.ReadObject(first));
        assert(source.Tell() == 4);
        const int source_fd = source.mmap_fd;
        const auto* source_base = source.mmap_base;
        const auto source_size = source.mmap_size;
        const auto source_offset = source.Tell();

        target = std::move(source);
        assert(target.IsOpen());
        assert(target.IsMappedFile());
        assert(target.mmap_fd == source_fd);
        assert(target.mmap_base == source_base);
        assert(target.mmap_size == source_size);
        assert(target.Tell() == source_offset);
        assert(!source.IsMappedFile());
        assert(source.mmap_fd == -1);

        errno = 0;
        assert(::fcntl(old_fd, F_GETFD) == -1 && errno == EBADF);

        std::array<unsigned char, 4> rest{};
        assert(target.ReadObject(rest));
        assert(std::memcmp(rest.data(), short_bytes.data() + 4, rest.size()) == 0);
        assert(target.Tell() == 8);
    }

    // A READ/PROT_READ mapping is not writable: both write paths must fail without touching the
    // file or the cursor.
    {
        IOFile input(file, FileAccessMode::Read, FileType::BinaryFile);
        assert(input.IsMappedFile());
        const std::array<unsigned char, 4> attempted{0xDE, 0xAD, 0xBE, 0xEF};
        assert(input.WriteSpan<unsigned char>(attempted) == 0);
        const std::uint64_t object = 0x0123456789ABCDEFULL;
        assert(!input.WriteObject(object));
        assert(input.Tell() == 0);

        std::array<unsigned char, 0x100> after{};
        std::ifstream in(file, std::ios::binary);
        assert(in.read(reinterpret_cast<char*>(after.data()), after.size()));
        assert(after == bytes);
    }

    // A read handle may outlive an in-place rebuild of its path. The old mapping's file is now
    // empty; ReadAt must report zero from pread rather than copy a stale mapped page (SIGBUS).
    {
        IOFile old(truncated_file, FileAccessMode::Read, FileType::BinaryFile);
        assert(old.IsOpen());
        assert(old.IsMappedFile());
        std::array<unsigned char, 0x10> before{};
        assert(old.ReadAt(before.data(), before.size(), 0) == before.size());

        {
            IOFile rebuilt(truncated_file, FileAccessMode::Write, FileType::BinaryFile);
            assert(rebuilt.IsOpen());
        }

        std::array<unsigned char, 0x10> after{};
        assert(old.ReadAt(after.data(), after.size(), 0) == 0);
        assert(old.GetSize() == 0);

        assert(old.Seek(0));
        std::array<unsigned char, 8> span{};
        assert(old.ReadSpan<unsigned char>(span) == 0);
        assert(old.Tell() == 0);

        std::array<unsigned char, 8> object{};
        assert(!old.ReadObject(object));
        assert(old.Tell() == 0);
    }

    // The same through RealVfsFilesystem::CreateFile, which truncates the existing file in place
    // while the old VirtualFile still holds its read-only mapping.
    {
        FileSys::RealVfsFilesystem vfs;
        auto old = vfs.OpenFile(rebuilt_file.string(), FileSys::OpenMode::Read);
        assert(old);
        assert(old->GetSize() == bytes.size());
        std::array<unsigned char, 0x10> before{};
        assert(old->Read(before.data(), before.size(), 0) == before.size());

        auto rebuilt = vfs.CreateFile(rebuilt_file.string(), FileSys::OpenMode::Read);
        assert(rebuilt);
        assert(rebuilt->GetSize() == 0);
        assert(old->GetSize() == 0);

        std::array<unsigned char, 0x10> after{};
        assert(old->Read(after.data(), after.size(), 0) == 0);
    }

    // Seek from End must use the file's current length, not the length at mapping time.
    {
        IOFile old(seek_file, FileAccessMode::Read, FileType::BinaryFile);
        assert(old.IsMappedFile());
        {
            IOFile rebuilt(seek_file, FileAccessMode::Write, FileType::BinaryFile);
            assert(rebuilt.IsOpen());
            assert(rebuilt.WriteSpan<unsigned char>(short_bytes) == short_bytes.size());
        }

        assert(old.GetSize() == short_bytes.size());
        assert(old.Seek(-1, Common::FS::SeekOrigin::End));
        assert(old.Tell() == static_cast<s64>(short_bytes.size()) - 1);

        unsigned char last{};
        assert(old.ReadObject(last));
        assert(last == short_bytes.back());
    }

    // A file that was empty when the old handle opened it can grow. The Linux host fallback must
    // read the descriptor rather than serve the empty block cached by the first read.
    {
        FileSys::RealVfsFilesystem vfs;
        auto old = vfs.OpenFile(growth_file.string(), FileSys::OpenMode::Read);
        assert(old);
        assert(old->GetSize() == 0);
        unsigned char first{};
        assert(old->Read(&first, 1, 0) == 0);

        {
            IOFile writer(growth_file, FileAccessMode::Write, FileType::BinaryFile);
            assert(writer.IsOpen());
            const std::array<unsigned char, 1> written{0x7E};
            assert(writer.WriteSpan<unsigned char>(written) == 1);
            writer.Close();
        }

        assert(old->GetSize() == 1);
        unsigned char after{};
        assert(old->Read(&after, 1, 0) == 1);
        assert(after == 0x7E);
    }

    // A mapped file is read straight into the caller's buffer. The block cache would allocate
    // 1 MiB for this 16-byte read; the mapped path must not allocate anything.
    {
        FileSys::RealVfsFilesystem vfs;
        auto mapped = vfs.OpenFile(file.string(), FileSys::OpenMode::Read);
        assert(mapped);
        assert(mapped->GetSize() == bytes.size());

        std::array<unsigned char, 16> head{};
        const auto allocated_before = allocated_bytes.load(std::memory_order_relaxed);
        assert(mapped->Read(head.data(), head.size(), 0) == head.size());
        assert(allocated_bytes.load(std::memory_order_relaxed) == allocated_before);
        assert(std::memcmp(head.data(), bytes.data(), head.size()) == 0);
    }

    // With standard input closed, open() hands out descriptor 0. That is a valid mapping
    // descriptor: the file must still report open, have its real size, and read its contents.
    {
        errno = 0;
        const int closed = ::close(STDIN_FILENO);
        // A runner may already have closed fd 0; EBADF is the same precondition, anything else is
        // a real failure.
        assert(closed == 0 || (closed == -1 && errno == EBADF));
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
    std::puts("IOFile: mmap short reads, concurrent short pread, bounded spans, sequential offsets, reopen/move/write/rebuild guards, mapped VFS reads and descriptor 0 PASS");
    return 0;
}
