"""Local GigaAM v4 transcription for the Linux desktop app."""

import logging
import math
from pathlib import Path
from resource import RUSAGE_SELF, getrusage
from time import perf_counter

import numpy as np
import onnx_asr
import onnxruntime as ort


SAMPLE_RATE = 16_000
CHANNELS = 2
FRAME_BYTES = CHANNELS * 2
MIN_PEAK = 16 / 32768


def dbfs(level):
    return round(20 * math.log10(max(level, 1e-6)), 1)


class Speech:
    def __init__(self, models: Path):
        started = perf_counter()
        options = ort.SessionOptions()
        options.intra_op_num_threads = 2
        options.inter_op_num_threads = 1
        options.enable_mem_pattern = False
        runtime = dict(providers=["CPUExecutionProvider"], sess_options=options)
        asr = onnx_asr.load_model("gigaam-v4-e2e-ctc", models, quantization="int8", **runtime)
        vad = onnx_asr.load_vad("silero-vad", models / "silero", **runtime)
        self.model = asr.with_vad(
            vad, threshold=0.38, min_speech_duration_ms=96, min_silence_duration_ms=220,
            max_speech_duration_s=20, speech_pad_ms=180,
        )
        logging.info("models_ready model=gigaam-v4-e2e-ctc precision=int8 backend=cpu load_ms=%d",
                     (perf_counter() - started) * 1000)

    def recognize_file(self, audio: Path) -> str:
        started = perf_counter()
        logging.info("transcription_started source=wav")
        return self._recognize(audio, started)

    def recognize_recording(self, audio: bytes) -> tuple[str, str]:
        started = perf_counter()
        frames = len(audio) // FRAME_BYTES
        if frames < SAMPLE_RATE // 10:
            logging.info("transcription_skipped reason=too_short input_ms=%d", frames * 1000 // SAMPLE_RATE)
            return "", "too_short"
        pcm = np.frombuffer(audio, dtype="<i2", count=frames * CHANNELS).reshape(frames, CHANNELS)
        channels = pcm.astype(np.float32) / 32768
        channels -= channels.mean(axis=0)
        peak = np.max(np.abs(channels), axis=0)
        rms = np.sqrt(np.mean(channels * channels, axis=0))
        logging.info("transcription_started input_ms=%d channels=%d", frames * 1000 // SAMPLE_RATE, CHANNELS)
        for i in range(CHANNELS):
            logging.info("microphone_level channel=%d peak_dbfs=%.1f rms_dbfs=%.1f", i + 1, dbfs(peak[i]), dbfs(rms[i]))

        # A mono mix can cancel speech if the hardware channels have opposite polarity.
        attempted = 0
        for i in np.argsort(-rms):
            if peak[i] < MIN_PEAK:
                continue
            gain = min(16, max(1, 0.06 / rms[i]), max(1, 0.90 / peak[i]))
            logging.info("speech_channel channel=%d gain_db=%.1f", i + 1, dbfs(gain))
            # Give the speech detector time to flush the last word, without recording past release.
            waveform = np.pad(channels[:, i] * gain, (0, SAMPLE_RATE // 4))
            text = self._recognize(waveform, started)
            if text:
                return text, "ok"
            attempted += 1
            if i == 0 and np.array_equal(pcm[:, 0], pcm[:, 1]):
                break

        reason = "no_speech" if attempted else "input_too_quiet"
        logging.info("transcription_skipped reason=%s", reason)
        return "", reason

    def _recognize(self, waveform, started) -> str:
        parts = [segment.text.strip() for segment in self.model.recognize(waveform, batch_size=1)]
        text = " ".join(part for part in parts if part)
        logging.info("transcription_finished elapsed_ms=%d segments=%d characters=%d peak_rss_kib=%d",
                     (perf_counter() - started) * 1000, len(parts), len(text), getrusage(RUSAGE_SELF).ru_maxrss)
        return text
