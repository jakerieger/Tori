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

// HTTP/1.1 GET over plain sockets, with OpenSSL for https. Small on purpose: one request per connection
// ("Connection: close"), no proxies, no compression; enough for trackers and the GitHub releases API.

#include "Net/Http.hpp"

#include "Net/Socket.hpp"

#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <format>
#include <memory>
#include <optional>
#include <string_view>

namespace Tori::Http {
    namespace {
        using Clock = std::chrono::steady_clock;

        constexpr int kMaxRedirects      = 5;
        constexpr int kPollSliceMs       = 100;  // How often a blocked wait looks at the stop token
        constexpr std::size_t kMaxHeader = 64 * 1024;

        bool EqualsIgnoringCase(const std::string_view A, const std::string_view B) {
            return std::ranges::equal(A, B, [](const char X, const char Y) {
                const auto Lower = [](const char C) { return C >= 'A' && C <= 'Z' ? static_cast<char>(C - 'A' + 'a') : C; };
                return Lower(X) == Lower(Y);
            });
        }

        bool StartsWithIgnoringCase(const std::string_view Text, const std::string_view Prefix) {
            return Text.size() >= Prefix.size() && EqualsIgnoringCase(Text.substr(0, Prefix.size()), Prefix);
        }

        std::string_view Trim(std::string_view Text) {
            while (!Text.empty() && (Text.front() == ' ' || Text.front() == '\t')) { Text.remove_prefix(1); }
            while (!Text.empty() && (Text.back() == ' ' || Text.back() == '\t' || Text.back() == '\r')) {
                Text.remove_suffix(1);
            }
            return Text;
        }

        // ---- URLs -----------------------------------------------------------------------------------------------

        struct Url {
            bool Secure = false;
            std::string Host;  // Without brackets for IPv6
            std::uint16_t Port = 0;
            std::string Target;  // Path and query, starting with '/'

            [[nodiscard]] std::uint16_t DefaultPort() const { return Secure ? 443 : 80; }

            [[nodiscard]] std::string Authority() const {
                std::string Out = Host.find(':') != std::string::npos ? "[" + Host + "]" : Host;
                if (Port != DefaultPort()) { Out += std::format(":{}", Port); }
                return Out;
            }
        };

        std::optional<Url> ParseUrl(std::string_view Text) {
            Url Result;
            if (StartsWithIgnoringCase(Text, "https://")) {
                Result.Secure = true;
                Text.remove_prefix(8);
            } else if (StartsWithIgnoringCase(Text, "http://")) {
                Text.remove_prefix(7);
            } else {
                return std::nullopt;
            }

            if (const std::size_t Hash = Text.find('#'); Hash != std::string_view::npos) { Text = Text.substr(0, Hash); }
            const std::size_t AuthorityEnd = std::min(Text.find('/'), Text.find('?'));
            std::string_view Authority     = Text.substr(0, AuthorityEnd);
            const std::string_view Rest    = AuthorityEnd == std::string_view::npos ? "" : Text.substr(AuthorityEnd);
            if (const std::size_t At = Authority.rfind('@'); At != std::string_view::npos) {
                Authority.remove_prefix(At + 1);  // Credentials in the URL aren't supported; drop them
            }

            std::string_view PortText;
            if (Authority.starts_with('[')) {
                const std::size_t Close = Authority.find(']');
                if (Close == std::string_view::npos) { return std::nullopt; }
                Result.Host = std::string(Authority.substr(1, Close - 1));
                const std::string_view After = Authority.substr(Close + 1);
                if (!After.empty()) {
                    if (!After.starts_with(':')) { return std::nullopt; }
                    PortText = After.substr(1);
                }
            } else if (const std::size_t Colon = Authority.rfind(':'); Colon != std::string_view::npos) {
                Result.Host = std::string(Authority.substr(0, Colon));
                PortText    = Authority.substr(Colon + 1);
            } else {
                Result.Host = std::string(Authority);
            }
            if (Result.Host.empty()) { return std::nullopt; }

            Result.Port = Result.DefaultPort();
            if (!PortText.empty()) {
                unsigned Port        = 0;
                const auto [Ptr, Ec] = std::from_chars(PortText.data(), PortText.data() + PortText.size(), Port);
                if (Ec != std::errc {} || Ptr != PortText.data() + PortText.size() || Port == 0 || Port > 65535) {
                    return std::nullopt;
                }
                Result.Port = static_cast<std::uint16_t>(Port);
            }

            Result.Target = Rest.starts_with('?') ? "/" + std::string(Rest) : std::string(Rest);
            if (Result.Target.empty()) { Result.Target = "/"; }
            return Result;
        }

