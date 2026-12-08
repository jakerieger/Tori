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

#include "UI/Platform.hpp"

#include "Core/Utf8.hpp"

#include "Resource.h"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <cstdlib>

namespace Tori::UI::Platform {
    namespace {
        std::filesystem::path KnownFolder(const KNOWNFOLDERID& Id) {
            PWSTR Folder = nullptr;
            std::filesystem::path Result;
            if (SUCCEEDED(SHGetKnownFolderPath(Id, 0, nullptr, &Folder))) { Result = Folder; }
            CoTaskMemFree(Folder);
            return Result;
        }
    }  // namespace

    void Initialize() {}

    std::vector<std::string> CommandLineArguments(int, char**) {
        // argv is in the ANSI code page; the wide command line keeps every character
        int Count         = 0;
        LPWSTR* Arguments = CommandLineToArgvW(GetCommandLineW(), &Count);
        std::vector<std::string> Result;
        for (int I = 1; I < Count; ++I) {
            Result.push_back(WideToUtf8(Arguments[I]));
        }
        LocalFree(Arguments);
        return Result;
    }

    std::filesystem::path StateFolder() {
        // Resume data names paths on this machine, so it shouldn't roam with the profile
        if (const wchar_t* Override = _wgetenv(L"TORI_STATE_FOLDER"); Override && *Override) { return Override; }
        const std::filesystem::path Local = KnownFolder(FOLDERID_LocalAppData);
        return Local.empty() ? Local : Local / L"Tori";
    }

    std::filesystem::path DownloadsFolder() {
        std::filesystem::path Result = KnownFolder(FOLDERID_Downloads);
        if (Result.empty()) { Result = KnownFolder(FOLDERID_Profile); }
        return Result;
    }

    void ShowErrorBox(const XenUI::Window* Owner, const std::string_view Message) {
        const HWND Parent = Owner ? static_cast<HWND>(Owner->GetNativeHandle()) : nullptr;
        MessageBoxW(Parent, Utf8ToWide(Message).c_str(), L"Tori", MB_OK | MB_ICONERROR);
    }

    void ApplyWindowIcon(XenUI::Window& Target) {
        Target.SetIcon(IDI_TORI);
    }

    const XenUI::SvgIcon& Logo() {
        static const XenUI::SvgIcon Parsed = XenUI::SvgIcon::FromResource(IDR_LOGO);
        return Parsed;
    }

    struct QuitSignals::Impl {};

    QuitSignals::QuitSignals(std::function<void()>) {}

    QuitSignals::~QuitSignals() = default;
}  // namespace Tori::UI::Platform
