"""Private binary protocol between the Windows frontend and GigaAM."""

import logging
import os
from pathlib import Path
import struct
import sys


SIZE = struct.Struct("<I")
MAX_AUDIO = 125 * 16_000 * 2 * 2


def main():
    # Keep a dedicated stdout handle for IPC; third-party output cannot corrupt messages.
    with os.fdopen(os.dup(sys.stdout.fileno()), "wb", buffering=0) as protocol:
        os.dup2(sys.stderr.fileno(), sys.stdout.fileno())

        def send(payload):
            protocol.write(SIZE.pack(len(payload)) + payload)

        class Diagnostics(logging.Handler):
            def emit(self, record):
                send(b"L" + self.format(record).encode("utf-8"))

        logger = logging.getLogger("govori")
        logger.addHandler(Diagnostics())
        logger.setLevel(logging.INFO)
        os.environ["OPENBLAS_NUM_THREADS"] = "1"
        os.environ["OMP_NUM_THREADS"] = "1"
        try:
            from engine import Speech
            speech = Speech(Path(sys.argv[1]), prefer_gpu=sys.argv[2] == "auto")
        except Exception as error:
            logger.error("gigaam_start_failed error=%s", type(error).__name__)
            send(b"E")
            return 1

        send(b"R1" if speech.using_gpu else b"R0")
        source = sys.stdin.buffer
        while header := source.read(SIZE.size):
            if len(header) != SIZE.size:
                return 1
            length = SIZE.unpack(header)[0]
            if not length or length > MAX_AUDIO or length % 4:
                return 1
            audio = source.read(length)
            if len(audio) != length:
                return 1
            try:
                text, outcome = speech.recognize_recording(audio)
                status = {"ok": b"T", "no_speech": b"N", "too_short": b"S", "input_too_quiet": b"Q"}
                backend = b"1" if speech.using_gpu else b"0"
                send(status[outcome] + backend + text.encode("utf-8"))
            except Exception as error:
                logger.error("gigaam_transcription_failed error=%s", type(error).__name__)
                send(b"E")
        return 0


if __name__ == "__main__":
    sys.exit(main())
