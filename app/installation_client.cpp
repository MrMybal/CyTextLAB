#include "installation_client.hpp"

#include "tools.hpp"

#include <windows.h>

#include <array>
#include <memory>
#include <mutex>
#include <system_error>

namespace cytextlab::app {
namespace {

using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
std::mutex child_launch_mutex;

struct Pipe {
    Handle read{nullptr, CloseHandle};
    Handle write{nullptr, CloseHandle};

    explicit Pipe(bool child_writes) {
        SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
        HANDLE input{}, output{};
        if (!CreatePipe(&input, &output, &security, 0)) {
            throw std::system_error(GetLastError(), std::system_category(), "Cannot create the installation pipe");
        }
        read.reset(input);
        write.reset(output);
        if (!SetHandleInformation(child_writes ? input : output, HANDLE_FLAG_INHERIT, 0)) {
            throw std::system_error(GetLastError(), std::system_category(), "Cannot configure the installation pipe");
        }
    }
};

} // namespace

int run_captured_command(const std::filesystem::path& executable, const std::vector<std::wstring>& arguments,
                         const std::function<void(std::string_view)>& on_line,
                         std::stop_token stop, const std::atomic<bool>* close_input) {
    auto command = quote_argument(executable.wstring());
    for (const auto& argument : arguments) {
        command += L' ';
        command += quote_argument(argument);
    }

    // Only this child can inherit its ends of the pipes, even when another command starts concurrently.
    std::unique_lock launch_lock(child_launch_mutex);
    Pipe input(false);
    Pipe output(true);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = input.read.get();
    startup.hStdOutput = output.write.get();
    startup.hStdError = output.write.get();
    // The installer dies with this call, even when a callback throws: no orphan download keeps running.
    const Handle job(CreateJobObjectW(nullptr, nullptr), CloseHandle);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job || !SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
        throw std::system_error(GetLastError(), std::system_category(), "Cannot prepare the installer job");
    }
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED,
                        nullptr, nullptr, &startup, &child)) {
        throw std::system_error(GetLastError(), std::system_category(), "Cannot start the installer");
    }
    const Handle process(child.hProcess, CloseHandle);
    const Handle thread(child.hThread, CloseHandle);
    if (!AssignProcessToJobObject(job.get(), process.get())) {
        const auto error = GetLastError();
        TerminateProcess(process.get(), 1);
        throw std::system_error(error, std::system_category(), "Cannot attach the CyToolsCore installer");
    }
    if (ResumeThread(thread.get()) == DWORD(-1)) {
        throw std::system_error(GetLastError(), std::system_category(), "Cannot resume the installer");
    }
    input.read.reset();
    output.write.reset();
    launch_lock.unlock();
    if (!close_input) {
        input.write.reset();
    }

    std::array<char, 4096> buffer{};
    std::string pending;
    while (!stop.stop_requested()) {
        if (close_input && close_input->load()) {
            input.write.reset();
        }
        DWORD available{};
        if (PeekNamedPipe(output.read.get(), nullptr, 0, nullptr, &available, nullptr) && available > 0) {
            DWORD read{};
            if (ReadFile(output.read.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr)) {
                pending.append(buffer.data(), read);
                for (auto end = pending.find('\n'); end != std::string::npos; end = pending.find('\n')) {
                    on_line(std::string_view(pending).substr(0, end));
                    pending.erase(0, end + 1);
                }
            }
        } else if (WaitForSingleObject(process.get(), 30) == WAIT_OBJECT_0) {
            // Check again after the process exits in case it wrote its final line while we were waiting.
            if (!PeekNamedPipe(output.read.get(), nullptr, 0, nullptr, &available, nullptr) || available == 0) {
                break;
            }
        }
    }
    if (stop.stop_requested()) {
        return -1;
    }
    if (!pending.empty()) {
        on_line(pending);
    }
    DWORD result{};
    if (!GetExitCodeProcess(process.get(), &result)) {
        throw std::system_error(GetLastError(), std::system_category(), "Cannot read the installation result");
    }
    return static_cast<int>(result);
}

int run_installation_command(const std::vector<std::wstring>& arguments,
                             const std::function<void(std::string_view)>& on_line, const std::atomic<bool>* pause) {
    const auto host = executable_directory() / "cytools";
    std::vector<std::wstring> python_arguments{L"-I", L"-B", (host / "tool.py").wstring()};
    python_arguments.insert(python_arguments.end(), arguments.begin(), arguments.end());
    return run_captured_command(host / "runtime" / "python.exe", python_arguments, on_line, {}, pause);
}

} // namespace cytextlab::app
