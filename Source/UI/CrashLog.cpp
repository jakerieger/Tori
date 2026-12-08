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

#include "UI/CrashLog.hpp"

#if defined(_WIN32)
    #include <windows.h>
    #include <dbghelp.h>

    #include <crtdbg.h>
#else
    #include <execinfo.h>
    #include <fcntl.h>
    #include <signal.h>
    #include <unistd.h>

    #include <algorithm>
    #include <atomic>
    #include <cstring>
    #include <vector>
#endif

#include <cstdio>
#include <ctime>
#include <exception>
#include <mutex>
#include <string>

namespace Tori::UI {
#if defined(_WIN32)
    namespace {
        std::wstring LogFile;
        std::mutex LogMutex;

        void WriteReport(const std::string& Reason) {
            std::scoped_lock Lock(LogMutex);
            FILE* Out = nullptr;
            if (_wfopen_s(&Out, LogFile.c_str(), L"a") != 0 || !Out) { return; }

            const std::time_t Now = std::time(nullptr);
            char When[64] {};
            std::tm Local {};
            localtime_s(&Local, &Now);
            std::strftime(When, sizeof(When), "%Y-%m-%d %H:%M:%S", &Local);
            std::fprintf(Out, "==== %s, thread %lu: %s\n", When, GetCurrentThreadId(), Reason.c_str());

            const HANDLE Process = GetCurrentProcess();
            SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
            SymInitialize(Process, nullptr, TRUE);

            void* Frames[64] {};
            const USHORT Count = RtlCaptureStackBackTrace(0, 64, Frames, nullptr);
            alignas(SYMBOL_INFO) char Buffer[sizeof(SYMBOL_INFO) + MAX_SYM_NAME] {};
            auto* Symbol = reinterpret_cast<SYMBOL_INFO*>(Buffer);
            for (USHORT I = 0; I < Count; ++I) {
                const auto Address   = reinterpret_cast<DWORD64>(Frames[I]);
                Symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
                Symbol->MaxNameLen   = MAX_SYM_NAME;
                DWORD64 Offset       = 0;
                const bool Named     = SymFromAddr(Process, Address, &Offset, Symbol);

                IMAGEHLP_LINE64 Line {};
                Line.SizeOfStruct  = sizeof(Line);
                DWORD Column       = 0;
                const bool HasLine = SymGetLineFromAddr64(Process, Address, &Column, &Line);
                std::fprintf(Out,
                             "  %2u %s%s%s:%lu\n",
                             I,
                             Named ? Symbol->Name : "?",
                             HasLine ? "  " : "",
                             HasLine ? Line.FileName : "",
                             HasLine ? Line.LineNumber : 0);
            }
            SymCleanup(Process);
            std::fclose(Out);
        }

        LONG WINAPI OnUnhandledException(EXCEPTION_POINTERS* Info) {
            char Reason[96] {};
            std::snprintf(Reason,
                          sizeof(Reason),
                          "exception 0x%08lX at %p",
                          Info->ExceptionRecord->ExceptionCode,
                          Info->ExceptionRecord->ExceptionAddress);
            WriteReport(Reason);
            return EXCEPTION_CONTINUE_SEARCH;
        }

        void OnTerminate() {
            std::string Reason = "std::terminate";
            if (const std::exception_ptr Current = std::current_exception()) {
                try {
                    std::rethrow_exception(Current);
                } catch (const std::exception& Ex) {
                    Reason += std::string(": uncaught exception: ") + Ex.what();
                } catch (...) { Reason += ": uncaught non-standard exception"; }
            }
            WriteReport(Reason);
            std::abort();
        }

        int OnCrtReport(const int Type, char* Message, int* ReturnValue) {
            if (Type == _CRT_WARN) { return FALSE; }
            WriteReport(std::string(Type == _CRT_ASSERT ? "assertion: " : "CRT error: ") + (Message ? Message : ""));
            *ReturnValue = 0;
            return FALSE;  // Carry on to the usual report (the debug break dialog)
        }
    }  // namespace

    void InstallCrashLog(const std::filesystem::path& File) {
        if (File.empty()) { return; }
        std::error_code Ec;
        std::filesystem::create_directories(File.parent_path(), Ec);
        LogFile = File.wstring();
        SetUnhandledExceptionFilter(OnUnhandledException);
        std::set_terminate(OnTerminate);
        _CrtSetReportHook(OnCrtReport);
    }
#else
    namespace {
        constexpr int kMaxFrames = 64;
        constexpr int kSignals[] = {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT};

