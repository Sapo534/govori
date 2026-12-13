# Govori

Govori is an offline push-to-talk dictation app for Windows 10/11 and Linux (Hyprland).
Hold a shortcut to record, then release it to transcribe and paste the text.

## Linux preview

The Linux build uses **GigaAM v4 E2E CTC (INT8)** for Russian and English, with Silero VAD.
It currently runs on the CPU with two ONNX Runtime threads. The Windows build still uses Whisper.

On x86-64 Linux with Hyprland 0.57+ in Lua configuration mode, PipeWire, `wl-clipboard`,
and Python 3.11–3.14 with `venv`, extract the Linux archive from
[GitHub Releases](https://github.com/Sapo534/govori/releases/tag/v1.1.0) and run these commands
from the extracted directory. The same commands work from a source checkout.

```sh
bash linux/install.sh
~/.local/share/govori-linux/govori
```

The Linux archive includes the models. The installer uses PyPI to set up a user-local virtual
environment and adds **Govori (GigaAM v4)** to the application menu. When run from a source
checkout, it also downloads approximately 238 MiB of models. No network connection is required after setup.
The shortcut defaults to **Ctrl + Alt + D**. Change it in the window and click **Apply shortcut**.
The shortcut is registered at runtime without editing Hyprland's configuration. If you reload
the compositor configuration, click **Apply shortcut** again.

Use **Hold to record** to test the microphone from the app. This button copies the transcript
without pasting it back into the app. Dictation via the global shortcut pastes with Ctrl+V only
when the original window is still active. Set `GOVORI_MIC_TARGET` to a PipeWire node name to test
with a different input without changing the system default. To test the same recognizer with a file:

```sh
~/.local/share/govori-linux/govori --transcribe phrase.wav
```

**Open logs** opens `$XDG_STATE_HOME/govori` (normally `~/.local/state/govori`).
The logs contain timings, input levels, and outcomes; they never store the audio or the transcript.

## Windows

The [Windows x64 release](https://github.com/Sapo534/govori/releases/tag/v1.2.0) uses
GigaAM v4 E2E CTC (INT8) and Silero VAD for offline Russian and English dictation.

1. Extract the **Windows x64** ZIP. Keep the `models` and `runtime` folders next to `Govori.exe`.
2. Launch `Govori.exe` and wait for **Ready for dictation**.
3. Place the cursor in a text field, for example in Notepad. Hold **Ctrl + Alt + D** and start speaking when **Listening...** appears.
4. Release the shortcut to transcribe the recording. Govori copies the text to the clipboard and pastes it with **Ctrl + V** by default.

To change the shortcut, click the button that shows the current shortcut and press the new keys.
For example, use **Ctrl + Space**, **Ctrl + Shift + D**, or **F8**. Press **Esc** to cancel the change.
Settings are saved under `HKEY_CURRENT_USER\Software\Govori`.

The archive includes Python and both models. If the engine cannot start on a fresh Windows
installation, run the included Microsoft **VC_redist.x64.exe** and restart Govori.

Click **Minimize to tray** to hide the window and keep the shortcut active. Click the tray icon to reopen it.
Closing the window exits the app. Govori processes one recording at a time. On slower CPUs, transcription can take tens of seconds.

Govori records and transcribes audio in memory without sending it over the network or saving audio files.
It shows the latest transcription until a new one replaces it or you exit. Windows manages clipboard history.

### GPU acceleration

GigaAM tries DirectML on a supported DirectX 12 GPU and falls back to the CPU. The main window
shows **Backend: DirectML (GPU + CPU)** when the provider is active, or **Backend: CPU**.
DirectML may place some operators on the CPU. The microphone and speech detector run on the CPU.

Install a current graphics driver from the GPU vendor. To compare GPU and CPU behavior, close Govori
and launch it from PowerShell with `GOVORI_CPU_ONLY=1`:

```powershell
$env:GOVORI_CPU_ONLY = '1'
.\Govori.exe
```

Remove the override with `Remove-Item Env:GOVORI_CPU_ONLY` and restart Govori to use the GPU again.

### Troubleshooting

- **No audio:** Check the default input device in Windows sound settings and allow desktop apps to access the microphone.
- **Text was copied but not pasted:** If the active window or focused control changes, Govori keeps the text on the clipboard and skips automatic paste. Some apps, including those running with elevated permissions, can block simulated keystrokes. Press **Ctrl + V** yourself or click **Copy** to copy the latest transcription again.
- **Shortcut already in use:** Choose a different shortcut.
- **Transcription errors:** Background noise, names, and numbers can affect accuracy. Review important text before sending it.

### Report a bug

Reproduce the problem and click **Open logs**. The folder is `%LOCALAPPDATA%\Govori\Logs`.
Open `govori.log` and attach the relevant excerpt to a [GitHub issue](https://github.com/Sapo534/govori/issues/new?template=bug_report.yml).
Include your steps, the Govori version, the backend shown in the window, and your GPU driver version
if applicable. For duplicate text, say whether it also appears in **Latest transcription**.

The logs are local and record timestamps, the selected backend, errors, timings, memory usage,
and clipboard/paste outcomes. They do not include audio, transcription text, clipboard contents,
or window titles. Govori does not upload logs. At 512 KiB, the current log is rotated to
`govori.previous.log`; only one previous log is kept.

## Build the Windows frontend

On Windows, use CMake 3.24+ and Visual Studio 2022 with the **Desktop development with C++** workload
and a Windows SDK:

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --target Govori --parallel 1
```

The executable is `build\Release\Govori.exe`. You can drop it into a copy of the release archive's
extracted directory to use its bundled runtime and models.

To cross-compile on Linux, install Ninja and LLVM-MinGW and add LLVM-MinGW's `bin` directory to `PATH`:

```sh
cmake -S . -B build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=mingw.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-win --target Govori
```

The executable is `build-win/Govori.exe`. To recreate the release directory, download the official
[Python 3.13.15 embeddable package](https://www.python.org/ftp/python/3.13.15/python-3.13.15-embed-amd64.zip)
and fetch the pinned Windows wheels:

```sh
python3 -m pip download --only-binary=:all: --platform win_amd64 \
  --python-version 3.13 --implementation cp --abi cp313 \
  -r windows/requirements.txt -d wheels
python3 windows/stage.py --exe build-win/Govori.exe \
  --python-zip python-3.13.15-embed-amd64.zip --wheels wheels \
  --models ~/.local/share/govori-linux/models --output Govori-Windows
```

`--models` can also point to the models folder from the Linux release archive (`linux/models`).
For redistribution, include `--llvm-license` for LLVM-MinGW builds. The official
[Microsoft Visual C++ x64 Redistributable](https://aka.ms/vc14/vc_redist.x64.exe) can be included
unmodified via `--vc-redist`.

## Legacy Whisper build

The [Windows v1.0.0 release](https://github.com/Sapo534/govori/releases/tag/v1.0.0) remains available.
To build Whisper from source, configure Windows with `-DGOVORI_WINDOWS_GIGAAM=OFF`.
To enable its experimental Vulkan backend, also set `-DGOVORI_VULKAN=ON` and use a Vulkan SDK
with `glslc` and SPIRV-Headers. The Vulkan build output is in `build\bin\Release` with Visual Studio,
or `build-win/bin` with Ninja. Keep all companion DLLs together.

CMake downloads [whisper.cpp v1.9.2](https://github.com/ggml-org/whisper.cpp/releases/tag/v1.9.2).

### Whisper models

Download these two files and place them in the directory that contains `Govori.exe`. No network connection is required at runtime.

| File | SHA-256 |
| --- | --- |
| [ggml-large-v3-turbo-q5_0.bin](https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-large-v3-turbo-q5_0.bin) | `394221709cd5ad1f40c46e6031ca61bce88931e6e088c188294c6d5a55ffa7e2` |
| [ggml-silero-v6.2.0.bin](https://huggingface.co/ggml-org/whisper-vad/resolve/main/ggml-silero-v6.2.0.bin) | `2aa269b785eeb53a82983a20501ddf7c1d9c48e33ab63a41391ac6c9f7fb6987` |

### Test Whisper transcription on Linux

The `speech-check` target tests Russian transcription and verifies that silence produces no text.
Provide a WAV file containing Russian speech; the example converts it to raw signed 16-bit mono PCM at 16 kHz.
To test GPU transcription on Linux, configure with `-DGOVORI_VULKAN=ON` and install the Vulkan development files,
`glslc`, and SPIRV-Headers. `speech-check` prints the backend used.

```sh
cmake -S . -B build-test -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-test --target speech-check
ffmpeg -i phrase.wav -ar 16000 -ac 1 -f s16le phrase.pcm
build-test/speech-check /path/to/models phrase.pcm
```

## License

Govori is licensed under the [GNU General Public License, version 3 only](LICENSE)
(`GPL-3.0-only`). [whisper.cpp](https://github.com/ggml-org/whisper.cpp/blob/v1.9.2/LICENSE)
and the [Whisper](https://github.com/openai/whisper/blob/main/LICENSE) and
[Silero VAD](https://github.com/snakers4/silero-vad/blob/master/LICENSE) models and
[GigaAM v4 ONNX weights](https://huggingface.co/istupakov/gigaam-v4-onnx) are available
under their respective MIT licenses.
