#include "CrashDiagnostics.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dbghelp.h>
#include <cstdio>
#include <filesystem>

namespace afm {
namespace {
std::wstring dumpDirectory;
LPTOP_LEVEL_EXCEPTION_FILTER previousFilter = nullptr;
volatile LONG writing = 0;

LONG WINAPI writeCrash(EXCEPTION_POINTERS* exception) noexcept {
    if (exception && InterlockedCompareExchange(&writing, 1, 0) == 0) {
        wchar_t base[MAX_PATH * 4];
        _snwprintf_s(base, _TRUNCATE, L"%s\\host-%lu-%llu", dumpDirectory.c_str(),
            GetCurrentProcessId(), GetTickCount64());
        wchar_t path[MAX_PATH * 4];
        _snwprintf_s(path, _TRUNCATE, L"%s.dmp", base);
        auto file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            MINIDUMP_EXCEPTION_INFORMATION info{GetCurrentThreadId(), exception, FALSE};
            MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file,
                static_cast<MINIDUMP_TYPE>(MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory), &info, nullptr, nullptr);
            CloseHandle(file);
        }
        _snwprintf_s(path, _TRUNCATE, L"%s.txt", base);
        FILE* log = nullptr;
        if (_wfopen_s(&log, path, L"w") == 0 && log) {
            fprintf(log, "exception=0x%08lx address=%p pid=%lu thread=%lu\n",
                exception->ExceptionRecord->ExceptionCode, exception->ExceptionRecord->ExceptionAddress,
                GetCurrentProcessId(), GetCurrentThreadId());
            for (DWORD i = 0; i < exception->ExceptionRecord->NumberParameters; ++i)
                fprintf(log, "exceptionInformation[%lu]=0x%llx\n", i,
                    static_cast<unsigned long long>(exception->ExceptionRecord->ExceptionInformation[i]));
            SymRefreshModuleList(GetCurrentProcess());
            CONTEXT context = *exception->ContextRecord;
            STACKFRAME64 frame{};
            frame.AddrPC.Offset = context.Rip;
            frame.AddrStack.Offset = context.Rsp;
            frame.AddrFrame.Offset = context.Rbp;
            frame.AddrPC.Mode = frame.AddrStack.Mode = frame.AddrFrame.Mode = AddrModeFlat;
            StackWalk64(IMAGE_FILE_MACHINE_AMD64, GetCurrentProcess(), GetCurrentThread(), &frame,
                &context, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr);
            for (int i = 0; i < 96 && frame.AddrPC.Offset; ++i) {
                alignas(SYMBOL_INFO) char storage[sizeof(SYMBOL_INFO) + MAX_SYM_NAME]{};
                auto* symbol = reinterpret_cast<SYMBOL_INFO*>(storage);
                symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
                symbol->MaxNameLen = MAX_SYM_NAME;
                DWORD64 displacement = 0;
                IMAGEHLP_LINE64 line{}; line.SizeOfStruct = sizeof(line);
                DWORD lineDisplacement = 0;
                const auto address = frame.AddrPC.Offset;
                IMAGEHLP_MODULE64 module{}; module.SizeOfStruct = sizeof(module);
                SymGetModuleInfo64(GetCurrentProcess(), address, &module);
                const bool named = SymFromAddr(GetCurrentProcess(), address, &displacement, symbol) != FALSE;
                fprintf(log, "#%02d 0x%llx %s!%s +0x%llx", i, address, module.ModuleName, named ? symbol->Name : "?", displacement);
                if (SymGetLineFromAddr64(GetCurrentProcess(), address, &lineDisplacement, &line))
                    fprintf(log, " (%s:%lu)", line.FileName, line.LineNumber);
                fputc('\n', log);
                if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, GetCurrentProcess(), GetCurrentThread(), &frame,
                    &context, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr)) break;
            }
            fclose(log);
        }
    }
    return previousFilter ? previousFilter(exception) : EXCEPTION_CONTINUE_SEARCH;
}
}

bool enableCrashDiagnostics(const std::wstring& directory) {
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error) return false;
    dumpDirectory = directory;
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_FAIL_CRITICAL_ERRORS);
    wchar_t executable[MAX_PATH * 4];
    if (!GetModuleFileNameW(nullptr, executable, static_cast<DWORD>(std::size(executable)))) return false;
    const auto symbols = std::filesystem::path(executable).parent_path().wstring();
    if (!SymInitializeW(GetCurrentProcess(), symbols.c_str(), TRUE)) return false;
    previousFilter = SetUnhandledExceptionFilter(writeCrash);
    SetErrorMode(GetErrorMode() | SEM_NOGPFAULTERRORBOX);
    return true;
}
}
