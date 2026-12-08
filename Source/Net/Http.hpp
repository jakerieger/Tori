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

#include <chrono>
#include <cstddef>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

namespace Tori::Http {
    /// @brief A request that failed: what() is a short reason such as "timed out" or "could not resolve host", or
    /// "cancelled" when the stop token was triggered.
    class HttpError : public std::runtime_error {
    public:
        using std::runtime_error::runtime_error;
    };

    struct Request {
        /// @brief An http:// or https:// URL whose query is already percent-encoded; it is sent as is.
        std::string Url;
        std::string UserAgent = "Tori";
        /// @brief Extra request headers, as name and value.
        std::vector<std::pair<std::string, std::string>> Headers;
        /// @brief How long resolving, connecting, sending, or waiting for more of the response may take.
        std::chrono::milliseconds Timeout = std::chrono::seconds(20);
        std::size_t MaxResponseSize       = 2 * 1024 * 1024;
    };

    struct Response {
        int Status = 0;
        std::string Body;
    };

    /// @brief GETs Request.Url, following redirects (but never from https to http) and verifying TLS
    /// certificates against the system's trust store. Blocks until the response is complete or Stop is
    /// requested, which cuts a slow connection short. Throws HttpError.
    Response Get(const Request& Request, const std::stop_token& Stop);
}  // namespace Tori::Http
