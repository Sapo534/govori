# Govori

Govori is an offline push-to-talk dictation app for Windows 10/11 x64.
It uses Whisper large-v3-turbo for transcription and Silero VAD to detect speech.
Russian is the default speech language; English and automatic language detection are also available.
The build requires a CPU with AVX2, BMI2, FMA, and F16C.

## Run Govori

1. Download the **Windows x64** ZIP from [GitHub Releases](https://github.com/Sapo534/govori/releases/latest) and extract it. Both models are included. If you [build from source](#build-from-source), download [both models](#models) separately.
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

### Troubleshooting

- **No audio:** Check the default input device in Windows sound settings and allow desktop apps to access the microphone.
- **Text was copied but not pasted:** If the active window or focused control changes, Govori keeps the text on the clipboard and skips automatic paste. Some apps, including those running with elevated permissions, can block simulated keystrokes. Press **Ctrl + V** yourself or click **Copy** to copy the latest transcription again.
- **Shortcut already in use:** Choose a different shortcut.
- **Transcription errors:** Background noise, names, and numbers can affect accuracy. Review important text before sending it.

## Build from source

On Windows, use CMake 3.24+ and Visual Studio 2022 with the **Desktop development with C++** workload and a Windows SDK:

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --target Govori
```

The executable is `build\Release\Govori.exe`.

To cross-compile on Linux, install Ninja and LLVM-MinGW and add LLVM-MinGW's `bin` directory to `PATH`:

```sh
cmake -S . -B build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=mingw.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-win --target Govori
```

The executable is `build-win/Govori.exe`. CMake downloads [whisper.cpp v1.9.2](https://github.com/ggml-org/whisper.cpp/releases/tag/v1.9.2).

## Models

Download these two files and place them in the directory that contains `Govori.exe`. No network connection is required at runtime.

| File | SHA-256 |
| --- | --- |
| [ggml-large-v3-turbo-q5_0.bin](https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-large-v3-turbo-q5_0.bin) | `394221709cd5ad1f40c46e6031ca61bce88931e6e088c188294c6d5a55ffa7e2` |
| [ggml-silero-v6.2.0.bin](https://huggingface.co/ggml-org/whisper-vad/resolve/main/ggml-silero-v6.2.0.bin) | `2aa269b785eeb53a82983a20501ddf7c1d9c48e33ab63a41391ac6c9f7fb6987` |

## Test transcription on Linux

The `speech-check` target tests Russian transcription and verifies that silence produces no text.
Provide a WAV file containing Russian speech; the example converts it to raw signed 16-bit mono PCM at 16 kHz.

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
[Silero VAD](https://github.com/snakers4/silero-vad/blob/master/LICENSE) models are available
under their respective MIT licenses.