        /// The URL a Location header points to, relative to the request it answered.
        std::optional<Url> ResolveRedirect(const Url& From, const std::string_view Location) {
            if (StartsWithIgnoringCase(Location, "http://") || StartsWithIgnoringCase(Location, "https://")) {
                return ParseUrl(Location);
            }
            const std::string Scheme = From.Secure ? "https:" : "http:";
            if (Location.starts_with("//")) { return ParseUrl(Scheme + std::string(Location)); }

            std::string Target;
            if (Location.starts_with('/')) {
                Target = std::string(Location);
            } else {
                const std::string_view Path = std::string_view(From.Target).substr(0, From.Target.find('?'));
                Target = std::string(Path.substr(0, Path.rfind('/') + 1)) + std::string(Location);
            }
            Url Result    = From;
            Result.Target = Target;
            return Result;
        }

        // ---- Connections ----------------------------------------------------------------------------------------

        struct SslContextDeleter {
            void operator()(SSL_CTX* Context) const { SSL_CTX_free(Context); }
        };

        /// One for the process, created on first use; SSL_CTX is safe to share between threads once set up.
        SSL_CTX* TlsContext() {
            static const std::unique_ptr<SSL_CTX, SslContextDeleter> Context = [] {
                std::unique_ptr<SSL_CTX, SslContextDeleter> Created(SSL_CTX_new(TLS_client_method()));
                if (!Created) { return Created; }
                SSL_CTX_set_min_proto_version(Created.get(), TLS1_2_VERSION);
                SSL_CTX_set_default_verify_paths(Created.get());
                SSL_CTX_set_verify(Created.get(), SSL_VERIFY_PEER, nullptr);
#if defined(SSL_OP_IGNORE_UNEXPECTED_EOF)
                // Plenty of servers close without a TLS close_notify; the framing already says when the body ends
                SSL_CTX_set_options(Created.get(), SSL_OP_IGNORE_UNEXPECTED_EOF);
#endif
                return Created;
            }();
            return Context.get();
        }

        bool IsIpLiteral(const std::string& Host) {
            in6_addr Buffer {};
            return inet_pton(AF_INET, Host.c_str(), &Buffer) == 1 || inet_pton(AF_INET6, Host.c_str(), &Buffer) == 1;
        }

        class Connection {
        public:
            Connection(const std::stop_token& Stop, const std::chrono::milliseconds Timeout)
                : _Stop(Stop), _Timeout(Timeout) {}

            ~Connection() {
                if (_Ssl) { SSL_free(_Ssl); }
            }

            Connection(const Connection&)            = delete;
            Connection& operator=(const Connection&) = delete;

            void Open(const Url& Target) {
                addrinfo Hints {};
                Hints.ai_family   = AF_UNSPEC;
                Hints.ai_socktype = SOCK_STREAM;
                Hints.ai_protocol = IPPROTO_TCP;
                addrinfo* Results = nullptr;
                // getaddrinfo can't be interrupted, so a stop request waits for the resolver's own timeout
                if (getaddrinfo(Target.Host.c_str(), std::to_string(Target.Port).c_str(), &Hints, &Results) != 0) {
                    CheckStop();
                    throw HttpError("could not resolve host");
                }
                const std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> Guard(Results, freeaddrinfo);

                for (const addrinfo* Info = Results; Info && !_Socket; Info = Info->ai_next) {
                    CheckStop();
                    UniqueSocket Socket(socket(Info->ai_family, SOCK_STREAM | SOCK_CLOEXEC, IPPROTO_TCP));
                    if (!Socket) { continue; }
                    SetNonBlocking(Socket.Get());
                    if (connect(Socket.Get(), Info->ai_addr, Info->ai_addrlen) != 0) {
                        if (errno != EINPROGRESS) { continue; }
                        if (!Wait(Socket.Get(), POLLOUT, Clock::now() + _Timeout, false)) { continue; }
                        int Error        = 0;
                        socklen_t Length = sizeof(Error);
                        getsockopt(Socket.Get(), SOL_SOCKET, SO_ERROR, &Error, &Length);
                        if (Error != 0) { continue; }
                    }
                    _Socket = std::move(Socket);
                }
                CheckStop();
                if (!_Socket) { throw HttpError("could not connect"); }

                if (Target.Secure) { StartTls(Target.Host); }
            }

