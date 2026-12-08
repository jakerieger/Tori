// Copyright 2026 Jake Rieger
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "Storage/FileStorage.hpp"

#include "Core/System.hpp"
#include "Core/Utf8.hpp"

#if defined(_WIN32)
    #include <windows.h>
    #include <winioctl.h>
#else
    #include <fcntl.h>
    #include <sys/stat.h>
    #include <unistd.h>

    #include <cerrno>
#endif

#include <algorithm>
#include <format>
#include <limits>

namespace Tori {
    namespace {
#if defined(_WIN32)
        using OsFile                      = HANDLE;
        constexpr std::size_t kMaxIoChunk = 1u << 30;  // Keeps each ReadFile/WriteFile call within a DWORD

        OVERLAPPED OffsetOverlapped(const std::int64_t Offset) {
            OVERLAPPED Overlapped {};
            Overlapped.Offset     = static_cast<DWORD>(static_cast<std::uint64_t>(Offset) & 0xFFFFFFFFu);
            Overlapped.OffsetHigh = static_cast<DWORD>(static_cast<std::uint64_t>(Offset) >> 32);
            return Overlapped;
        }

        /// Bytes read, 0 at the end of the file, or -1 with the error in Error.
        std::int64_t ReadAt(const OsFile Target, const std::span<std::uint8_t> Out, const std::int64_t Offset, int& Error) {
            const auto Chunk      = static_cast<DWORD>(std::min(Out.size(), kMaxIoChunk));
            OVERLAPPED Overlapped = OffsetOverlapped(Offset);
            DWORD Transferred     = 0;
            if (!ReadFile(Target, Out.data(), Chunk, &Transferred, &Overlapped)) {
                const DWORD Code = GetLastError();
                if (Code == ERROR_HANDLE_EOF) { return 0; }
                Error = static_cast<int>(Code);
                return -1;
            }
            return Transferred;
        }

        /// Bytes written, or -1 with the error in Error.
        std::int64_t
        WriteAt(const OsFile Target, const std::span<const std::uint8_t> In, const std::int64_t Offset, int& Error) {
            const auto Chunk      = static_cast<DWORD>(std::min(In.size(), kMaxIoChunk));
            OVERLAPPED Overlapped = OffsetOverlapped(Offset);
            DWORD Transferred     = 0;
            if (!WriteFile(Target, In.data(), Chunk, &Transferred, &Overlapped)) {
                Error = static_cast<int>(GetLastError());
                return -1;
            }
            return Transferred;
        }

        /// Opens for reading and writing, creating the file if needed. Created says whether it was new.
        OsFile OpenWritable(const std::filesystem::path& Path, bool& Created, int& Error) {
            const OsFile Result = CreateFileW(LongPath(Path).c_str(),
                                            GENERIC_READ | GENERIC_WRITE,
                                            FILE_SHARE_READ | FILE_SHARE_DELETE,
                                            nullptr,
                                            OPEN_ALWAYS,
                                            FILE_ATTRIBUTE_NORMAL,
                                            nullptr);
            const DWORD Code = GetLastError();
            if (Result == INVALID_HANDLE_VALUE) {
                Error = static_cast<int>(Code);
                return nullptr;
            }
            Created = Code != ERROR_ALREADY_EXISTS;
            return Result;
        }

        /// Returns null with Missing set when the file doesn't exist.
        OsFile OpenReadable(const std::filesystem::path& Path, bool& Missing, int& Error) {
            const OsFile Result = CreateFileW(LongPath(Path).c_str(),
                                            GENERIC_READ,
                                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                            nullptr,
                                            OPEN_EXISTING,
                                            FILE_ATTRIBUTE_NORMAL,
                                            nullptr);
            if (Result == INVALID_HANDLE_VALUE) {
                const DWORD Code = GetLastError();
                Missing          = Code == ERROR_FILE_NOT_FOUND || Code == ERROR_PATH_NOT_FOUND;
                Error            = static_cast<int>(Code);
                return nullptr;
            }
            return Result;
        }

        /// Sparse so preallocating a large torrent doesn't write zeros to disk. Best effort: FAT32 can't do it.
        void MakeSparse(const OsFile Target) {
            DWORD Unused = 0;
            DeviceIoControl(Target, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &Unused, nullptr);
        }

        /// Sets the file's size to Length unless it already is.
        bool Resize(const OsFile Target, const std::int64_t Length, int& Error) {
            LARGE_INTEGER Size {};
            if (GetFileSizeEx(Target, &Size) && Size.QuadPart == Length) { return true; }
            FILE_END_OF_FILE_INFO EndOfFile {};
            EndOfFile.EndOfFile.QuadPart = Length;
            if (!SetFileInformationByHandle(Target, FileEndOfFileInfo, &EndOfFile, sizeof(EndOfFile))) {
                Error = static_cast<int>(GetLastError());
                return false;
            }
            return true;
        }

