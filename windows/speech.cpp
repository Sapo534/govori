#include "speech.h"
#include "diagnostics.h"
#include <algorithm>
#include <cstdint>
#include <stdexcept>

namespace {
class Handle {
public:
    HANDLE value{};
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    HANDLE take() { return std::exchange(value, nullptr); }
};

void check(BOOL succeeded, const char* operation) {
    if (succeeded) return;
    const auto error = GetLastError();
    diagnostics::log("worker_io_failed operation=", operation, " win32_error=", error);
    throw std::runtime_error(operation);
}

void readBytes(HANDLE pipe, void* buffer, DWORD size) {
    auto* data = static_cast<char*>(buffer);
    while (size) {
        DWORD received = 0;
        check(ReadFile(pipe, data, size, &received, nullptr), "read");
        if (!received) throw std::runtime_error("Worker closed response pipe");
        data += received;
        size -= received;
    }
}

void writeBytes(HANDLE pipe, const void* buffer, DWORD size) {
    const auto* data = static_cast<const char*>(buffer);
    while (size) {
        DWORD written = 0;
        check(WriteFile(pipe, data, size, &written, nullptr), "write");
        if (!written) throw std::runtime_error("Worker closed request pipe");
        data += written;
        size -= written;
    }
}
}

void Speech::startWorker(const std::filesystem::path& directory, bool preferGpu) {
    Handle source, writer, reader, destination, errors;
    SECURITY_ATTRIBUTES inheritable{sizeof(inheritable), nullptr, TRUE};
    check(CreatePipe(&source.value, &writer.value, &inheritable, 0), "create_input_pipe");
    check(CreatePipe(&reader.value, &destination.value, &inheritable, 0), "create_output_pipe");
    check(SetHandleInformation(writer.value, HANDLE_FLAG_INHERIT, 0), "protect_input_pipe");
    check(SetHandleInformation(reader.value, HANDLE_FLAG_INHERIT, 0), "protect_output_pipe");
    errors.value = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &inheritable,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    check(errors.value != INVALID_HANDLE_VALUE, "open_stderr");

    const auto runtime = directory / "runtime";
    const auto exe = runtime / "python.exe";
    const auto worker = runtime / "worker.py";
    const auto models = directory / "models";
    auto args = L"\"" + exe.native() + L"\" -I -B -u \"" + worker.native() +
                L"\" \"" + models.native() + L"\" " + (preferGpu ? L"auto" : L"cpu");
    STARTUPINFOW startup{sizeof(startup)};
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = source.value;
    startup.hStdOutput = destination.value;
    startup.hStdError = errors.value;
    PROCESS_INFORMATION info{};
    {
        const std::lock_guard<std::mutex> lock(processLock);
        if (stopping) throw std::runtime_error("Speech shutdown in progress");
        check(CreateProcessW(exe.c_str(), args.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                             nullptr, runtime.c_str(), &startup, &info), "start_gigaam");
        CloseHandle(info.hThread);
        process = info.hProcess;
        input = writer.take();
        output = reader.take();
    }
    // Close our copies of the child's pipe ends before waiting for a response.
    CloseHandle(source.take());
    CloseHandle(destination.take());
    const auto ready = readResponse();
    if (ready != "R0" && ready != "R1") throw std::runtime_error("GigaAM failed to start");
    gpu = ready[1] == '1';
}

void Speech::load(const std::filesystem::path& directory, bool preferGpu) {
    modelDirectory = directory;
    try {
        startWorker(directory, preferGpu);
    } catch (...) {
        close();
        if (stopping || !preferGpu) throw;
        diagnostics::log("worker_restart backend=cpu reason=startup");
        try {
            startWorker(directory, false);
        } catch (...) {
            close();
            throw;
        }
    }
}

std::string Speech::readResponse() {
    while (true) {
        uint32_t length = 0;
        readBytes(output, &length, sizeof(length));
        if (!length || length > 1024 * 1024) throw std::runtime_error("Invalid GigaAM response length");
        std::string message(length, '\0');
        readBytes(output, message.data(), length);
        if (message.front() != 'L') return message;
        diagnostics::log(std::string_view(message).substr(1));
    }
}

std::string Speech::transcribe(std::vector<float> audio, const char*) {
    if (stopping || audio.empty()) return {};
    // The recorder supplies interleaved stereo PCM, even for mono capture devices.
    std::vector<int16_t> pcm;
    pcm.reserve(audio.size());
    for (const auto sample : audio)
        pcm.push_back(static_cast<int16_t>(std::clamp(sample * 32768.f, -32768.f, 32767.f)));
    const uint32_t bytes = static_cast<uint32_t>(pcm.size() * sizeof(int16_t));
    const auto decode = [&] {
        writeBytes(input, &bytes, sizeof(bytes));
        writeBytes(input, pcm.data(), bytes);
        const auto result = readResponse();
        if (result.size() < 2 || std::string_view("TNSQ").find(result[0]) == std::string_view::npos ||
            (result[1] != '0' && result[1] != '1'))
            throw std::runtime_error("GigaAM decoding failed");
        outcome = result[0];
        gpu = result[1] == '1';
        return result[0] == 'T' ? result.substr(2) : std::string{};
    };
    try {
        if (!input) startWorker(modelDirectory, false);
        return decode();
    } catch (...) {
        const bool retry = gpu && !stopping;
        close();
        if (!retry) throw;
        diagnostics::log("worker_restart backend=cpu reason=transcription");
        try {
            startWorker(modelDirectory, false);
            return decode();
        } catch (...) {
            close();
            throw;
        }
    }
}

const wchar_t* Speech::emptyMessage() const {
    if (outcome == 'Q') return L"Microphone signal is too quiet. Check the input device.";
    if (outcome == 'S') return L"Recording too short. Hold the shortcut while speaking.";
    return L"Audio received, but no speech detected.";
}

void Speech::cancel() {
    const std::lock_guard<std::mutex> lock(processLock);
    if (process) TerminateProcess(process, 1);
}

void Speech::close() {
    const std::lock_guard<std::mutex> lock(processLock);
    if (input) CloseHandle(std::exchange(input, nullptr));
    if (output) CloseHandle(std::exchange(output, nullptr));
    if (process) {
        if (WaitForSingleObject(process, 1000) == WAIT_TIMEOUT) TerminateProcess(process, 1);
        CloseHandle(std::exchange(process, nullptr));
    }
    gpu = false;
}
