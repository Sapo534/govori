#include "speech.h"
#include <algorithm>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace {
// Use filesystem paths directly, including on MinGW with Cyrillic Windows paths.
class ModelFile {
    std::ifstream file;
public:
    whisper_model_loader loader{};
    ModelFile(const std::filesystem::path& path, size_t expected) :
        file(path, std::ios::binary | std::ios::ate) {
        if (!file || file.tellg() != static_cast<std::streamoff>(expected))
            throw std::runtime_error("Model missing or incomplete");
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

void Speech::load(const std::filesystem::path& directory) {
    ModelFile weights(directory / "ggml-large-v3-turbo-q5_0.bin", 574041195);
    ModelFile detector(directory / "ggml-silero-v6.2.0.bin", 885098);
    auto vp = whisper_vad_default_context_params();
    vp.use_gpu = false;
    vp.n_threads = 1;
    vad.reset(whisper_vad_init_with_params(&detector.loader, vp));
    auto cp = whisper_context_default_params();
    cp.use_gpu = false;
    model.reset(whisper_init_with_params(&weights.loader, cp));
    if (!model || !vad) throw std::runtime_error("Cannot load speech models");
}

std::string Speech::transcribe(std::vector<float> audio, const char* language) {
    if (audio.size() < WHISPER_SAMPLE_RATE / 10 || stopping) return {};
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
    if (first < 0 || stopping) return {};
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
    if (whisper_full(model.get(), p, audio.data(), static_cast<int>(audio.size())) != 0)
        throw std::runtime_error("Whisper error");

    std::string result;
    for (int i = 0; i < whisper_full_n_segments(model.get()); ++i) {
        std::string part = whisper_full_get_segment_text(model.get(), i);
        const auto first = part.find_first_not_of(" \r\n\t");
        if (first == std::string::npos) continue;
        if (!result.empty() && std::string_view(".,!?;:").find(part[first]) == std::string_view::npos)
            result += ' ';
        result.append(part, first, part.find_last_not_of(" \r\n\t") - first + 1);
    }
    return result;
}
