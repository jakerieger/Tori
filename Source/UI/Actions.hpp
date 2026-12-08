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

#include "UI/Model.hpp"

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace Tori::UI {
    /// @brief The user's Downloads folder, falling back to their home folder.
    std::filesystem::path DefaultDownloadFolder();

    /// @brief Where a new torrent is offered to go: the last folder used, else Downloads.
    std::filesystem::path SuggestedDestination(const ToriState& State);
    void RememberDestination(ToriState& State, const std::filesystem::path& Folder);

    void ShowError(const ToriState& State, std::string_view Message);

    /// @brief Asks before doing something that can't be undone, in an in-window dialog. OnConfirm runs only if the
    /// user presses ConfirmLabel; Cancel, Escape and clicking outside do nothing.
    void Confirm(ToriState& State,
                 std::string Title,
                 std::string Message,
                 std::string ConfirmLabel,
                 std::function<void()> OnConfirm);

    /// @brief Loads each .torrent file and queues it for the Add dialog, reporting any that can't be read.
    void AddTorrentFiles(ToriState& State, const std::vector<std::filesystem::path>& Files);

    /// @brief File > Open: pick .torrent files, then confirm each in the Add dialog.
    void OpenTorrentFiles(ToriState& State);

    /// @brief Adds magnet links to the suggested folder without asking, reporting any that are invalid or already
    /// added. Used for links that arrive from outside, such as a browser.
    void AddMagnetLinks(ToriState& State, const std::vector<std::string>& Links);

    /// @brief Whether File is named *.torrent, in any case.
    bool IsTorrentFile(const std::filesystem::path& File);

    /// @brief Command-line style arguments in UTF-8: .torrent paths (or file:// URLs to them) and magnet links.
    /// Anything else is ignored.
    void HandleArguments(ToriState& State, const std::vector<std::string>& Arguments);

    void PauseTorrent(ToriState& State, TorrentId Id);
    void ResumeTorrent(ToriState& State, TorrentId Id);
    void RecheckTorrent(ToriState& State, TorrentId Id);
    void RemoveTorrent(ToriState& State, TorrentId Id, bool DeleteFiles);

    /// @brief Shows the torrent's file or folder in the file manager, or its destination if nothing is there yet.
    void OpenTorrentFolder(const ToriState& State, TorrentId Id);
    void CopyMagnetLink(const ToriState& State, TorrentId Id);

    /// @brief Pause, Resume, Recheck, Open folder, Copy magnet link and the Remove items for one torrent; shared
    /// by the Torrent menu and the list's right-click menu. Reads the torrent's state without subscribing.
    [[nodiscard]] std::vector<XenUI::MenuItem> TorrentMenuItems(ToriState* State, TorrentId Id);
}  // namespace Tori::UI