            void WriteAll(std::string_view Data) {
                while (!Data.empty()) {
                    const Clock::time_point Deadline = Clock::now() + _Timeout;
                    if (_Ssl) {
                        const int Written = SSL_write(_Ssl, Data.data(), static_cast<int>(Data.size()));
                        if (Written > 0) {
                            Data.remove_prefix(static_cast<std::size_t>(Written));
                        } else {
                            WaitForTls(SSL_get_error(_Ssl, Written), Deadline, "connection was reset");
                        }
                        continue;
                    }
                    const ssize_t Written = send(_Socket.Get(), Data.data(), Data.size(), kSendFlags);
                    if (Written >= 0) {
                        Data.remove_prefix(static_cast<std::size_t>(Written));
                    } else if (IsWouldBlock(errno)) {
                        Wait(_Socket.Get(), POLLOUT, Deadline);
                    } else {
                        throw HttpError("connection was reset");
                    }
                }
            }

            /// Reads what is available, waiting up to the timeout for something. Returns 0 at the end of the stream.
            std::size_t ReadSome(char* Buffer, const std::size_t Size) {
                const Clock::time_point Deadline = Clock::now() + _Timeout;
                while (true) {
                    if (_Ssl) {
                        const int Read = SSL_read(_Ssl, Buffer, static_cast<int>(Size));
                        if (Read > 0) { return static_cast<std::size_t>(Read); }
                        const int Error = SSL_get_error(_Ssl, Read);
                        if (Error == SSL_ERROR_ZERO_RETURN) { return 0; }
                        WaitForTls(Error, Deadline, "connection was reset");
                        continue;
                    }
                    const ssize_t Read = recv(_Socket.Get(), Buffer, Size, 0);
                    if (Read >= 0) { return static_cast<std::size_t>(Read); }
                    if (!IsWouldBlock(errno)) { throw HttpError("connection was reset"); }
                    Wait(_Socket.Get(), POLLIN, Deadline);
                }
            }

        private:
            void CheckStop() const {
                if (_Stop.stop_requested()) { throw HttpError("cancelled"); }
            }

            /// Waits for Events on Socket in short slices, so a stop request is noticed promptly. Returns false on
            /// timeout when Throw is false.
            bool Wait(const int Socket, const short Events, const Clock::time_point Deadline, const bool Throw = true) {
                while (true) {
                    CheckStop();
                    const auto Left =
                      std::chrono::duration_cast<std::chrono::milliseconds>(Deadline - Clock::now()).count();
                    if (Left <= 0) {
                        if (!Throw) { return false; }
                        throw HttpError("timed out");
                    }
                    PollFd Poll {Socket, Events, 0};
                    if (PollSockets(&Poll, 1, static_cast<int>(std::min<long long>(Left, kPollSliceMs))) > 0) {
                        return true;
                    }
                }
            }

            void WaitForTls(const int Error, const Clock::time_point Deadline, const char* Failure) {
                if (Error == SSL_ERROR_WANT_READ) {
                    Wait(_Socket.Get(), POLLIN, Deadline);
                } else if (Error == SSL_ERROR_WANT_WRITE) {
                    Wait(_Socket.Get(), POLLOUT, Deadline);
                } else {
                    ERR_clear_error();
                    CheckStop();
                    throw HttpError(Failure);
                }
            }

            void StartTls(const std::string& Host) {
                SSL_CTX* Context = TlsContext();
                if (!Context || !(_Ssl = SSL_new(Context))) { throw HttpError("TLS certificate or handshake error"); }
                SSL_set_fd(_Ssl, _Socket.Get());

                if (IsIpLiteral(Host)) {
                    X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(_Ssl), Host.c_str());
                } else {
                    SSL_set_tlsext_host_name(_Ssl, Host.c_str());  // SNI
                    SSL_set1_host(_Ssl, Host.c_str());             // And check the certificate names it
                }

                const Clock::time_point Deadline = Clock::now() + _Timeout;
                while (true) {
                    const int Result = SSL_connect(_Ssl);
                    if (Result == 1) { return; }
                    WaitForTls(SSL_get_error(_Ssl, Result), Deadline, "TLS certificate or handshake error");
                }
            }