        std::string LogFile;
        std::mutex LogMutex;
        std::atomic<bool> Reported {false};  // So std::terminate's abort() doesn't log a second report

        // Only async-signal-safe calls from here on, since a crash can happen anywhere
        void WriteText(const int File, const char* Text) {
            const std::size_t Length = std::strlen(Text);
            for (std::size_t Done = 0; Done < Length;) {
                const ssize_t Written = write(File, Text + Done, Length - Done);
                if (Written <= 0) { return; }
                Done += static_cast<std::size_t>(Written);
            }
        }

        void WriteReport(const char* Reason) {
            if (Reported.exchange(true)) { return; }
            const int File = open(LogFile.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
            if (File < 0) { return; }

            const std::time_t Now = std::time(nullptr);
            std::tm Utc {};
            gmtime_r(&Now, &Utc);
            char Header[512] {};
            std::snprintf(Header,
                          sizeof(Header),
                          "==== %04d-%02d-%02d %02d:%02d:%02d UTC, thread %ld: %s\n",
                          Utc.tm_year + 1900,
                          Utc.tm_mon + 1,
                          Utc.tm_mday,
                          Utc.tm_hour,
                          Utc.tm_min,
                          Utc.tm_sec,
                          static_cast<long>(gettid()),
                          Reason);
            WriteText(File, Header);

            void* Frames[kMaxFrames] {};
            const int Count = backtrace(Frames, kMaxFrames);
            backtrace_symbols_fd(Frames, Count, File);  // binary(mangled+offset) [address]; addr2line resolves lines
            close(File);
        }

        const char* SignalName(const int Signal) {
            switch (Signal) {
                case SIGSEGV:
                    return "SIGSEGV (invalid memory access)";
                case SIGBUS:
                    return "SIGBUS (bus error)";
                case SIGFPE:
                    return "SIGFPE (arithmetic error)";
                case SIGILL:
                    return "SIGILL (illegal instruction)";
                case SIGABRT:
                    return "SIGABRT (aborted)";
                default:
                    return "fatal signal";
            }
        }

        void OnSignal(const int Signal, siginfo_t* Info, void*) {
            char Reason[128] {};
            std::snprintf(Reason, sizeof(Reason), "%s at %p", SignalName(Signal), Info ? Info->si_addr : nullptr);
            WriteReport(Reason);

            // Let the default action end the process, so a core dump or debugger still sees the real crash
            signal(Signal, SIG_DFL);
            raise(Signal);
        }

        void OnTerminate() {
            std::string Reason = "std::terminate";
            if (const std::exception_ptr Current = std::current_exception()) {
                try {
                    std::rethrow_exception(Current);
                } catch (const std::exception& Ex) {
                    Reason += std::string(": uncaught exception: ") + Ex.what();
                } catch (...) { Reason += ": uncaught non-standard exception"; }
            }
            {
                std::scoped_lock Lock(LogMutex);
                WriteReport(Reason.c_str());
            }
            std::abort();
        }
    }  // namespace

    void InstallCrashLog(const std::filesystem::path& File) {
        if (File.empty()) { return; }
        std::error_code Ec;
        std::filesystem::create_directories(File.parent_path(), Ec);
        LogFile = File.native();

        // The first backtrace() loads libgcc, which allocates; do that now rather than inside a signal handler
        void* Warmup[1];
        backtrace(Warmup, 1);

        // A stack of its own, so a stack overflow can still be reported
        static std::vector<char> AlternateStack(std::max<std::size_t>(SIGSTKSZ, 64 * 1024));
        stack_t Stack {};
        Stack.ss_sp   = AlternateStack.data();
        Stack.ss_size = AlternateStack.size();
        sigaltstack(&Stack, nullptr);

        struct sigaction Action {};
        Action.sa_sigaction = OnSignal;
        Action.sa_flags     = SA_SIGINFO | SA_ONSTACK | SA_RESETHAND;
        sigemptyset(&Action.sa_mask);
        for (const int Signal : kSignals) {
            sigaction(Signal, &Action, nullptr);
        }
        std::set_terminate(OnTerminate);
    }
#endif
}  // namespace Tori::UI
