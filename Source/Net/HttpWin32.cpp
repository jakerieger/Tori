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

#include "Net/Http.hpp"

#include "Core/Utf8.hpp"

#include <windows.h>
#include <winhttp.h>

#include <atomic>
#include <format>

namespace Tori::Http {
    namespace {
        // Atomic so a stop callback on another thread can close it to abort a blocking WinHTTP call
        class HttpHandle {
        public:
            explicit HttpHandle(const HINTERNET Handle = nullptr) : _Handle(Handle) {}
            ~HttpHandle() { Close(); }

            HttpHandle(const HttpHandle&)            = delete;
            HttpHandle& operator=(const HttpHandle&) = delete;

            [[nodiscard]] HINTERNET Get() const { return _Handle.load(); }
            explicit operator bool() const { return Get() != nullptr; }

            void Close() {
                if (const HINTERNET Handle = _Handle.exchange(nullptr)) { WinHttpCloseHandle(Handle); }
            }

        private:
            std::atomic<HINTERNET> _Handle;
        };

        std::string ErrorText(const DWORD Error) {
            switch (Error) {
                case ERROR_WINHTTP_TIMEOUT:
                    return "timed out";
                case ERROR_WINHTTP_NAME_NOT_RESOLVED:
                    return "could not resolve host";
                case ERROR_WINHTTP_CANNOT_CONNECT:
                    return "could not connect";
                case ERROR_WINHTTP_CONNECTION_ERROR:
                    return "connection was reset";
                case ERROR_WINHTTP_SECURE_FAILURE:
                    return "TLS certificate or handshake error";
                case ERROR_WINHTTP_INVALID_SERVER_RESPONSE:
                    return "invalid HTTP response";
                case ERROR_WINHTTP_REDIRECT_FAILED:
                    return "redirect failed";
                case ERROR_WINHTTP_UNRECOGNIZED_SCHEME:
                case ERROR_WINHTTP_INVALID_URL:
                    return "invalid URL";
                default:
                    return std::format("WinHTTP error {}", Error);
            }
        }

        [[noreturn]] void Fail(const std::stop_token& Stop) {
            // Read the error at once: closing handles on the way out can overwrite it
            const DWORD Error = GetLastError();
            if (Stop.stop_requested()) { throw HttpError("cancelled"); }
            throw HttpError(ErrorText(Error));
        }
    }  // namespace

    Response Get(const Request& Request, const std::stop_token& Stop) {
        if (Stop.stop_requested()) { throw HttpError("cancelled"); }
        const std::wstring FullUrl = Utf8ToWide(Request.Url);

        URL_COMPONENTS Parts {};
        Parts.dwStructSize      = sizeof(Parts);
        Parts.dwSchemeLength    = static_cast<DWORD>(-1);
        Parts.dwHostNameLength  = static_cast<DWORD>(-1);
        Parts.dwUrlPathLength   = static_cast<DWORD>(-1);
        Parts.dwExtraInfoLength = static_cast<DWORD>(-1);
        if (!WinHttpCrackUrl(FullUrl.c_str(), static_cast<DWORD>(FullUrl.size()), 0, &Parts)) {
            throw HttpError("invalid URL");
        }
        const std::wstring Host(Parts.lpszHostName, Parts.dwHostNameLength);
        const std::wstring Object = std::wstring(Parts.lpszUrlPath, Parts.dwUrlPathLength) +
                                    std::wstring(Parts.lpszExtraInfo, Parts.dwExtraInfoLength);
        const bool Secure = Parts.nScheme == INTERNET_SCHEME_HTTPS;

        HttpHandle Session(WinHttpOpen(Utf8ToWide(Request.UserAgent).c_str(),
                                       WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                       WINHTTP_NO_PROXY_NAME,
                                       WINHTTP_NO_PROXY_BYPASS,
                                       0));
        if (!Session) { Fail(Stop); }

        const int TimeoutMs = static_cast<int>(Request.Timeout.count());
        WinHttpSetTimeouts(Session.Get(), TimeoutMs, TimeoutMs, TimeoutMs, TimeoutMs);
        DWORD Decompression = WINHTTP_DECOMPRESSION_FLAG_ALL;
        WinHttpSetOption(Session.Get(), WINHTTP_OPTION_DECOMPRESSION, &Decompression, sizeof(Decompression));

        HttpHandle Connection(WinHttpConnect(Session.Get(), Host.c_str(), Parts.nPort, 0));
        if (!Connection) { Fail(Stop); }

        // The query is already percent-encoded; WinHTTP must not escape it again
        const DWORD Flags =
          (Secure ? WINHTTP_FLAG_SECURE : 0) | WINHTTP_FLAG_ESCAPE_DISABLE | WINHTTP_FLAG_ESCAPE_DISABLE_QUERY;
        HttpHandle Handle(WinHttpOpenRequest(Connection.Get(),
                                             L"GET",
                                             Object.c_str(),
                                             nullptr,
                                             WINHTTP_NO_REFERER,
                                             WINHTTP_DEFAULT_ACCEPT_TYPES,
                                             Flags));
        if (!Handle) { Fail(Stop); }

        // Closing the request handle from another thread aborts a blocking send or receive
        const std::stop_callback Cancel(Stop, [&Handle] { Handle.Close(); });

        std::wstring Headers;
        for (const auto& [Name, Value] : Request.Headers) {
            Headers += Utf8ToWide(Name) + L": " + Utf8ToWide(Value) + L"\r\n";
        }
        if (!WinHttpSendRequest(Handle.Get(),
                                Headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : Headers.c_str(),
                                static_cast<DWORD>(Headers.size()),
                                WINHTTP_NO_REQUEST_DATA,
                                0,
                                0,
                                0) ||
            !WinHttpReceiveResponse(Handle.Get(), nullptr)) {
            Fail(Stop);
        }

        DWORD Status     = 0;
        DWORD StatusSize = sizeof(Status);
        if (!WinHttpQueryHeaders(Handle.Get(),
                                 WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX,
                                 &Status,
                                 &StatusSize,
                                 WINHTTP_NO_HEADER_INDEX)) {
            Fail(Stop);
        }

        Response Result;
        Result.Status = static_cast<int>(Status);
        while (true) {
            DWORD Available = 0;
            if (!WinHttpQueryDataAvailable(Handle.Get(), &Available)) { Fail(Stop); }
            if (Available == 0) { break; }
            if (Result.Body.size() + Available > Request.MaxResponseSize) {
                throw HttpError("response is too large");
            }

            const std::size_t Offset = Result.Body.size();
            Result.Body.resize(Offset + Available);
            DWORD Read = 0;
            if (!WinHttpReadData(Handle.Get(), Result.Body.data() + Offset, Available, &Read)) { Fail(Stop); }
            Result.Body.resize(Offset + Read);
            if (Read == 0) { break; }
        }
        return Result;
    }
}  // namespace Tori::Http
