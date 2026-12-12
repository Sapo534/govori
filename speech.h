#pragma once
#include <atomic>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>
#include <whisper.h>

class Speech {
public:
    void load(const std::filesystem::path& directory);
    std::string transcribe(std::vector<float> samples, const char* language);
    std::atomic<bool> stopping{false};

private:
    std::unique_ptr<whisper_context, decltype(&whisper_free)> model{nullptr, whisper_free};
    std::unique_ptr<whisper_vad_context, decltype(&whisper_vad_free)> vad{nullptr, whisper_vad_free};
};
