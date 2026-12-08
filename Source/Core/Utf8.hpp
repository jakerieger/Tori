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

#include <filesystem>
#include <string>
#include <string_view>

namespace Tori {
#if defined(_WIN32)
    /// @brief Invalid UTF-8 sequences become U+FFFD rather than failing, since torrent metadata is untrusted.
    std::wstring Utf8ToWide(std::string_view Text);
    std::string WideToUtf8(std::wstring_view Text);
#endif

    /// @brief Paths are UTF-16 on Windows and plain bytes elsewhere, where these pass UTF-8 through unchanged.
    std::filesystem::path PathFromUtf8(std::string_view Text);
    std::string PathToUtf8(const std::filesystem::path& Path);
}  // namespace Tori
