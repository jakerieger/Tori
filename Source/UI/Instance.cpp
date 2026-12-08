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

#include "UI/Instance.hpp"

#if defined(_WIN32)
    #include <windows.h>
#else
    #include <poll.h>
    #include <sys/socket.h>
    #include <sys/un.h>
    #include <unistd.h>

    #include <cerrno>
    #include <cstddef>
    #include <cstring>
    #include <format>
    #include <utility>
#endif

#include <chrono>
#include <thread>

namespace Tori::UI {
#if defined(_WIN32)
    namespace {
        // Per user session; the GUID keeps it from colliding with anything else called "Tori"
        constexpr wchar_t kMutexName[]   = L"Local\\Tori-6F1C2B7E-4D0A-4E57-9C1B-3A8E5D2F9B60";
        constexpr wchar_t kWindowClass[] = L"Tori.InstanceChannel";
        constexpr ULONG_PTR kMessageTag  = 0x546F7269;  // "Tori"
    }  // namespace

    struct InstanceWindow {
        static LRESULT CALLBACK Proc(const HWND Window, const UINT Message, const WPARAM WParam, const LPARAM LParam) {
            if (Message == WM_COPYDATA) {
                auto* Channel    = reinterpret_cast<InstanceChannel*>(GetWindowLongPtrW(Window, GWLP_USERDATA));
                const auto* Copy = reinterpret_cast<const COPYDATASTRUCT*>(LParam);
                if (!Channel || !Channel->_OnArguments || Copy->dwData != kMessageTag) { return FALSE; }

                // UTF-8 arguments separated by NULs
                std::vector<std::string> Arguments;
                const auto* Text         = static_cast<const char*>(Copy->lpData);
                const std::size_t Length = Copy->cbData;
                std::string Current;
                for (std::size_t I = 0; I < Length; ++I) {
                    if (Text[I] != '\0') {
                        Current += Text[I];
                    } else if (!Current.empty()) {
                        Arguments.push_back(std::exchange(Current, {}));
                    }
                }
                if (!Current.empty()) { Arguments.push_back(std::move(Current)); }
                Channel->_OnArguments(std::move(Arguments));
                return TRUE;
            }
            return DefWindowProcW(Window, Message, WParam, LParam);
        }
    };

    InstanceChannel::InstanceChannel() {
        _Mutex   = CreateMutexW(nullptr, FALSE, kMutexName);
        _IsFirst = !(_Mutex && GetLastError() == ERROR_ALREADY_EXISTS);
    }

    InstanceChannel::~InstanceChannel() {
        if (_Window) { DestroyWindow(static_cast<HWND>(_Window)); }
        if (_Mutex) { CloseHandle(_Mutex); }
    }