            std::stop_token _Stop;
            std::chrono::milliseconds _Timeout;
            UniqueSocket _Socket;
            SSL* _Ssl = nullptr;
        };

        // ---- Responses ------------------------------------------------------------------------------------------

        struct Head {
            int Status = 0;
            std::optional<std::size_t> ContentLength;
            bool Chunked = false;
            std::string Location;
        };

        std::optional<Head> ParseHead(const std::string_view Text) {
            Head Result;
            std::size_t LineEnd          = Text.find("\r\n");
            const std::string_view First = Text.substr(0, LineEnd);
            // "HTTP/1.1 200 OK"
            if (!First.starts_with("HTTP/1.")) { return std::nullopt; }
            const std::size_t Space = First.find(' ');
            if (Space == std::string_view::npos || First.size() < Space + 4) { return std::nullopt; }
            const auto [Ptr, Ec] = std::from_chars(First.data() + Space + 1, First.data() + Space + 4, Result.Status);
            if (Ec != std::errc {} || Result.Status < 100 || Result.Status > 999) { return std::nullopt; }

            while (LineEnd != std::string_view::npos && LineEnd + 2 < Text.size()) {
                const std::size_t Start = LineEnd + 2;
                LineEnd                 = Text.find("\r\n", Start);
                const std::string_view Line =
                  Text.substr(Start, LineEnd == std::string_view::npos ? std::string_view::npos : LineEnd - Start);
                const std::size_t Colon = Line.find(':');
                if (Colon == std::string_view::npos) { continue; }
                const std::string_view Name  = Trim(Line.substr(0, Colon));
                const std::string_view Value = Trim(Line.substr(Colon + 1));

                if (EqualsIgnoringCase(Name, "Content-Length")) {
                    std::size_t Length = 0;
                    const auto [End, Error] = std::from_chars(Value.data(), Value.data() + Value.size(), Length);
                    if (Error != std::errc {} || End != Value.data() + Value.size()) { return std::nullopt; }
                    Result.ContentLength = Length;
                } else if (EqualsIgnoringCase(Name, "Transfer-Encoding")) {
                    // The last coding must be chunked for the length to be known; anything else isn't requested
                    Result.Chunked = Value.size() >= 7 && EqualsIgnoringCase(Value.substr(Value.size() - 7), "chunked");
                } else if (EqualsIgnoringCase(Name, "Location")) {
                    Result.Location = std::string(Value);
                }
            }
            return Result;
        }

        enum class Decoded { Complete, Incomplete, Invalid };

        /// Decodes a chunked body that may still be arriving.
        Decoded DecodeChunked(const std::string_view Raw, std::string& Out) {
            Out.clear();
            std::size_t Position = 0;
            while (true) {
                const std::size_t LineEnd = Raw.find("\r\n", Position);
                if (LineEnd == std::string_view::npos) { return Decoded::Incomplete; }
                std::string_view SizeText = Raw.substr(Position, LineEnd - Position);
                SizeText                  = Trim(SizeText.substr(0, SizeText.find(';')));  // Drop extensions
                std::size_t Size          = 0;
                const auto [Ptr, Ec] = std::from_chars(SizeText.data(), SizeText.data() + SizeText.size(), Size, 16);
                if (SizeText.empty() || Ec != std::errc {} || Ptr != SizeText.data() + SizeText.size()) {
                    return Decoded::Invalid;
                }
                Position = LineEnd + 2;

                if (Size == 0) {
                    // Optional trailer fields, then an empty line
                    while (true) {
                        const std::size_t TrailerEnd = Raw.find("\r\n", Position);
                        if (TrailerEnd == std::string_view::npos) { return Decoded::Incomplete; }
                        if (TrailerEnd == Position) { return Decoded::Complete; }
                        Position = TrailerEnd + 2;
                    }
                }
                if (Raw.size() < Position + Size + 2) { return Decoded::Incomplete; }
                if (Raw.substr(Position + Size, 2) != "\r\n") { return Decoded::Invalid; }
                Out.append(Raw.substr(Position, Size));
                Position += Size + 2;
            }
        }

