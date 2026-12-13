#pragma once
#include <windows.h>
#include <mmsystem.h>
#include <array>
#include <vector>

class Microphone {
public:
    ~Microphone();
    bool start();
    bool collect();
    std::vector<float> finish();

private:
    struct Buffer {
        WAVEHDR header{};
        short pcm[3200]{};
    };
    HWAVEIN device{};
    std::array<Buffer, 32> queue{};
    size_t head{};
    WORD channels{};
    std::vector<float> samples;
    void append(const Buffer& buffer);
    void close();
};
