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

#include "Core/FileIO.hpp"

#include "Core/System.hpp"
#include "Core/Utf8.hpp"

#if defined(_WIN32)
    #include <windows.h>
#else
    #include <fcntl.h>
    #include <sys/stat.h>
    #include <unistd.h>

    #include <cerrno>
    #include <cstdio>
#endif

#include <algorithm>
#include <format>
#include <stdexcept>

namespace Tori {
#if defined(_WIN32)
    namespace {
        struct FileHandle {
            HANDLE Native = INVALID_HANDLE_VALUE;
            ~FileHandle() {
                if (Native != INVALID_HANDLE_VALUE) { CloseHandle(Native); }
            }
        };
    }  // namespace

    std::optional<std::string> ReadWholeFile(const std::filesystem::path& File, const std::int64_t MaxSize) {
        FileHandle Handle {CreateFileW(LongPath(File).c_str(),
                                       GENERIC_READ,
                                       FILE_SHARE_READ | FILE_SHARE_DELETE,
                                       nullptr,
                                       OPEN_EXISTING,
                                       FILE_ATTRIBUTE_NORMAL,
                                       nullptr)};
        if (Handle.Native == INVALID_HANDLE_VALUE) { return std::nullopt; }

        LARGE_INTEGER Size {};
        if (!GetFileSizeEx(Handle.Native, &Size) || Size.QuadPart > MaxSize) { return std::nullopt; }

        std::string Data(static_cast<std::size_t>(Size.QuadPart), '\0');
        std::size_t Done = 0;
        while (Done < Data.size()) {
            DWORD Read       = 0;
            const auto Chunk = static_cast<DWORD>(std::min<std::size_t>(Data.size() - Done, 1u << 30));
            if (!ReadFile(Handle.Native, Data.data() + Done, Chunk, &Read, nullptr) || Read == 0) {
                return std::nullopt;
            }
            Done += Read;
        }
        return Data;
    }

    void WriteFileAtomically(const std::filesystem::path& File, const std::string_view Contents) {
        const std::wstring Target    = LongPath(File).native();
        const std::wstring Temporary = Target + L".tmp";
        const auto Fail              = [&](const std::string_view What) {
            throw std::runtime_error(
              std::format("could not {} {}: {}", What, PathToUtf8(File), SystemErrorMessage(LastSystemError())));
        };

        {
            FileHandle Handle {
              CreateFileW(Temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)};
            if (Handle.Native == INVALID_HANDLE_VALUE) { Fail("create"); }

            std::size_t Done = 0;
            while (Done < Contents.size()) {
                DWORD Written    = 0;
                const auto Chunk = static_cast<DWORD>(std::min<std::size_t>(Contents.size() - Done, 1u << 30));
                if (!WriteFile(Handle.Native, Contents.data() + Done, Chunk, &Written, nullptr)) { Fail("write"); }
                Done += Written;
            }
            // Without this the rename can reach the disk before the data does, leaving an empty file after a crash
            if (!FlushFileBuffers(Handle.Native)) { Fail("flush"); }
        }

        if (!MoveFileExW(Temporary.c_str(), Target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            const DWORD Error = GetLastError();
            DeleteFileW(Temporary.c_str());
            SetLastError(Error);
            Fail("replace");
        }
    }
#else
    namespace {
        struct FileHandle {
            int Native = -1;
            ~FileHandle() {
                if (Native >= 0) { close(Native); }
            }
        };
    }  // namespace

    std::optional<std::string> ReadWholeFile(const std::filesystem::path& File, const std::int64_t MaxSize) {
        FileHandle Handle {open(File.c_str(), O_RDONLY | O_CLOEXEC)};
        if (Handle.Native < 0) { return std::nullopt; }

        struct stat Info {};
        if (fstat(Handle.Native, &Info) != 0 || !S_ISREG(Info.st_mode) || Info.st_size > MaxSize) {
            return std::nullopt;
        }

        std::string Data(static_cast<std::size_t>(Info.st_size), '\0');
        std::size_t Done = 0;
        while (Done < Data.size()) {
            const ssize_t Read = read(Handle.Native, Data.data() + Done, Data.size() - Done);
            if (Read < 0 && errno == EINTR) { continue; }
            if (Read <= 0) { return std::nullopt; }
            Done += static_cast<std::size_t>(Read);
        }
        return Data;
    }

    void WriteFileAtomically(const std::filesystem::path& File, const std::string_view Contents) {
        const std::string Temporary = File.native() + ".tmp";
        const auto Fail             = [&](const std::string_view What, const int Error) {
            throw std::runtime_error(
              std::format("could not {} {}: {}", What, PathToUtf8(File), SystemErrorMessage(Error)));
        };

        {
            FileHandle Handle {open(Temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644)};
            if (Handle.Native < 0) { Fail("create", errno); }

            std::size_t Done = 0;
            while (Done < Contents.size()) {
                const ssize_t Written = write(Handle.Native, Contents.data() + Done, Contents.size() - Done);
                if (Written < 0) {
                    if (errno == EINTR) { continue; }
                    const int Error = errno;
                    unlink(Temporary.c_str());
                    Fail("write", Error);
                }
                Done += static_cast<std::size_t>(Written);
            }
            // Without this the rename can reach the disk before the data does, leaving an empty file after a crash
            if (fsync(Handle.Native) != 0) {
                const int Error = errno;
                unlink(Temporary.c_str());
                Fail("flush", Error);
            }
        }

        if (std::rename(Temporary.c_str(), File.c_str()) != 0) {
            const int Error = errno;
            unlink(Temporary.c_str());
            Fail("replace", Error);
        }

        // Makes the rename itself durable. Best effort: some file systems can't sync a folder.
        const std::filesystem::path Parent = File.parent_path().empty() ? "." : File.parent_path();
        if (const FileHandle Folder {open(Parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)}; Folder.Native >= 0) {
            fsync(Folder.Native);
        }
    }
#endif
}  // namespace Tori
