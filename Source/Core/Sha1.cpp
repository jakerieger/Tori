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

#include "Core/Sha1.hpp"

#if defined(_WIN32)
    #include <windows.h>
    #include <bcrypt.h>
#else
    #include <openssl/evp.h>
#endif

#include <algorithm>
#include <format>
#include <limits>
#include <stdexcept>
#include <utility>

namespace Tori {
#if defined(_WIN32)
    namespace {
        void Check(const NTSTATUS Status, const char* What) {
            if (!BCRYPT_SUCCESS(Status)) {
                throw std::runtime_error(std::format("{} failed: 0x{:08X}", What, static_cast<unsigned long>(Status)));
            }
        }

        BCRYPT_ALG_HANDLE Sha1Provider() {
            // Algorithm handles are thread-safe, so one is shared by every hasher for the life of the process
            static const BCRYPT_ALG_HANDLE Provider = [] {
                BCRYPT_ALG_HANDLE Handle = nullptr;
                Check(BCryptOpenAlgorithmProvider(&Handle, BCRYPT_SHA1_ALGORITHM, nullptr, BCRYPT_HASH_REUSABLE_FLAG),
                      "BCryptOpenAlgorithmProvider(SHA1)");
                return Handle;
            }();
            return Provider;
        }
    }  // namespace

    Sha1::Sha1() {
        BCRYPT_HASH_HANDLE Handle = nullptr;
        Check(BCryptCreateHash(Sha1Provider(), &Handle, nullptr, 0, nullptr, 0, BCRYPT_HASH_REUSABLE_FLAG),
              "BCryptCreateHash");
        _Handle = Handle;
    }

    Sha1::~Sha1() {
        if (_Handle) { BCryptDestroyHash(_Handle); }
    }

    Sha1::Sha1(Sha1&& Other) noexcept : _Handle(std::exchange(Other._Handle, nullptr)) {}

    Sha1& Sha1::operator=(Sha1&& Other) noexcept {
        std::swap(_Handle, Other._Handle);
        return *this;
    }

    void Sha1::Update(const void* Data, std::size_t Size) {
        // CNG takes a non-const pointer but never writes through it
        auto* Bytes = static_cast<PUCHAR>(const_cast<void*>(Data));
        while (Size > 0) {
            const auto Chunk = static_cast<ULONG>(std::min<std::size_t>(Size, std::numeric_limits<ULONG>::max()));
            Check(BCryptHashData(_Handle, Bytes, Chunk, 0), "BCryptHashData");
            Bytes += Chunk;
            Size -= Chunk;
        }
    }

    Sha1Digest Sha1::Finish() {
        Sha1Digest Digest {};
        Check(BCryptFinishHash(_Handle, Digest.data(), static_cast<ULONG>(Digest.size()), 0), "BCryptFinishHash");
        return Digest;
    }

    Sha1Digest Sha1::Hash(const std::string_view Data) {
        Sha1 Hasher;
        Hasher.Update(Data);
        return Hasher.Finish();
    }
#else
    namespace {
        EVP_MD_CTX* Context(void* Handle) {
            return static_cast<EVP_MD_CTX*>(Handle);
        }

        void Check(const int Result, const char* What) {
            if (Result != 1) { throw std::runtime_error(std::format("{} failed", What)); }
        }
    }  // namespace

    Sha1::Sha1() {
        EVP_MD_CTX* Handle = EVP_MD_CTX_new();
        if (!Handle) { throw std::runtime_error("EVP_MD_CTX_new failed"); }
        if (EVP_DigestInit_ex(Handle, EVP_sha1(), nullptr) != 1) {
            EVP_MD_CTX_free(Handle);
            throw std::runtime_error("EVP_DigestInit_ex(SHA1) failed");
        }
        _Handle = Handle;
    }

    Sha1::~Sha1() {
        if (_Handle) { EVP_MD_CTX_free(Context(_Handle)); }
    }

    Sha1::Sha1(Sha1&& Other) noexcept : _Handle(std::exchange(Other._Handle, nullptr)) {}

    Sha1& Sha1::operator=(Sha1&& Other) noexcept {
        std::swap(_Handle, Other._Handle);
        return *this;
    }

    void Sha1::Update(const void* Data, const std::size_t Size) {
        Check(EVP_DigestUpdate(Context(_Handle), Data, Size), "EVP_DigestUpdate");
    }

    Sha1Digest Sha1::Finish() {
        Sha1Digest Digest {};
        Check(EVP_DigestFinal_ex(Context(_Handle), Digest.data(), nullptr), "EVP_DigestFinal_ex");
        // Ready for the next message, as CNG's reusable hashes are
        Check(EVP_DigestInit_ex(Context(_Handle), EVP_sha1(), nullptr), "EVP_DigestInit_ex(SHA1)");
        return Digest;
    }

    Sha1Digest Sha1::Hash(const std::string_view Data) {
        Sha1 Hasher;
        Hasher.Update(Data);
        return Hasher.Finish();
    }
#endif
}  // namespace Tori
