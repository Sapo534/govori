#include "diagnostics.h"
#include <ctime>
#include <fstream>
#include <iomanip>
#include <mutex>

namespace diagnostics {
namespace {
    constexpr auto maxBytes = 512 * 1024;
    std::filesystem::path logFile;
    std::mutex logMutex;
}

bool open(const std::filesystem::path& file) {
    const std::lock_guard<std::mutex> lock(logMutex);
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    if (error || !std::ofstream(file, std::ios::app)) return false;
    logFile = file;
    return true;
}

void append(std::string_view message) {
    const std::lock_guard<std::mutex> lock(logMutex);
    if (logFile.empty()) return;

    std::error_code error;
    const auto size = std::filesystem::file_size(logFile, error);
    if (!error && size >= maxBytes) {
        auto previous = logFile;
        previous.replace_extension(".previous.log");
        std::filesystem::remove(previous, error);
        std::filesystem::rename(logFile, previous, error);
        if (error) return;
    }

    const auto now = std::time(nullptr);
    std::tm utc{};
#ifdef _WIN32
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    std::ofstream stream(logFile, std::ios::app);
    stream << std::put_time(&utc, "%Y-%m-%dT%H:%M:%SZ") << ' ' << message << '\n';
}
}
