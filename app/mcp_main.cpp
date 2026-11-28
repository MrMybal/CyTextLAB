#include "tools.hpp"

#include <windows.h>

#include <iostream>
#include <memory>
#include <string_view>
#include <system_error>

namespace {

using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;

[[noreturn]] void windows_error(const char* operation, DWORD code = GetLastError()) {
    throw std::system_error(static_cast<int>(code), std::system_category(), operation);
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    using cytextlab::app::quote_argument;
    try {
        const auto host = cytextlab::app::executable_directory() / "cytools";
        const auto python = (host / "runtime" / "python.exe").wstring();
        const auto script = (host / "tool.py").wstring();
        auto command = quote_argument(python) + L" -I -B " + quote_argument(script);
        for (int index = 1; index < argc; ++index) {
            command += L' ';
            command += quote_argument(argv[index]);
        }

        const Handle job(CreateJobObjectW(nullptr, nullptr), CloseHandle);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        // Keep the Python host tied to the launcher and let its on-demand CyModelHub service persist.
        limits.BasicLimitInformation.LimitFlags =
            JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK;
        if (!job || !SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
            windows_error("Cannot create the CyToolsCore process job");
        }

        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
        startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(python.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_SUSPENDED,
                            nullptr, nullptr, &startup, &child)) {
            windows_error("Cannot launch the private CyToolsCore runtime");
        }
        const Handle process(child.hProcess, CloseHandle);
        const Handle thread(child.hThread, CloseHandle);
        if (!AssignProcessToJobObject(job.get(), process.get())) {
            const auto error = GetLastError();
            TerminateProcess(process.get(), 1);
            windows_error("Cannot attach the CyToolsCore process", error);
        }
        if (ResumeThread(thread.get()) == static_cast<DWORD>(-1)) {
            windows_error("Cannot start the private CyToolsCore runtime");
        }
        DWORD result{};
        if (WaitForSingleObject(process.get(), INFINITE) != WAIT_OBJECT_0 || !GetExitCodeProcess(process.get(), &result)) {
            windows_error("Cannot wait for the CyToolsCore runtime");
        }
        return static_cast<int>(result);
    } catch (const std::exception& error) {
        std::cerr << "CyTextLabMCP: " << error.what() << '\n';
        return 1;
    }
}