        /// One request on a fresh connection; the caller handles redirects.
        std::pair<Head, std::string> Exchange(const Url& Target, const Request& Request, const std::stop_token& Stop) {
            Connection Link(Stop, Request.Timeout);
            Link.Open(Target);

            std::string Message = std::format("GET {} HTTP/1.1\r\nHost: {}\r\nUser-Agent: {}\r\nAccept: */*\r\n"
                                              "Accept-Encoding: identity\r\nConnection: close\r\n",
                                              Target.Target,
                                              Target.Authority(),
                                              Request.UserAgent);
            for (const auto& [Name, Value] : Request.Headers) {
                Message += std::format("{}: {}\r\n", Name, Value);
            }
            Message += "\r\n";
            Link.WriteAll(Message);

            std::string Raw;
            std::optional<Head> Parsed;
            std::size_t BodyStart = 0;
            std::string Body;
            char Buffer[16 * 1024];

            while (true) {
                const std::size_t Read = Link.ReadSome(Buffer, sizeof(Buffer));
                const bool Ended       = Read == 0;
                Raw.append(Buffer, Read);

                if (!Parsed) {
                    const std::size_t HeadEnd = Raw.find("\r\n\r\n");
                    if (HeadEnd == std::string::npos) {
                        if (Ended || Raw.size() > kMaxHeader) { throw HttpError("invalid HTTP response"); }
                        continue;
                    }
                    Parsed = ParseHead(std::string_view(Raw).substr(0, HeadEnd + 2));
                    if (!Parsed) { throw HttpError("invalid HTTP response"); }
                    BodyStart = HeadEnd + 4;
                    if (Parsed->Status < 200) {  // An interim 1xx; the real response follows it
                        Raw.erase(0, BodyStart);
                        Parsed.reset();
                        continue;
                    }
                    if (Parsed->Status == 204 || Parsed->Status == 304) { return {*Parsed, {}}; }
                }

                const std::string_view Payload = std::string_view(Raw).substr(BodyStart);
                if (Parsed->Chunked) {
                    // Framing adds little, so a raw body this far over the limit can't decode to less than it
                    if (Payload.size() > Request.MaxResponseSize + kMaxHeader) {
                        throw HttpError("response is too large");
                    }
                    const Decoded State = DecodeChunked(Payload, Body);
                    if (State == Decoded::Invalid) { throw HttpError("invalid HTTP response"); }
                    if (State == Decoded::Complete) { break; }
                    if (Ended) { throw HttpError("connection was reset"); }
                } else if (Parsed->ContentLength) {
                    if (*Parsed->ContentLength > Request.MaxResponseSize) { throw HttpError("response is too large"); }
                    if (Payload.size() >= *Parsed->ContentLength) {
                        Body = std::string(Payload.substr(0, *Parsed->ContentLength));
                        break;
                    }
                    if (Ended) { throw HttpError("connection was reset"); }
                } else {
                    if (Payload.size() > Request.MaxResponseSize) { throw HttpError("response is too large"); }
                    if (Ended) {  // Delimited by the server closing the connection
                        Body = std::string(Payload);
                        break;
                    }
                }
            }
            if (Body.size() > Request.MaxResponseSize) { throw HttpError("response is too large"); }
            return {*Parsed, std::move(Body)};
        }
    }  // namespace

    Response Get(const Request& Request, const std::stop_token& Stop) {
        EnsureSockets();
        if (Stop.stop_requested()) { throw HttpError("cancelled"); }

        std::optional<Url> Target = ParseUrl(Request.Url);
        if (!Target) { throw HttpError("invalid URL"); }

        for (int Redirect = 0;; ++Redirect) {
            auto [Parsed, Body] = Exchange(*Target, Request, Stop);
            const bool IsRedirect = Parsed.Status == 301 || Parsed.Status == 302 || Parsed.Status == 303 ||
                                    Parsed.Status == 307 || Parsed.Status == 308;
            if (!IsRedirect || Parsed.Location.empty()) { return {.Status = Parsed.Status, .Body = std::move(Body)}; }

            std::optional<Url> Next = ResolveRedirect(*Target, Parsed.Location);
            // Like WinHTTP, never follow a redirect from https down to plain http
            if (Redirect + 1 >= kMaxRedirects || !Next || (Target->Secure && !Next->Secure)) {
                throw HttpError("redirect failed");
            }
            Target = std::move(Next);
        }
    }
}  // namespace Tori::Http