    bool InstanceChannel::SendToFirst(const std::vector<std::string>& Arguments) {
        std::string Payload;
        for (const std::string& Argument : Arguments) {
            Payload += Argument;
            Payload += '\0';
        }

        // The first copy may still be starting up, before its window exists
        for (int Attempt = 0; Attempt < 50; ++Attempt) {
            if (const HWND Target = FindWindowExW(HWND_MESSAGE, nullptr, kWindowClass, nullptr)) {
                // Let it take the foreground, which Windows otherwise only allows the app the user is using
                DWORD Process = 0;
                GetWindowThreadProcessId(Target, &Process);
                AllowSetForegroundWindow(Process);

                COPYDATASTRUCT Copy {kMessageTag, static_cast<DWORD>(Payload.size()), Payload.data()};
                DWORD_PTR Result = 0;
                return SendMessageTimeoutW(Target,
                                           WM_COPYDATA,
                                           0,
                                           reinterpret_cast<LPARAM>(&Copy),
                                           SMTO_ABORTIFHUNG,
                                           5000,
                                           &Result) != 0 &&
                       Result == TRUE;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        return false;
    }

    void InstanceChannel::Listen(std::function<void(std::vector<std::string>)> OnArguments) {
        _OnArguments = std::move(OnArguments);
        if (_Window) { return; }

        const HINSTANCE Module = GetModuleHandleW(nullptr);
        WNDCLASSEXW Class {};
        Class.cbSize        = sizeof(Class);
        Class.lpfnWndProc   = InstanceWindow::Proc;
        Class.hInstance     = Module;
        Class.lpszClassName = kWindowClass;
        RegisterClassExW(&Class);

        // Message-only: never shown, but findable by class name
        const HWND Window =
          CreateWindowExW(0, kWindowClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, Module, nullptr);
        if (!Window) { return; }
        SetWindowLongPtrW(Window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        _Window = Window;
    }
#else
    namespace {
        constexpr std::size_t kMaxPayload = 1024 * 1024;
        constexpr char kAcknowledge       = 1;

        /// In the abstract namespace: no file to clean up after a crash, and it vanishes with the process. Per
        /// user, since every user's copies share the machine's namespace.
        sockaddr_un ChannelAddress(socklen_t& Length) {
            sockaddr_un Address {};
            Address.sun_family = AF_UNIX;
            const std::string Name = std::format("io.github.jakerieger.Tori.{}", getuid());
            std::memcpy(Address.sun_path + 1, Name.data(), Name.size());  // sun_path[0] stays 0: abstract
            Length = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + Name.size());
            return Address;
        }

        bool WaitFor(const int Socket, const short Events, const int TimeoutMs) {
            pollfd Poll {Socket, Events, 0};
            return poll(&Poll, 1, TimeoutMs) > 0;
        }
    }  // namespace

    InstanceChannel::InstanceChannel() {
        _Socket = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (_Socket < 0) { return; }  // Can't tell; run as the first copy

        socklen_t Length          = 0;
        const sockaddr_un Address = ChannelAddress(Length);
        if (bind(_Socket, reinterpret_cast<const sockaddr*>(&Address), Length) != 0 || listen(_Socket, 8) != 0) {
            _IsFirst = errno != EADDRINUSE;
            close(_Socket);
            _Socket = -1;
        }
    }

    InstanceChannel::~InstanceChannel() {
        _Thread = {};  // Stops and joins before the socket closes
        if (_Socket >= 0) { close(_Socket); }
    }

    bool InstanceChannel::SendToFirst(const std::vector<std::string>& Arguments) {
        std::string Payload;
        for (const std::string& Argument : Arguments) {
            Payload += Argument;
            Payload += '\0';
        }

        // The first copy may still be starting up, before it accepts connections
        for (int Attempt = 0; Attempt < 50; ++Attempt) {
            const int Socket = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
            if (Socket < 0) { return false; }
            socklen_t Length          = 0;
            const sockaddr_un Address = ChannelAddress(Length);
            if (connect(Socket, reinterpret_cast<const sockaddr*>(&Address), Length) != 0) {
                close(Socket);
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                continue;
            }

            bool Sent = true;
            for (std::size_t Done = 0; Sent && Done < Payload.size();) {
                const ssize_t Written = send(Socket, Payload.data() + Done, Payload.size() - Done, MSG_NOSIGNAL);
                if (Written < 0 && errno == EINTR) { continue; }
                Sent = Written > 0;
                if (Sent) { Done += static_cast<std::size_t>(Written); }
            }
            // The end of the payload, then wait for the first copy to say it took the arguments
            shutdown(Socket, SHUT_WR);
            char Reply = 0;
            Sent       = Sent && WaitFor(Socket, POLLIN, 5000) && recv(Socket, &Reply, 1, 0) == 1 && Reply == kAcknowledge;
            close(Socket);
            return Sent;
        }
        return false;
    }

    void InstanceChannel::Listen(std::function<void(std::vector<std::string>)> OnArguments) {
        {
            std::scoped_lock Lock(_Mutex);
            _OnArguments = std::move(OnArguments);
        }
        if (_Socket < 0 || _Thread.joinable()) { return; }
        _Thread = std::jthread([this](const std::stop_token& Stop) { Serve(Stop); });
    }

    void InstanceChannel::Serve(const std::stop_token& Stop) {
        while (!Stop.stop_requested()) {
            if (!WaitFor(_Socket, POLLIN, 200)) { continue; }
            const int Client = accept4(_Socket, nullptr, nullptr, SOCK_CLOEXEC);
            if (Client < 0) { continue; }

            // A later copy sends everything at once, then shuts down its side; give up on one that stalls
            std::string Payload;
            char Buffer[4096];
            bool Complete = false;
            while (Payload.size() <= kMaxPayload && WaitFor(Client, POLLIN, 2000)) {
                const ssize_t Read = recv(Client, Buffer, sizeof(Buffer), 0);
                if (Read < 0 && errno == EINTR) { continue; }
                if (Read <= 0) {
                    Complete = Read == 0;
                    break;
                }
                Payload.append(Buffer, static_cast<std::size_t>(Read));
            }

            if (Complete) {
                std::vector<std::string> Arguments;
                std::string Current;
                for (const char Character : Payload) {
                    if (Character != '\0') {
                        Current += Character;
                    } else if (!Current.empty()) {
                        Arguments.push_back(std::exchange(Current, {}));
                    }
                }
                if (!Current.empty()) { Arguments.push_back(std::move(Current)); }

                std::function<void(std::vector<std::string>)> Handler;
                {
                    std::scoped_lock Lock(_Mutex);
                    Handler = _OnArguments;
                }
                if (Handler) {
                    Handler(std::move(Arguments));
                    send(Client, &kAcknowledge, 1, MSG_NOSIGNAL);
                }
            }
            close(Client);
        }
    }
#endif
}  // namespace Tori::UI
