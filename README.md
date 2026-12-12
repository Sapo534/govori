# Govori

Govori is an offline push-to-talk dictation app for Windows 10/11 and Linux (Hyprland).
Hold a shortcut to record, then release it to transcribe and paste the text.

## Linux preview

The Linux build uses **GigaAM v4 E2E CTC (INT8)** for Russian and English, with Silero VAD.
It currently runs on the CPU with two ONNX Runtime threads. The Windows build still uses Whisper.

On x86-64 Linux with Hyprland 0.57+ in Lua configuration mode, PipeWire, `wl-clipboard`,
and Python 3.11–3.14 with `venv`, extract the Linux archive from
[GitHub Releases](https://github.com/Sapo534/govori/releases/latest) and run these commands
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

The [Windows x64 release](https://github.com/Sapo534/govori/releases/tag/v1.0.0) uses Whisper
large-v3-turbo and Silero VAD. Russian is the default; English and automatic detection are also available.
It requires a CPU with AVX2, BMI2, FMA, and F16C.

1. Extract the **Windows x64** ZIP. Both models are included. If you [build from source](#build-from-source), download [both models](#models) separately.
2. Launch `Govori.exe` and wait for **Ready for dictation**.
3. Place the cursor in a text field, for example in Notepad. Hold **Ctrl + Alt + D** and start speaking when **Listening...** appears.
4. Release the shortcut to transcribe the recording. Govori copies the text to the clipboard and pastes it with **Ctrl + V** by default.

To change the shortcut, click the button that shows the current shortcut and press the new keys.
For example, use **Ctrl + Space**, **Ctrl + Shift + D**, or **F8**. Press **Esc** to cancel the change.
Settings are saved under `HKEY_CURRENT_USER\Software\Govori`.

Click **Minimize to tray** to hide the window and keep the shortcut active. Click the tray icon to reopen it.
Closing the window exits the app. Govori processes one recording at a time. On slower CPUs, transcription can take tens of seconds.

Govori records and transcribes audio in memory without sending it over the network or saving audio files.
It shows the latest transcription until a new one replaces it or you exit. Windows manages clipboard history.

### GPU acceleration

The Windows Vulkan backend is available from source and has not been validated on native Windows.
GPU-enabled builds prefer a discrete GPU when one is available. The
main window shows **Backend: Vulkan GPU** or **Backend: CPU**. Govori falls back to the CPU
if the Vulkan driver or optional backend DLL is missing, no compatible GPU is found, or GPU
transcription fails. The microphone and speech detector still run on the CPU.

Install a current Vulkan-capable graphics driver. To compare GPU and CPU behavior, close Govori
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

In Windows builds from source, reproduce the problem and click **Open logs**. The folder is `%LOCALAPPDATA%\Govori\Logs`.
Open `govori.log` and attach the relevant excerpt to a [GitHub issue](https://github.com/Sapo534/govori/issues/new?template=bug_report.yml).
Include your steps, the Govori version, the backend shown in the window, and your GPU driver version
if applicable. For duplicate text, say whether it also appears in **Latest transcription**.

The logs are local and record timestamps, the selected backend, errors, timings, memory usage,
and clipboard/paste outcomes. They do not include audio, transcription text, clipboard contents,
or window titles. Govori does not upload logs. At 512 KiB, the current log is rotated to
`govori.previous.log`; only one previous log is kept.

## Build from source

On Windows, use CMake 3.24+ and Visual Studio 2022 with the **Desktop development with C++** workload
and a Windows SDK. For the default GPU build, also install the [Vulkan SDK](https://vulkan.lunarg.com/sdk/home)
with `glslc` and SPIRV-Headers, then open a new terminal so `VULKAN_SDK` is set.
Building the Vulkan shaders can require several gigabytes of RAM. Use a single build job on a
memory-constrained machine.

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --target Govori --parallel 1
```

The executable and companion DLLs are in `build\bin\Release`. Keep them together.
To build without Vulkan or the Vulkan SDK, configure with `-DGOVORI_VULKAN=OFF`. That CPU-only
build places the executable in `build\Release`.

To cross-compile a CPU-only build on Linux, install Ninja and LLVM-MinGW and add LLVM-MinGW's `bin`
directory to `PATH`:

```sh
cmake -S . -B build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=mingw.cmake -DCMAKE_BUILD_TYPE=Release -DGOVORI_VULKAN=OFF
cmake --build build-win --target Govori
```

The executable is `build-win/Govori.exe`. To cross-compile with Vulkan, set `-DGOVORI_VULKAN=ON`
and point CMake at the target Vulkan headers and x64 import library (`Vulkan_INCLUDE_DIR` and
`Vulkan_LIBRARY`), the host `glslc` (`Vulkan_GLSLC_EXECUTABLE`), and the SPIRV-Headers CMake package
(`SPIRV-Headers_DIR`). The GPU build output is in `build-win/bin`.

CMake downloads [whisper.cpp v1.9.2](https://github.com/ggml-org/whisper.cpp/releases/tag/v1.9.2).

## Models

Download these two files and place them in the directory that contains `Govori.exe`. No network connection is required at runtime.

| File | SHA-256 |
| --- | --- |
| [ggml-large-v3-turbo-q5_0.bin](https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-large-v3-turbo-q5_0.bin) | `394221709cd5ad1f40c46e6031ca61bce88931e6e088c188294c6d5a55ffa7e2` |
| [ggml-silero-v6.2.0.bin](https://huggingface.co/ggml-org/whisper-vad/resolve/main/ggml-silero-v6.2.0.bin) | `2aa269b785eeb53a82983a20501ddf7c1d9c48e33ab63a41391ac6c9f7fb6987` |

## Test transcription on Linux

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
