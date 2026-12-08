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

namespace Tori {
    /// @brief The system's description of an error code, in UTF-8: a Win32 or Winsock error on Windows, an errno
    /// value elsewhere.
    std::string SystemErrorMessage(int Code);

    /// @brief The error code of the last failed system call on this thread (GetLastError() or errno).
    int LastSystemError();

    /// @brief The path to hand to the OS. On Windows it is absolute with the \\?\ prefix, so torrents with deep
    /// folder trees aren't limited to MAX_PATH; elsewhere it is Path unchanged.
    std::filesystem::path LongPath(const std::filesystem::path& Path);
}  // namespace Tori