        void CloseFile(const OsFile Target) {
            CloseHandle(Target);
        }
#else
        using OsFile = int;

        std::int64_t ReadAt(const OsFile Target, const std::span<std::uint8_t> Out, const std::int64_t Offset, int& Error) {
            while (true) {
                const ssize_t Read = pread(Target, Out.data(), Out.size(), static_cast<off_t>(Offset));
                if (Read >= 0) { return Read; }
                if (errno != EINTR) {
                    Error = errno;
                    return -1;
                }
            }
        }

        std::int64_t
        WriteAt(const OsFile Target, const std::span<const std::uint8_t> In, const std::int64_t Offset, int& Error) {
            while (true) {
                const ssize_t Written = pwrite(Target, In.data(), In.size(), static_cast<off_t>(Offset));
                if (Written >= 0) { return Written; }
                if (errno != EINTR) {
                    Error = errno;
                    return -1;
                }
            }
        }

        OsFile OpenWritable(const std::filesystem::path& Path, bool& Created, int& Error) {
            // Try without O_CREAT first, to tell whether the file was already there
            OsFile Result = open(Path.c_str(), O_RDWR | O_CLOEXEC);
            Created     = false;
            if (Result < 0 && errno == ENOENT) {
                Result  = open(Path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
                Created = Result >= 0;
            }
            if (Result < 0) { Error = errno; }
            return Result;
        }

        OsFile OpenReadable(const std::filesystem::path& Path, bool& Missing, int& Error) {
            const OsFile Result = open(Path.c_str(), O_RDONLY | O_CLOEXEC);
            if (Result < 0) {
                Missing = errno == ENOENT || errno == ENOTDIR;
                Error   = errno;
            }
            return Result;
        }

        /// Files grown with ftruncate are already sparse on every common Linux file system.
        void MakeSparse(OsFile) {}

        bool Resize(const OsFile Target, const std::int64_t Length, int& Error) {
            struct stat Info {};
            if (fstat(Target, &Info) == 0 && Info.st_size == Length) { return true; }
            if (ftruncate(Target, static_cast<off_t>(Length)) != 0) {
                Error = errno;
                return false;
            }
            return true;
        }

        void CloseFile(const OsFile Target) {
            close(Target);
        }
#endif
    }  // namespace

    std::vector<FileSlice>
    MapByteRange(const std::span<const TorrentFile> Files, std::int64_t Offset, const std::int64_t Length) {
        std::vector<FileSlice> Slices;
        if (Length <= 0 || Files.empty()) { return Slices; }

        // Last file starting at or before Offset. Any zero-length files sharing that offset come after the file
        // that actually holds the byte, so the loop below skips past them.
        const auto First  = std::ranges::upper_bound(Files, Offset, {}, &TorrentFile::Offset);
        std::size_t Index = First == Files.begin() ? 0 : static_cast<std::size_t>(First - Files.begin() - 1);

        const std::int64_t End = Offset + Length;
        for (; Index < Files.size() && Offset < End; ++Index) {
            const TorrentFile& File    = Files[Index];
            const std::int64_t FileEnd = File.Offset + File.Length;
            if (FileEnd <= Offset) { continue; }

            const std::int64_t SliceLength = std::min(End, FileEnd) - Offset;
            Slices.push_back({
              .FileIndex  = static_cast<int>(Index),
              .FileOffset = Offset - File.Offset,
              .Length     = SliceLength,
            });
            Offset += SliceLength;
        }
        return Slices;
    }

    FileStorage::FileStorage(std::filesystem::path Destination, std::vector<TorrentFile> Files)
        : _Destination(std::move(Destination)), _Files(std::move(Files)), _Handles(_Files.size()) {
        for (const TorrentFile& File : _Files) {
            _TotalSize += File.Length;
        }
    }

    FileStorage::~FileStorage() {
        CloseAll();
    }

    std::filesystem::path FileStorage::FilePath(const int Index) const {
        return _Destination / _Files[static_cast<std::size_t>(Index)].Path;
    }

    bool FileStorage::Read(const std::int64_t Offset, const std::span<std::uint8_t> Buffer) {
        CheckRange(Offset, Buffer.size());

        std::size_t Done = 0;
        for (const FileSlice& Slice : MapByteRange(_Files, Offset, static_cast<std::int64_t>(Buffer.size()))) {
            std::span<std::uint8_t> Out = Buffer.subspan(Done, static_cast<std::size_t>(Slice.Length));
            Done += Out.size();

            if (_Files[static_cast<std::size_t>(Slice.FileIndex)].IsPadding) {
                std::ranges::fill(Out, std::uint8_t {0});
                continue;
            }

            const NativeFile Target = Acquire(Slice.FileIndex, false);
            if (Target == kClosedFile) { return false; }

            std::int64_t Position = Slice.FileOffset;
            while (!Out.empty()) {
                int Error              = 0;
                const std::int64_t Got = ReadAt(Target, Out, Position, Error);
                if (Got < 0) {
                    throw StorageError(std::format("could not read {}: {}",
                                                   PathToUtf8(FilePath(Slice.FileIndex)),
                                                   SystemErrorMessage(Error)));
                }
                if (Got == 0) { return false; }  // file is shorter than the torrent says
                Out = Out.subspan(static_cast<std::size_t>(Got));
                Position += Got;
            }
        }
        return true;
    }

