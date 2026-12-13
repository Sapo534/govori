# Govori — agent handoff

## Project and release state

Govori is a GPL-3.0-only, offline push-to-talk dictation app. Hold a configurable
global shortcut to capture audio, then release it to transcribe. The result is
copied to the clipboard. Automatic paste checks the original window on both
platforms and the focused control on Windows. The default shortcut is
**Ctrl + Alt + D**. The UI, code comments, and project documentation are in
English; dictation supports Russian and English.

The public repository is [Sapo534/govori](https://github.com/Sapo534/govori).
At this handoff, `main` and the `v1.2.0` tag point to `6c11f16`.

| Published release | Platform and engine |
| --- | --- |
| [v1.2.0](https://github.com/Sapo534/govori/releases/tag/v1.2.0) | Windows 10/11 x64, GigaAM v4; portable ZIP with models, Python runtime, and Microsoft VC++ redistributable installer |
| [v1.1.0](https://github.com/Sapo534/govori/releases/tag/v1.1.0) | Linux x64, Hyprland 0.57+ in Lua mode, GigaAM v4 on CPU; archive includes models, installer fetches Python dependencies once |
| [v1.0.0](https://github.com/Sapo534/govori/releases/tag/v1.0.0) | Legacy Windows x64, Whisper large-v3-turbo on CPU |

Use the platform-specific release links: GitHub's “latest” release is Windows.
The sentence in the Linux section of `README.md` saying Windows still uses
Whisper is stale; the Windows section correctly describes v1.2.0.

## Where to work

- `gigaam/engine.py` is the shared GigaAM v4 E2E CTC INT8 and Silero VAD engine.
  The desktop path consumes 16 kHz, signed 16-bit, interleaved stereo PCM, tries
  the channels separately to avoid phase cancellation, and applies bounded
  gain to weak input. It distinguishes short input, a weak signal, and audio
  without detected speech. Preserve those distinctions when tuning detection.
- `main.cpp`, `govori.rc`, and `microphone.cpp` implement Windows UI, clipboard,
  hotkey handling, and WinMM capture. Capture falls back to mono if stereo is
  unavailable. `windows/speech.cpp` keeps a Python worker alive and sends PCM
  over anonymous pipes. `windows/worker.py` owns the framed protocol and relays
  structured diagnostics separately from the transcript.
- `linux/govori.py` is the PySide6 UI and PipeWire recorder. `linux/desktop.py`
  manages temporary Hyprland Lua bindings and Wayland copy/paste. Keep support
  for releasing a modifier before the main key. The bindings do not edit the
  user's compositor config; a config reload requires **Apply shortcut** again.
- `speech.cpp` at the repository root and `speech-check` use legacy Whisper.
  The default Windows CMake target no longer needs Whisper or Vulkan.
  `GOVORI_WINDOWS_GIGAAM=OFF` selects the legacy Windows path;
  `GOVORI_VULKAN=ON` applies only to Whisper.

## Build and verify

- **Linux:** Run `bash linux/install.sh`. The default launcher is
  `~/.local/share/govori-linux/govori`; `--transcribe phrase.wav` tests the real
  engine without the desktop. `GOVORI_MIC_TARGET` selects a PipeWire node for an
  isolated capture test without changing the system default.
- **Windows:** Follow [the build and staging commands](README.md#build-the-windows-frontend).
  Cross-compile with LLVM-MinGW and Ninja, then use `windows/stage.py` with the
  official Python 3.13.15 embeddable x64 ZIP, the pinned Windows wheels from
  `windows/requirements.txt`, and the verified GigaAM/Silero model files. Keep
  `Govori.exe`, `runtime/`, and `models/` together. The release ZIP includes the
  app and third-party license notices and Microsoft's original `VC_redist.x64.exe`.
- **Regression checks:** Use known speech, silence, a short phrase, low input,
  and opposite-polarity stereo. For the desktop, check one press/release gives
  one transcription and one paste, and switching focus leaves the result on
  the clipboard without pasting. Use synthetic speech and a virtual input when
  possible; keep captured audio and test output outside the repository.

Linux has been tested on Hyprland 0.57.2: hotkey, modifier-first release,
PipeWire, GigaAM transcription, and delivery of Ctrl+V to a Wayland test window.
The Windows v1.2.0 build was tested through Wine end to end: hotkey, stereo
capture from a virtual input, CPU transcription, and one paste into Notepad.
Wine also exercised automatic DirectML-to-CPU fallback. A 7–8 second synthetic
Russian sample took roughly 1 second to transcribe after the models loaded.
Actual DirectML inference, microphone permissions and input routing on native
Windows, and fresh Windows startup with the VC++ redistributable are still
worth validating.

**Build resource constraint:** The legacy Vulkan cross-build previously froze
the host and the kernel OOM killer killed `clang` at about 3.3 GiB resident
memory. Prefer the normal GigaAM build, use one build job on this host, and
avoid rebuilding legacy Vulkan locally without adequate memory.

## Diagnostics and publishing

- **Open logs:** Windows uses `%LOCALAPPDATA%\Govori\Logs\govori.log`; Linux uses
  `${XDG_STATE_HOME:-$HOME/.local/state}/govori/govori.log`. Both keep one
  rotated file at about 512 KiB. Never log audio, transcript text, clipboard
  contents, or window titles.
- For “nothing recognized,” inspect `recording_finished`, `microphone_level`,
  `speech_channel`, and `transcription_skipped` before changing the model.
  For double output, compare **Latest transcription** to the target text and
  inspect the paste events. For Windows GPU reports, note the backend label and
  compare with `GOVORI_CPU_ONLY=1`. Reports can use the existing
  [GitHub issue template](https://github.com/Sapo534/govori/issues/new?template=bug_report.yml).
- Keep archives, model weights, runtime binaries, and diagnostics out of Git.
  For a requested release: push the intended commit/tag, build from that
  source, create a draft with the platform archive and `SHA256SUMS.txt`,
  verify the uploaded asset sizes and SHA-256 digests, then publish. Check
  GitHub CLI authentication before starting; ask for device authorization if
  it is unavailable. Never record authorization codes or credentials in files.
