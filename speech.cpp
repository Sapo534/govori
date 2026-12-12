#include "speech.h"
#include "diagnostics.h"
#include <ggml-backend.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <thread>
#ifdef GOVORI_LOAD_BACKENDS
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace {
using Clock = std::chrono::steady_clock;
long long elapsed(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
}

thread_local bool gpuSetupFailed = false;

void libraryLog(ggml_log_level level, const char* text, void*) {
    const std::string_view message = text ? text : "";
    // Whisper can silently fall back to CPU when initializing its GPU state.
    if (message.rfind("whisper_backend_init_gpu: failed", 0) == 0 ||
        message.rfind("whisper_backend_init_gpu: no GPU found", 0) == 0)
        gpuSetupFailed = true;
    if (level != GGML_LOG_LEVEL_ERROR && level != GGML_LOG_LEVEL_WARN) return;

    // Keep the function name, not the raw library message, which may contain paths.
    const auto end = message.find(':');
    const auto stage = message.substr(0, end);
    const bool safe = end < 64 && stage.find_first_not_of(
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") == std::string_view::npos;
    diagnostics::log("speech_library level=", level == GGML_LOG_LEVEL_ERROR ? "error" : "warning",
                     " stage=", safe ? stage : std::string_view("unknown"));
}

#ifdef GOVORI_LOAD_BACKENDS
bool registerBackend(const std::filesystem::path& directory, const wchar_t* file, const char* name) {
    // Load only companion modules, never a similarly named DLL from the working directory.
    const auto module = LoadLibraryExW((directory / file).c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) {
        const auto error = GetLastError();
        diagnostics::log("backend_load_failed backend=", name, " win32_error=", error);
        return false;
    }
    const auto init = reinterpret_cast<ggml_backend_reg_t (*)()>(GetProcAddress(module, "ggml_backend_init"));
    if (const auto reg = init ? init() : nullptr) {
        ggml_backend_register(reg);
        // ggml retains pointers into registered modules until process exit.
        return true;
    }
    FreeLibrary(module);
    diagnostics::log("backend_registration_failed backend=", name);
    return false;
}
#endif

int findGpu() {
    int index = 0, selected = -1;
    bool discrete = false;
    for (size_t i = 0; i < ggml_backend_dev_count(); ++i) {
        const auto device = ggml_backend_dev_get(i);
        const auto type = ggml_backend_dev_type(device);
        if (type != GGML_BACKEND_DEVICE_TYPE_GPU && type != GGML_BACKEND_DEVICE_TYPE_IGPU)
            continue;

        const bool isDiscrete = type == GGML_BACKEND_DEVICE_TYPE_GPU;
        std::string description = ggml_backend_dev_description(device);
        description.erase(std::remove_if(description.begin(), description.end(),
            [](unsigned char ch) { return ch < 32 || ch == 127; }), description.end());
        diagnostics::log("gpu_detected index=", index, " device=", description.substr(0, 160));
        if (selected < 0 || (isDiscrete && !discrete)) {
            selected = index;
            discrete = isDiscrete;
        }
        ++index;
    }
    return selected;
}

// Use filesystem paths directly, including on MinGW with Cyrillic Windows paths.
class ModelFile {
    std::ifstream file;
public:
    whisper_model_loader loader{};
    ModelFile(const std::filesystem::path& path, size_t expected) :
        file(path, std::ios::binary | std::ios::ate) {
        if (!file || file.tellg() != static_cast<std::streamoff>(expected)) {
            diagnostics::log("model_file_missing_or_wrong_size bytes_expected=", expected);
            throw std::runtime_error("Model missing or incomplete");
        }
        file.seekg(0);
        loader.context = &file;
        loader.read = [](void* context, void* dst, size_t bytes) {
            auto& f = *static_cast<std::ifstream*>(context);
            f.read(static_cast<char*>(dst), bytes);
            return static_cast<size_t>(f.gcount());
        };
        loader.eof = [](void* context) { return static_cast<std::ifstream*>(context)->eof(); };
        loader.close = [](void* context) { static_cast<std::ifstream*>(context)->close(); };
    }
};
}

bool Speech::loadModel(int device) {
    state.reset();
    model.reset();
    gpu = false;
    ModelFile weights(modelDirectory / "ggml-large-v3-turbo-q5_0.bin", 574041195);
    auto cp = whisper_context_default_params();
    cp.use_gpu = device >= 0;
    cp.gpu_device = std::max(0, device);
    gpuSetupFailed = false;
    try {
        auto loaded = std::unique_ptr<whisper_context, decltype(&whisper_free)>(
            whisper_init_with_params_no_state(&weights.loader, cp), whisper_free);
        if (!loaded) return false;
        state.reset(whisper_init_state(loaded.get()));
        if (!state || (cp.use_gpu && gpuSetupFailed)) {
            state.reset();
            return false;
        }
        model = std::move(loaded);
    } catch (...) {
        diagnostics::log("model_initialization_exception backend=", cp.use_gpu ? "vulkan" : "cpu");
        return false;
    }
    gpu = cp.use_gpu;
    return true;
}

void Speech::load(const std::filesystem::path& directory, bool preferGpu) {
    const auto start = Clock::now();
    modelDirectory = directory;
    whisper_log_set(libraryLog, nullptr);
    diagnostics::log("speech_engine name=whisper.cpp version=", whisper_version());
    bool canUseGpu = preferGpu;
#ifdef GOVORI_LOAD_BACKENDS
    if (!registerBackend(directory, L"ggml-cpu.dll", "cpu"))
        throw std::runtime_error("Cannot load CPU backend");
    if (preferGpu) {
        try {
            canUseGpu = registerBackend(directory, L"ggml-vulkan.dll", "vulkan");
        } catch (...) {
            canUseGpu = false;
            diagnostics::log("backend_registration_exception backend=vulkan");
        }
    }
#endif
    const int device = canUseGpu ? findGpu() : -1;
    if (device < 0) {
        const char* reason = !preferGpu ? "requested" :
                             !canUseGpu ? "vulkan_backend_unavailable" : "no_gpu_available";
        diagnostics::log("cpu_mode reason=", reason);
    }

    ModelFile detector(directory / "ggml-silero-v6.2.0.bin", 885098);
    auto vp = whisper_vad_default_context_params();
    vp.use_gpu = false;
    vp.n_threads = 1;
    vad.reset(whisper_vad_init_with_params(&detector.loader, vp));
    if (!vad) throw std::runtime_error("Cannot load speech detector");
    if (device >= 0) {
        diagnostics::log("gpu_selected index=", device);
        if (!loadModel(device)) diagnostics::log("cpu_fallback reason=gpu_initialization_failed");
    }
    if (!model && !loadModel(-1)) throw std::runtime_error("Cannot load speech model");
    diagnostics::log("models_ready backend=", gpu ? "vulkan" : "cpu", " elapsed_ms=", elapsed(start));
}

void Speech::close() {
    state.reset();
    model.reset();
    vad.reset();
    gpu = false;
}

std::string Speech::transcribe(std::vector<float> audio, const char* language) {
    const auto start = Clock::now();
    if (audio.size() < WHISPER_SAMPLE_RATE / 10 || stopping) {
        diagnostics::log("transcription_skipped reason=", stopping ? "stopped" : "recording_too_short");
        return {};
    }
    diagnostics::log("transcription_started input_ms=", audio.size() / (WHISPER_SAMPLE_RATE / 1000),
                     " language=", language, " backend=", gpu ? "vulkan" : "cpu");
    // Padding keeps the last syllable away from the decoder's end boundary.
    audio.resize(audio.size() + WHISPER_SAMPLE_RATE / 3);
    if (!whisper_vad_detect_speech(vad.get(), audio.data(), static_cast<int>(audio.size())))
        throw std::runtime_error("VAD error");
    // Require three consecutive 32 ms frames, but preserve all pauses and quiet words.
    const float* probs = whisper_vad_probs(vad.get());
    int speechFrames = 0, first = -1, last = -1;
    const int count = whisper_vad_n_probs(vad.get());
    for (int i = 0; i < count; ++i) {
        speechFrames = probs[i] >= 0.40f ? speechFrames + 1 : 0;
        if (speechFrames >= 3) {
            if (first < 0) first = i - 2;
            last = i;
        }
    }
    if (first < 0 || stopping) {
        diagnostics::log("transcription_skipped reason=", stopping ? "stopped" : "no_speech",
                         " elapsed_ms=", elapsed(start));
        return {};
    }
    if (!model && !loadModel(-1)) throw std::runtime_error("Cannot reload CPU model");
    // Retain half a second of context at either end, even for soft consonants.
    audio.resize(std::min(audio.size(), size_t(last + 17) * 512));
    audio.erase(audio.begin(), audio.begin() + std::max(0, first - 16) * 512);

    auto p = whisper_full_default_params(WHISPER_SAMPLING_BEAM_SEARCH);
    p.language = language;
    p.n_threads = std::clamp(std::thread::hardware_concurrency(), 1u, 8u);
    p.beam_search.beam_size = 4;
    p.no_context = true;
    if (audio.size() < 27 * WHISPER_SAMPLE_RATE) {
        // One encoder position covers 20 ms. Avoid processing 30 s for a short phrase.
        const int positions = static_cast<int>(audio.size()) / 320;
        p.audio_ctx = std::clamp(((positions + 100 + 63) / 64) * 64, 256, 1500);
        p.no_timestamps = true;
        p.single_segment = true;
    }
    p.translate = false;
    p.suppress_nst = true;
    p.print_progress = p.print_realtime = p.print_timestamps = false;
    p.abort_callback = [](void* data) { return static_cast<Speech*>(data)->stopping.load(); };
    p.abort_callback_user_data = this;
    const auto decode = [&] {
        if (stopping) return false;
        try {
            const int result = whisper_full_with_state(model.get(), state.get(), p, audio.data(),
                                                       static_cast<int>(audio.size()));
            if (result == 0) return true;
            diagnostics::log("whisper_failed backend=", gpu ? "vulkan" : "cpu", " result=", result);
        } catch (...) {
            diagnostics::log("whisper_exception backend=", gpu ? "vulkan" : "cpu");
        }
        return false;
    };
    diagnostics::log("decoding_started input_ms=", audio.size() / (WHISPER_SAMPLE_RATE / 1000),
                     " vad_ms=", elapsed(start), " cpu_threads=", p.n_threads, " audio_ctx=", p.audio_ctx);
    if (!decode()) {
        if (stopping) return {};
        if (!gpu) throw std::runtime_error("Whisper error");
        diagnostics::log("cpu_fallback reason=gpu_transcription_failed");
        if (!loadModel(-1) || !decode()) throw std::runtime_error("CPU transcription failed");
    }
    if (stopping) return {};

    std::string result;
    const int segments = whisper_full_n_segments_from_state(state.get());
    for (int i = 0; i < segments; ++i) {
        std::string part = whisper_full_get_segment_text_from_state(state.get(), i);
        const auto first = part.find_first_not_of(" \r\n\t");
        if (first == std::string::npos) continue;
        if (!result.empty() && std::string_view(".,!?;:").find(part[first]) == std::string_view::npos)
            result += ' ';
        result.append(part, first, part.find_last_not_of(" \r\n\t") - first + 1);
    }
    diagnostics::log("transcription_finished backend=", gpu ? "vulkan" : "cpu",
                     " elapsed_ms=", elapsed(start), " segments=", segments, " utf8_bytes=", result.size());
    return result;
}
