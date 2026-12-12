#pragma once
#include <filesystem>
#include <sstream>
#include <string_view>
#include <utility>

namespace diagnostics {
    bool open(const std::filesystem::path& file);
    void append(std::string_view message);

    template<typename... Args>
    void log(Args&&... args) noexcept {
        try {
            std::ostringstream line;
            (line << ... << std::forward<Args>(args));
            append(line.str());
        } catch (...) {
            // Diagnostics must never interrupt dictation.
        }
    }
}
