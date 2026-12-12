#include "speech.h"
#include <fstream>
#include <iostream>

// Smoke test with raw signed 16-bit mono, 16 kHz, little endian.
int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "usage: speech-check MODEL_DIR RUSSIAN_SPEECH.pcm\n";
        return 1;
    }
    Speech engine;
    engine.load(argv[1]);
    std::cerr << "Transcription backend: " << (engine.usingGpu() ? "Vulkan GPU" : "CPU") << '\n';
    std::ifstream input(argv[2], std::ios::binary);
    std::vector<float> samples;
    int16_t value;
    while (input.read(reinterpret_cast<char*>(&value), sizeof(value)))
        samples.push_back(value / 32768.f);
    if (samples.empty()) return 2;
    const auto text = engine.transcribe(std::move(samples), "ru");
    std::cout << text << '\n';
    if (text.empty()) return 3;
    if (!engine.transcribe(std::vector<float>(32000), "ru").empty()) return 4;
}