    void FileStorage::Write(const std::int64_t Offset, const std::span<const std::uint8_t> Data) {
        CheckRange(Offset, Data.size());

        std::size_t Done = 0;
        for (const FileSlice& Slice : MapByteRange(_Files, Offset, static_cast<std::int64_t>(Data.size()))) {
            std::span<const std::uint8_t> In = Data.subspan(Done, static_cast<std::size_t>(Slice.Length));
            Done += In.size();

            if (_Files[static_cast<std::size_t>(Slice.FileIndex)].IsPadding) { continue; }

            const NativeFile Target = Acquire(Slice.FileIndex, true);
            std::int64_t Position   = Slice.FileOffset;
            while (!In.empty()) {
                int Error              = 0;
                const std::int64_t Put = WriteAt(Target, In, Position, Error);
                if (Put <= 0) {
                    throw StorageError(std::format("could not write {}: {}",
                                                   PathToUtf8(FilePath(Slice.FileIndex)),
                                                   SystemErrorMessage(Error)));
                }
                In = In.subspan(static_cast<std::size_t>(Put));
                Position += Put;
            }
        }
    }

    void FileStorage::CloseAll() {
        for (std::size_t I = 0; I < _Handles.size(); ++I) {
            Close(static_cast<int>(I));
        }
    }

    FileStorage::NativeFile FileStorage::Acquire(const int Index, const bool ForWrite) {
        Handle& Entry = _Handles[static_cast<std::size_t>(Index)];
        Entry.LastUse = ++_UseClock;
        if (Entry.Native != kClosedFile && (Entry.Writable || !ForWrite)) { return Entry.Native; }

        Close(Index);
        if (_OpenCount >= kMaxOpenFiles) { EvictLeastRecentlyUsed(); }

        const std::filesystem::path Path = FilePath(Index);
        NativeFile Opened                = kClosedFile;
        int Error                        = 0;

        if (ForWrite) {
            std::error_code Ec;
            std::filesystem::create_directories(LongPath(Path.parent_path()), Ec);
            if (Ec) {
                throw StorageError(
                  std::format("could not create folder for {}: {}", PathToUtf8(Path), SystemErrorMessage(Ec.value())));
            }

            bool Created = false;
            Opened       = OpenWritable(Path, Created, Error);
            if (Opened == kClosedFile) {
                throw StorageError(std::format("could not open {}: {}", PathToUtf8(Path), SystemErrorMessage(Error)));
            }
            if (Created) { MakeSparse(Opened); }

            // A file already at this path is the torrent's file; size it to match, which truncates any excess
            if (!Resize(Opened, _Files[static_cast<std::size_t>(Index)].Length, Error)) {
                CloseFile(Opened);
                throw StorageError(
                  std::format("could not allocate {}: {}", PathToUtf8(Path), SystemErrorMessage(Error)));
            }
        } else {
            bool Missing = false;
            Opened       = OpenReadable(Path, Missing, Error);
            if (Opened == kClosedFile) {
                if (Missing) { return kClosedFile; }
                throw StorageError(std::format("could not open {}: {}", PathToUtf8(Path), SystemErrorMessage(Error)));
            }
        }

        Entry.Native   = Opened;
        Entry.Writable = ForWrite;
        ++_OpenCount;
        return Opened;
    }

    void FileStorage::Close(const int Index) {
        Handle& Entry = _Handles[static_cast<std::size_t>(Index)];
        if (Entry.Native == kClosedFile) { return; }
        CloseFile(Entry.Native);
        Entry.Native   = kClosedFile;
        Entry.Writable = false;
        --_OpenCount;
    }

    void FileStorage::EvictLeastRecentlyUsed() {
        int Oldest              = -1;
        std::uint64_t OldestUse = std::numeric_limits<std::uint64_t>::max();
        for (std::size_t I = 0; I < _Handles.size(); ++I) {
            if (_Handles[I].Native != kClosedFile && _Handles[I].LastUse < OldestUse) {
                Oldest    = static_cast<int>(I);
                OldestUse = _Handles[I].LastUse;
            }
        }
        if (Oldest >= 0) { Close(Oldest); }
    }

    void FileStorage::CheckRange(const std::int64_t Offset, const std::size_t Length) const {
        if (Offset < 0 || Offset > _TotalSize || static_cast<std::int64_t>(Length) > _TotalSize - Offset) {
            throw StorageError(
              std::format("range [{}, +{}) is outside the torrent's {} bytes", Offset, Length, _TotalSize));
        }
    }
}  // namespace Tori
