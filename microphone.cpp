#include "microphone.h"
#include <utility>

Microphone::~Microphone() { close(); }

bool Microphone::start() {
    const WAVEFORMATEX format{WAVE_FORMAT_PCM, 1, 16000, 32000, 2, 16, 0};
    if (waveInOpen(&device, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR)
        return false;
    head = 0;
    samples.clear();
    for (auto& buffer : queue) {
        auto& h = buffer.header;
        h = {};
        h.lpData = reinterpret_cast<char*>(buffer.pcm);
        h.dwBufferLength = sizeof(buffer.pcm);
        if (waveInPrepareHeader(device, &h, sizeof(h)) || waveInAddBuffer(device, &h, sizeof(h))) {
            close();
            return false;
        }
    }
    if (waveInStart(device)) {
        close();
        return false;
    }
    return true;
}

void Microphone::append(const Buffer& buffer) {
    for (size_t i = 0; i < buffer.header.dwBytesRecorded / sizeof(short); ++i)
        samples.push_back(buffer.pcm[i] / 32768.f);
}

bool Microphone::collect() {
    // WinMM fills queued buffers in submission order.
    while (queue[head].header.dwFlags & WHDR_DONE) {
        auto& buffer = queue[head];
        append(buffer);
        buffer.header.dwBytesRecorded = 0;
        if (waveInAddBuffer(device, &buffer.header, sizeof(WAVEHDR))) {
            close();
            return false;
        }
        head = (head + 1) % queue.size();
    }
    return true;
}

std::vector<float> Microphone::finish() {
    // Reset also returns the last, partially filled buffer.
    const auto error = waveInReset(device);
    if (!error) {
        for (size_t i = 0; i < queue.size(); ++i)
            append(queue[(head + i) % queue.size()]);
    } else {
        samples.clear();
    }
    close();
    return std::move(samples);
}

void Microphone::close() {
    if (!device) return;
    waveInReset(device);
    for (auto& buffer : queue) {
        if (buffer.header.dwFlags & WHDR_PREPARED)
            waveInUnprepareHeader(device, &buffer.header, sizeof(WAVEHDR));
    }
    waveInClose(device);
    device = nullptr;
}
