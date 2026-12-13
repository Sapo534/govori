"""Govori for Hyprland: hold a shortcut, transcribe locally, and paste."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import fcntl
import logging
from logging.handlers import RotatingFileHandler
import os
from pathlib import Path
import platform
import signal
import socket
import subprocess
import sys
import time

from PySide6.QtCore import QProcess, QSettings, QSocketNotifier, QTimer
from PySide6.QtWidgets import (
    QApplication, QCheckBox, QHBoxLayout, QLabel, QLineEdit, QPushButton,
    QPlainTextEdit, QVBoxLayout, QWidget,
)

from desktop import Shortcut, active_window, copy, paste


RECORD_LIMIT_MS = 120_000
DEFAULT_SHORTCUT = "CTRL + ALT + D"
VERSION = "1.1.0"
PROCESS_ERRORS = (RuntimeError, OSError, ValueError, subprocess.SubprocessError)


class Window(QWidget):
    def __init__(self, models, logs, sock, socket_path):
        super().__init__()
        self.sock = sock
        self.logs = logs
        self.shortcuts = Shortcut(socket_path)
        self.settings = QSettings("Govori", "Linux")
        self.phase = "loading"
        self.target = None
        self.audio = bytearray()
        self.executor = ThreadPoolExecutor(max_workers=1)
        self.future = self.executor.submit(load_engine, models)
        self.engine = None

        self.setWindowTitle("Govori")
        self.resize(490, 330)
        title = QLabel(f"<b>Govori {VERSION}</b> — GigaAM v4 · CPU")
        self.status = QLabel("Loading models…")
        self.status.setWordWrap(True)
        self.shortcut = QLineEdit(self.settings.value("shortcut", DEFAULT_SHORTCUT, type=str))
        self.apply = QPushButton("Apply shortcut")
        self.apply.clicked.connect(self.apply_shortcut)
        self.shortcut.returnPressed.connect(self.apply_shortcut)
        self.auto_paste = QCheckBox("Paste automatically into the original window")
        self.auto_paste.setChecked(self.settings.value("autoPaste", True, type=bool))
        self.auto_paste.toggled.connect(lambda checked: self.settings.setValue("autoPaste", checked))
        self.hold = QPushButton("Hold to record")
        self.hold.pressed.connect(lambda: self.start_recording(False))
        self.hold.released.connect(lambda: self.stop_recording(False))
        self.result = QPlainTextEdit()
        self.result.setReadOnly(True)
        self.copy = QPushButton("Copy")
        self.copy.clicked.connect(self.copy_result)
        open_logs = QPushButton("Open logs")
        open_logs.clicked.connect(self.open_logs)

        layout = QVBoxLayout(self)
        layout.addWidget(title)
        layout.addWidget(self.status)
        keys = QHBoxLayout()
        keys.addWidget(self.shortcut, 1)
        keys.addWidget(self.apply)
        layout.addLayout(keys)
        layout.addWidget(self.auto_paste)
        layout.addWidget(self.hold)
        layout.addWidget(QLabel("Latest transcription"))
        layout.addWidget(self.result, 1)
        footer = QHBoxLayout()
        footer.addWidget(self.copy)
        footer.addWidget(open_logs)
        footer.addStretch()
        layout.addLayout(footer)

        self.recorder = QProcess(self)
        self.recorder.readyReadStandardOutput.connect(self.collect_audio)
        self.recorder.finished.connect(self.recording_finished)
        self.recorder.errorOccurred.connect(self.recording_error)
        self.limit = QTimer(self, singleShot=True)
        self.limit.timeout.connect(lambda: self.stop_recording(self.from_shortcut))
        self.stop_timer = QTimer(self, singleShot=True)
        self.stop_timer.timeout.connect(self.recorder.kill)
        self.notifier = QSocketNotifier(sock.fileno(), QSocketNotifier.Type.Read, self)
        self.notifier.activated.connect(self.receive_shortcut)
        self.check_work = QTimer(self, interval=30)
        self.check_work.timeout.connect(self.work_finished)
        self.check_work.start()
        self.update_controls()

    def update_controls(self):
        ready = self.phase == "ready"
        self.hold.setEnabled(ready or self.phase == "recording")
        self.apply.setEnabled(ready)
        self.shortcut.setEnabled(ready)
        self.copy.setEnabled(ready and not self.result.document().isEmpty())

    def ready(self, status):
        self.phase = "ready"
        self.status.setText(status)
        self.update_controls()

    def apply_shortcut(self):
        if self.phase != "ready":
            return
        try:
            binding = self.shortcuts.apply(self.shortcut.text())
        except ValueError as error:
            self.status.setText(str(error))
        except PROCESS_ERRORS as error:
            logging.warning("shortcut_registration_failed error=%s", type(error).__name__)
            self.status.setText("Could not bind in Hyprland. You can still use Hold to record.")
        else:
            self.shortcut.setText(binding)
            self.settings.setValue("shortcut", binding)
            self.status.setText(f"Ready. Hold {binding} to dictate.")

    def receive_shortcut(self, *_):
        while True:
            try:
                data = self.sock.recv(256)
            except BlockingIOError:
                return
            action = self.shortcuts.event(data)
            if action == "press":
                self.start_recording(True)
            elif action == "release":
                self.stop_recording(True)

    def start_recording(self, from_shortcut):
        if self.phase != "ready" or self.recorder.state() != QProcess.ProcessState.NotRunning:
            return
        self.target = None
        if from_shortcut:
            try:
                self.target = active_window()
            except PROCESS_ERRORS:
                logging.warning("destination_unavailable")
        self.from_shortcut = from_shortcut
        self.phase = "recording"
        self.audio.clear()
        self.status.setText("Listening…")
        self.update_controls()
        logging.info("recording_started")
        arguments = [
            "--raw", "--rate", "16000", "--channels", "2", "--format", "s16",
            "--latency", "20ms",
        ]
        if target := os.environ.get("GOVORI_MIC_TARGET"):
            arguments.extend(("--target", target))
        self.recorder.start("pw-record", [*arguments, "-"])
        self.limit.start(RECORD_LIMIT_MS)

    def collect_audio(self):
        self.audio.extend(bytes(self.recorder.readAllStandardOutput()))

    def stop_recording(self, from_shortcut):
        if self.phase != "recording" or self.from_shortcut != from_shortcut:
            return
        self.limit.stop()
        self.phase = "finishing"
        self.status.setText("Stopping microphone…")
        self.update_controls()
        self.recorder.terminate()
        self.stop_timer.start(1500)

    def recording_error(self, error):
        if error == QProcess.ProcessError.FailedToStart:
            self.limit.stop()
            self.audio.clear()
            logging.error("recorder_start_failed")
            self.ready("Could not start pw-record. Check PipeWire.")

    def recording_finished(self, code, _):
        self.limit.stop()
        self.stop_timer.stop()
        self.collect_audio()
        stop_requested = self.phase in ("finishing", "closing")
        logging.info("recording_finished bytes=%d requested_stop=%s exit_code=%d",
                     len(self.audio), stop_requested, code)
        self.recorder.readAllStandardError()
        if self.phase == "closing":
            return
        if self.phase != "finishing" or not self.audio:
            self.audio.clear()
            self.ready("No microphone audio received. Check the default input device.")
            return
        self.phase = "transcribing"
        self.status.setText("Transcribing…")
        self.future = self.executor.submit(self.engine.recognize_recording, bytes(self.audio))
        self.audio.clear()

    def work_finished(self):
        if self.future is None or not self.future.done():
            return
        future, self.future = self.future, None
        try:
            result = future.result()
        except Exception as error:
            logging.error("worker_failed phase=%s error=%s", self.phase, type(error).__name__)
            if self.phase == "loading":
                self.phase = "failed"
                self.status.setText("Could not load GigaAM v4. See the diagnostic log.")
                self.update_controls()
            else:
                self.ready("Transcription failed. See the diagnostic log.")
            return
        if self.phase == "loading":
            self.engine = result
            self.ready("Ready for dictation.")
            self.apply_shortcut()
        else:
            text, outcome = result
            if text:
                self.result.setPlainText(text)
                self.deliver(text)
            else:
                messages = {
                    "too_short": "Recording too short. Hold the shortcut while speaking.",
                    "input_too_quiet": "Microphone signal is too quiet. Check the input device.",
                    "no_speech": "Audio received, but no speech detected.",
                }
                self.ready(messages[outcome])

    def deliver(self, text):
        try:
            copy(text)
        except PROCESS_ERRORS:
            logging.warning("clipboard_copy_failed")
            self.ready("Clipboard unavailable. The text is shown below.")
            return
        logging.info("clipboard_copied")
        if not self.auto_paste.isChecked() or not self.target:
            logging.info("paste_skipped reason=%s", "disabled" if not self.auto_paste.isChecked() else "no_target")
            self.ready("Copied to the clipboard.")
            return
        QTimer.singleShot(80, lambda: self.paste_result(text))

    def paste_result(self, text):
        if self.phase == "closing":
            return
        try:
            result = paste(self.target, text)
        except PROCESS_ERRORS:
            result = "error"
        logging.info("paste_finished result=%s", result)
        self.ready("Pasted." if result == "sent" else "Text copied. Press Ctrl+V to paste.")

    def copy_result(self):
        try:
            copy(self.result.toPlainText())
            self.status.setText("Copied to the clipboard.")
        except PROCESS_ERRORS:
            logging.warning("clipboard_manual_copy_failed")
            self.status.setText("Could not copy to the clipboard.")

    def open_logs(self):
        try:
            subprocess.Popen(["xdg-open", str(self.logs)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        except OSError:
            self.status.setText("Could not open the log folder.")

    def closeEvent(self, event):
        self.phase = "closing"
        self.notifier.setEnabled(False)
        self.check_work.stop()
        self.shortcuts.close()
        if self.recorder.state() != QProcess.ProcessState.NotRunning:
            self.recorder.kill()
            self.recorder.waitForFinished(1500)
        self.executor.shutdown(wait=False, cancel_futures=True)
        logging.info("session_ended")
        event.accept()


def load_engine(models):
    shared = Path(__file__).resolve().parent.parent / "gigaam"
    if shared.is_dir():
        sys.path.insert(0, str(shared))
    from engine import Speech
    return Speech(models)


def main():
    data = Path(os.environ.get("XDG_DATA_HOME", Path.home() / ".local/share")) / "govori-linux"
    state = Path(os.environ.get("XDG_STATE_HOME", Path.home() / ".local/state")) / "govori"
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", action="version", version=f"Govori {VERSION}")
    parser.add_argument("--models", type=Path, default=data / "models")
    parser.add_argument("--transcribe", metavar="WAV", type=Path, help="Transcribe a WAV file and exit.")
    args = parser.parse_args()
    state.mkdir(parents=True, exist_ok=True, mode=0o700)
    handler = RotatingFileHandler(state / "govori.log", maxBytes=512 * 1024, backupCount=1, encoding="utf-8")
    logging.basicConfig(level=logging.INFO, handlers=[handler], format="%(asctime)sZ %(levelname)s %(message)s")
    logging.Formatter.converter = time.gmtime
    os.environ["OPENBLAS_NUM_THREADS"] = "1"
    os.environ["OMP_NUM_THREADS"] = "1"
    logging.info("session_started app_version=%s platform=linux arch=%s kernel=%s",
                 VERSION, platform.machine(), platform.release())
    if args.transcribe:
        print(load_engine(args.models).recognize_file(args.transcribe))
        return 0

    runtime = Path(os.environ["XDG_RUNTIME_DIR"]) / "govori-linux"
    runtime.mkdir(mode=0o700, exist_ok=True)
    with (runtime / "instance.lock").open("a") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            print("Govori is already running.", file=sys.stderr)
            return 1
        path = runtime / "shortcut.sock"
        path.unlink(missing_ok=True)
        with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as sock:
            sock.bind(str(path))
            sock.setblocking(False)
            app = QApplication(sys.argv[:1])
            app.setDesktopFileName("govori-linux")
            window = Window(args.models, state, sock, path)
            signal.signal(signal.SIGTERM, lambda *_: window.close())
            signal.signal(signal.SIGINT, lambda *_: window.close())
            window.show()
            try:
                return app.exec()
            finally:
                path.unlink(missing_ok=True)


if __name__ == "__main__":
    sys.exit(main())
