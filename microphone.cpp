#include "microphone.h"
#include "diagnostics.h"
#include <utility>

Microphone::~Microphone() { close(); }

bool Microphone::start() {
    WAVEFORMATEX format{WAVE_FORMAT_PCM, 1, 16000, 32000, 2, 16, 0};
    MMRESULT open = MMSYSERR_NOERROR;
#ifdef GOVORI_GIGAAM
    format.nChannels = 2;
    format.nBlockAlign = 4;
    format.nAvgBytesPerSec = 64000;
    open = waveInOpen(&device, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL);
    if (open) {
        diagnostics::log("microphone_stereo_unavailable winmm_result=", open);
        format.nChannels = 1;
        format.nBlockAlign = 2;
        format.nAvgBytesPerSec = 32000;
    }
#endif
    if (format.nChannels == 1) open = waveInOpen(&device, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL);
    if (const auto error = open) {
        diagnostics::log("microphone_error operation=open winmm_result=", error);
        return false;
    }
    channels = format.nChannels;
    diagnostics::log("microphone_ready channels=", channels, " rate=16000");
    head = 0;
    samples.clear();
    for (auto& buffer : queue) {
        auto& h = buffer.header;
        h = {};
        h.lpData = reinterpret_cast<char*>(buffer.pcm);
        h.dwBufferLength = 1600 * format.nBlockAlign;
        auto error = waveInPrepareHeader(device, &h, sizeof(h));
        if (!error) error = waveInAddBuffer(device, &h, sizeof(h));
        if (error) {
            diagnostics::log("microphone_error operation=queue_initial_buffer winmm_result=", error);
            close();
            return false;
        }
    }
    if (const auto error = waveInStart(device)) {
        diagnostics::log("microphone_error operation=start winmm_result=", error);
        close();
        return false;
    }
    return true;
}

void Microphone::append(const Buffer& buffer) {
    for (size_t i = 0; i < buffer.header.dwBytesRecorded / sizeof(short); ++i) {
        const auto sample = buffer.pcm[i] / 32768.f;
        samples.push_back(sample);
#ifdef GOVORI_GIGAAM
        if (channels == 1) samples.push_back(sample);
#endif
    }
}

bool Microphone::collect() {
    // WinMM fills queued buffers in submission order.
    while (queue[head].header.dwFlags & WHDR_DONE) {
        auto& buffer = queue[head];
        append(buffer);
        buffer.header.dwBytesRecorded = 0;
        if (const auto error = waveInAddBuffer(device, &buffer.header, sizeof(WAVEHDR))) {
            diagnostics::log("microphone_error operation=requeue_buffer winmm_result=", error);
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
        diagnostics::log("microphone_error operation=reset winmm_result=", error);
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
