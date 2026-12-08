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

#pragma once

#include <XenUI/XenUI.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

/// What the app needs from the desktop it runs on, implemented once for Windows (PlatformWin32.cpp) and once for
/// Linux (PlatformLinux.cpp).
namespace Tori::UI::Platform {
    /// @brief Process-wide setup, before the App is created: the app's identity for the desktop.
    void Initialize();

    /// @brief The arguments after the program name, in UTF-8: .torrent paths and magnet links, e.g. from
    /// double-clicking a .torrent or a browser opening a magnet: link once Tori is registered for them.
    std::vector<std::string> CommandLineArguments(int Count, char** Arguments);

    /// @brief Where Tori keeps its torrents, resume data and settings: %LOCALAPPDATA%\Tori on Windows,
    /// $XDG_STATE_HOME/tori (~/.local/state/tori) on Linux. TORI_STATE_FOLDER overrides it, so a test copy
    /// doesn't touch the real torrents.
    std::filesystem::path StateFolder();

    /// @brief The user's Downloads folder, falling back to their home folder.
    std::filesystem::path DownloadsFolder();

    /// @brief A blocking error message box, for errors that come before or outside the UI's own dialogs.
    void ShowErrorBox(const XenUI::Window* Owner, std::string_view Message);

    /// @brief The window icon, where the window options can't name it (Linux has no icon resources).
    void ApplyWindowIcon(XenUI::Window& Target);

    /// @brief Tori's logo, for the title bar.
    const XenUI::SvgIcon& Logo();

    /// @brief While it exists, calls OnQuit (from another thread) when the system asks the process to end: on
    /// Linux SIGTERM (as at logout), SIGINT (Ctrl+C) or SIGHUP. A second such signal ends the process at once.
    /// Windows asks through the window instead, so there it does nothing.
    class QuitSignals {
    public:
        explicit QuitSignals(std::function<void()> OnQuit);
        ~QuitSignals();

        QuitSignals(const QuitSignals&)            = delete;
        QuitSignals& operator=(const QuitSignals&) = delete;

    private:
        struct Impl;
        std::unique_ptr<Impl> _Impl;
    };
}  // namespace Tori::UI::Platform
