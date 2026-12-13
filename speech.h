#pragma once
#include <atomic>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>
#ifdef GOVORI_GIGAAM
#include <windows.h>
#include <mutex>
#else
#include <whisper.h>
#endif

class Speech {
public:
    void load(const std::filesystem::path& directory, bool preferGpu = true);
    void close();
    std::string transcribe(std::vector<float> samples, const char* language);
    bool usingGpu() const { return gpu; }
    std::atomic<bool> stopping{false};
#ifdef GOVORI_GIGAAM
    void cancel();
    const wchar_t* emptyMessage() const;
#endif

private:
    bool gpu = false;
#ifdef GOVORI_GIGAAM
    void startWorker(const std::filesystem::path& directory, bool preferGpu);
    std::string readResponse();
    std::mutex processLock;
    HANDLE process{}, input{}, output{};
    std::filesystem::path modelDirectory;
    char outcome = 0;
#else
    bool loadModel(int device);
    std::filesystem::path modelDirectory;
    std::unique_ptr<whisper_context, decltype(&whisper_free)> model{nullptr, whisper_free};
    std::unique_ptr<whisper_state, decltype(&whisper_free_state)> state{nullptr, whisper_free_state};
    std::unique_ptr<whisper_vad_context, decltype(&whisper_vad_free)> vad{nullptr, whisper_vad_free};
#endif
};
