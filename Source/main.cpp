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

#include "Engine/Session.hpp"
#include "UI/Actions.hpp"
#include "UI/CrashLog.hpp"
#include "UI/Dialogs.hpp"
#include "UI/Instance.hpp"
#include "UI/Model.hpp"
#include "UI/Platform.hpp"
#include "UI/Root.hpp"

#include <XenUI/XenUI.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace {
    using namespace XenUI;
    using namespace Tori;
    using namespace Tori::UI;

    Theme ToriTheme() {
        Theme Result;
        Result.Accent  = Color::FromHex(0x45d1d6);
        Result.Success = Color::FromHex(0xabd645);
        return Result;
    }

    /// Keyboard equivalents of the menus. None of them fire while a dialog is open.
    std::vector<Shortcut> MainShortcuts(ToriState& State) {
        const auto UnlessDialog = [&State](void (*Action)(ToriState&)) {
            return [&State, Action] {
                if (!State.ActiveDialog.IsShown()) { Action(State); }
            };
        };
        return {
          {{KeyModifiers::Control + KeyCode::O}, UnlessDialog(OpenTorrentFiles)},
          {{(KeyModifiers::Control | KeyModifiers::Shift) + KeyCode::O},
           UnlessDialog([](ToriState& Target) { ShowOpenLinkDialog(Target); })},
          {{KeyModifiers::Control + KeyCode::N}, UnlessDialog(ShowCreateTorrentDialog)},
          {{KeyModifiers::Control + KeyCode::Q}, [&State] { State.MainWindow->Close(); }},
          {{KeyCombination {KeyCode::Delete}},
           UnlessDialog([](ToriState& Target) { RemoveTorrent(Target, Target.SelectedTorrent.Peek(), false); })},
          {{KeyModifiers::Shift + KeyCode::Delete},
           UnlessDialog([](ToriState& Target) { RemoveTorrent(Target, Target.SelectedTorrent.Peek(), true); })},
        };
    }

    Node BuildTori(ToriState* State) {
        return Provide<Theme> {
          .Value = ToriTheme(),
          .Child = Root {.State = State},
        };
    }
}  // namespace

int main(int Count, char** Values) {
    const std::vector<std::string> Arguments = Platform::CommandLineArguments(Count, Values);
    const std::filesystem::path Folder       = Platform::StateFolder();
    if (!Folder.empty()) { InstallCrashLog(Folder / "crash.log"); }
    Platform::Initialize();

    // A second launch passes its arguments to the copy already running, which also comes to the front
    InstanceChannel Instance;
    if (!Instance.IsFirst()) { return InstanceChannel::SendToFirst(Arguments) ? 0 : 1; }

    try {
        App Tori;
        // Restores the torrents saved last time, and saves them again as it's destroyed after Run returns
        Session Engine({.StateFolder = Folder});

        Window MainWindow({.Title          = "Tori",
                           .ClientSize     = {820.f, 620.0f},
                           .Background     = Theme::Dark().Background,
                           .CustomTitleBar = true});
        Platform::ApplyWindowIcon(MainWindow);
        MainWindow.SetOnClosed([&Tori] { Tori.Quit(); });

        ToriState State {
          .Engine      = &Engine,
          .MainWindow  = &MainWindow,
          .StateFolder = Folder,
        };
        const UiSettings Saved = LoadUiSettings(Folder);
        State.LastDestination  = Saved.LastDestination;
        State.ShowDetails      = Saved.ShowDetails;
        State.DetailsSplit     = Saved.DetailsSplit;

        // The engine's threads never touch signals; the UI pulls snapshots instead
        const Timer Refresh = Timer::Every(0.5, [&] {
            SyncTorrents(State, Engine.Snapshot());
            SyncDetails(State);
        });

        // Logging out or Ctrl+C in a terminal closes the window, so everything is saved as on any other exit
        const Platform::QuitSignals Quit([&State] { App::Post([&State] { State.MainWindow->Close(); }); });

        MainWindow.SetShortcuts(MainShortcuts(State));
        MainWindow.SetContent(BuildTori(&State));
        MainWindow.Show();

        Instance.Listen([&State](std::vector<std::string> Received) {
            App::Post([&State, Received = std::move(Received)] {
                State.MainWindow->Activate();
                HandleArguments(State, Received);
            });
        });
        if (!Arguments.empty()) {
            App::Post([&State, &Arguments] { HandleArguments(State, Arguments); });
        }

        const int Result = Tori.Run();
        Instance.Listen({});
        SaveUiSettings(Folder,
                       {
                         .LastDestination = State.LastDestination,
                         .ShowDetails     = State.ShowDetails.Peek(),
                         .DetailsSplit    = State.DetailsSplit.Peek(),
                       });
        return Result;
    } catch (const std::exception& Ex) {
        Platform::ShowErrorBox(nullptr, Ex.what());
        return 1;
    }
}
