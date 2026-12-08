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

#include "Core/System.hpp"

#if defined(_WIN32)
    #include "Core/Utf8.hpp"

    #include <windows.h>
#else
    #include <cerrno>
    #include <cstring>
#endif

#include <format>

namespace Tori {
#if defined(_WIN32)
    std::string SystemErrorMessage(const int Code) {
        wchar_t* Buffer = nullptr;
        const DWORD Length =
          FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                         nullptr,
                         static_cast<DWORD>(Code),
                         0,
                         reinterpret_cast<LPWSTR>(&Buffer),
                         0,
                         nullptr);

        std::string Message = Length ? WideToUtf8({Buffer, Length}) : std::format("error {}", Code);
        LocalFree(Buffer);

        while (!Message.empty() &&
               (Message.back() == '\r' || Message.back() == '\n' || Message.back() == '.' || Message.back() == ' ')) {
            Message.pop_back();
        }
        return Message;
    }

    int LastSystemError() {
        return static_cast<int>(GetLastError());
    }

    std::filesystem::path LongPath(const std::filesystem::path& Path) {
        if (Path.native().starts_with(L"\\\\?\\")) { return Path; }

        // The \\?\ form disables all normalization, so it must already be absolute with backslashes only
        std::filesystem::path Normal = std::filesystem::absolute(Path).lexically_normal();
        Normal.make_preferred();
        const std::wstring& Native = Normal.native();

        if (Native.starts_with(L"\\\\")) { return L"\\\\?\\UNC\\" + Native.substr(2); }
        return L"\\\\?\\" + Native;
    }
#else
    std::string SystemErrorMessage(const int Code) {
        // strerror_r's GNU variant may return a static string instead of filling the buffer
        char Buffer[256] {};
    #if defined(__GLIBC__) && defined(_GNU_SOURCE)
        const char* Text = strerror_r(Code, Buffer, sizeof(Buffer));
    #else
        const char* Text = strerror_r(Code, Buffer, sizeof(Buffer)) == 0 ? Buffer : nullptr;
    #endif
        if (!Text || !*Text) { return std::format("error {}", Code); }
        return Text;
    }

    int LastSystemError() {
        return errno;
    }

    std::filesystem::path LongPath(const std::filesystem::path& Path) {
        return Path;
    }
#endif
}  // namespace Tori
