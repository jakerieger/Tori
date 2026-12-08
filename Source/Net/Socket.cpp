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

#include "Net/Socket.hpp"

#include "Core/System.hpp"

#if !defined(_WIN32)
    #include <fcntl.h>

    #include <cerrno>
    #include <csignal>
#endif

#include <cstring>
#include <format>
#include <mutex>
#include <stdexcept>

namespace Tori {
#if defined(_WIN32)
    void EnsureSockets() {
        static std::once_flag Once;
        std::call_once(Once, [] {
            WSADATA Data {};
            if (const int Error = WSAStartup(MAKEWORD(2, 2), &Data); Error != 0) {
                throw std::runtime_error(std::format("WSAStartup failed: {}", Error));
            }
        });
    }

    void CloseSocket(const SocketHandle Socket) {
        closesocket(Socket);
    }

    void SetNonBlocking(const SocketHandle Socket) {
        u_long NonBlocking = 1;
        ioctlsocket(Socket, FIONBIO, &NonBlocking);
    }

    int LastSocketError() {
        return WSAGetLastError();
    }

    bool IsWouldBlock(const int Error) {
        return Error == WSAEWOULDBLOCK;
    }

    bool IsPortUnreachable(const int Error) {
        return Error == WSAECONNRESET;
    }

    int PollSockets(PollFd* Fds, const std::size_t Count, const int TimeoutMs) {
        return WSAPoll(Fds, static_cast<ULONG>(Count), TimeoutMs);
    }
#else
    void EnsureSockets() {
        static std::once_flag Once;
        std::call_once(Once, [] { std::signal(SIGPIPE, SIG_IGN); });
    }

    void CloseSocket(const SocketHandle Socket) {
        close(Socket);
    }

    void SetNonBlocking(const SocketHandle Socket) {
        const int Flags = fcntl(Socket, F_GETFL, 0);
        if (Flags >= 0) { fcntl(Socket, F_SETFL, Flags | O_NONBLOCK); }
    }

    int LastSocketError() {
        return errno;
    }

    bool IsWouldBlock(const int Error) {
        return Error == EAGAIN || Error == EWOULDBLOCK || Error == EINPROGRESS || Error == EINTR;
    }

    bool IsPortUnreachable(const int Error) {
        return Error == ECONNREFUSED;
    }

    int PollSockets(PollFd* Fds, const std::size_t Count, const int TimeoutMs) {
        const int Result = poll(Fds, static_cast<nfds_t>(Count), TimeoutMs);
        // A signal is just an early wakeup; callers already treat 0 as "nothing yet"
        return Result < 0 && errno == EINTR ? 0 : Result;
    }
#endif

    std::string SocketErrorMessage(const int Error) {
        return SystemErrorMessage(Error);
    }

    SockLen ToSockaddr(const Endpoint& Address, sockaddr_storage& Out) {
        Out = {};
        if (Address.IsV6) {
            auto& V6       = reinterpret_cast<sockaddr_in6&>(Out);
            V6.sin6_family = AF_INET6;
            V6.sin6_port   = htons(Address.Port);
            std::memcpy(&V6.sin6_addr, Address.Address.data(), 16);
            return sizeof(sockaddr_in6);
        }
        auto& V4      = reinterpret_cast<sockaddr_in&>(Out);
        V4.sin_family = AF_INET;
        V4.sin_port   = htons(Address.Port);
        std::memcpy(&V4.sin_addr, Address.Address.data(), 4);
        return sizeof(sockaddr_in);
    }

    std::optional<Endpoint> FromSockaddr(const sockaddr* Address) {
        Endpoint Result;
        if (Address->sa_family == AF_INET) {
            const auto* V4 = reinterpret_cast<const sockaddr_in*>(Address);
            std::memcpy(Result.Address.data(), &V4->sin_addr, 4);
            Result.Port = ntohs(V4->sin_port);
            return Result;
        }
        if (Address->sa_family == AF_INET6) {
            const auto* V6 = reinterpret_cast<const sockaddr_in6*>(Address);
            std::memcpy(Result.Address.data(), &V6->sin6_addr, 16);
            Result.Port = ntohs(V6->sin6_port);
            Result.IsV6 = true;
            return Result;
        }
        return std::nullopt;
    }
}  // namespace Tori
