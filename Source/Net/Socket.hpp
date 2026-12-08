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

#include "Net/Endpoint.hpp"

#if defined(_WIN32)
    #include <winsock2.h>
    #include <ws2tcpip.h>
#else
    #include <arpa/inet.h>
    #include <netdb.h>
    #include <netinet/in.h>
    #include <netinet/tcp.h>
    #include <poll.h>
    #include <sys/socket.h>
    #include <unistd.h>
#endif

#include <cstddef>
#include <optional>
#include <string>
#include <utility>

namespace Tori {
#if defined(_WIN32)
    using SocketHandle = SOCKET;
    using SockLen      = int;
    using PollFd       = WSAPOLLFD;

    inline constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;
    inline constexpr int kShutdownSend           = SD_SEND;
    /// @brief Flags for every send(): nothing extra is needed on Windows.
    inline constexpr int kSendFlags = 0;
#else
    using SocketHandle = int;
    using SockLen      = socklen_t;
    using PollFd       = pollfd;

    inline constexpr SocketHandle kInvalidSocket = -1;
    inline constexpr int kShutdownSend           = SHUT_WR;
    /// @brief Flags for every send(): a peer that hung up mustn't raise SIGPIPE and end the process.
    inline constexpr int kSendFlags = MSG_NOSIGNAL;
#endif

    /// @brief Initializes the socket library once for the process (Winsock on Windows; elsewhere it ignores
    /// SIGPIPE, which TLS writes could otherwise raise). Safe to call from any thread.
    void EnsureSockets();

    void CloseSocket(SocketHandle Socket);
    void SetNonBlocking(SocketHandle Socket);

    /// @brief The error of the last failed socket call on this thread.
    int LastSocketError();
    /// @brief The error a non-blocking socket call reports when it would have to wait, including a connect
    /// still in progress.
    bool IsWouldBlock(int Error);
    /// @brief The error a UDP socket reports when an ICMP "port unreachable" came back for an earlier send.
    bool IsPortUnreachable(int Error);
    std::string SocketErrorMessage(int Error);

    /// @brief poll() over Count sockets. Returns how many have events, 0 on timeout, or -1 on error.
    int PollSockets(PollFd* Fds, std::size_t Count, int TimeoutMs);

    /// @brief Owns a socket and closes it on destruction.
    class UniqueSocket {
    public:
        UniqueSocket() = default;
        explicit UniqueSocket(const SocketHandle Handle) : _Handle(Handle) {}
        ~UniqueSocket() { Reset(); }

        UniqueSocket(UniqueSocket&& Other) noexcept : _Handle(std::exchange(Other._Handle, kInvalidSocket)) {}
        UniqueSocket& operator=(UniqueSocket&& Other) noexcept {
            if (this != &Other) {
                Reset();
                _Handle = std::exchange(Other._Handle, kInvalidSocket);
            }
            return *this;
        }

        UniqueSocket(const UniqueSocket&)            = delete;
        UniqueSocket& operator=(const UniqueSocket&) = delete;

        [[nodiscard]] SocketHandle Get() const { return _Handle; }
        explicit operator bool() const { return _Handle != kInvalidSocket; }

        void Reset() {
            if (_Handle != kInvalidSocket) {
                CloseSocket(_Handle);
                _Handle = kInvalidSocket;
            }
        }

    private:
        SocketHandle _Handle = kInvalidSocket;
    };

    /// @brief Fills Out and returns the address length to pass to the socket calls.
    SockLen ToSockaddr(const Endpoint& Address, sockaddr_storage& Out);

    /// @brief Returns nullopt for families other than IPv4 and IPv6.
    std::optional<Endpoint> FromSockaddr(const sockaddr* Address);
}  // namespace Tori
