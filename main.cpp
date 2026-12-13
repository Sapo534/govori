#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <intrin.h>
#include <psapi.h>
#include "diagnostics.h"
#include "resource.h"
#include "microphone.h"
#include "speech.h"
#include <cstring>
#include <thread>

namespace {
constexpr UINT WM_DONE = WM_APP + 1, WM_TRAY = WM_APP + 2;
constexpr UINT TICK = 1, HIDE = 2;
constexpr wchar_t registry[] = L"Software\\Govori";
constexpr const char* languages[] = {"ru", "auto", "en"};
constexpr auto hint = L"Place the cursor in a text field. Hold the shortcut while speaking, then release it to transcribe.";

std::filesystem::path initializeDiagnostics() {
    PWSTR localData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localData))) return {};
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> owner(localData, CoTaskMemFree);
    try {
        auto directory = std::filesystem::path(localData) / "Govori" / "Logs";
        return diagnostics::open(directory / "govori.log") ? directory : std::filesystem::path{};
    } catch (...) {
        return {};
    }
}

DWORD setting(const wchar_t* name, DWORD fallback) {
    DWORD value, bytes = sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER, registry, name, RRF_RT_REG_DWORD,
                        nullptr, &value, &bytes) == ERROR_SUCCESS ? value : fallback;
}

void save(const wchar_t* name, DWORD value) {
    RegSetKeyValueW(HKEY_CURRENT_USER, registry, name, REG_DWORD, &value, sizeof(value));
}

bool down(int key) { return (GetAsyncKeyState(key) & 0x8000) != 0; }

UINT modifiers() {
    return (down(VK_CONTROL) ? MOD_CONTROL : 0) | (down(VK_SHIFT) ? MOD_SHIFT : 0)
        | (down(VK_MENU) ? MOD_ALT : 0) | (down(VK_LWIN) || down(VK_RWIN) ? MOD_WIN : 0);
}

std::wstring keyName(DWORD shortcut) {
    std::wstring label;
    const auto mods = HIWORD(shortcut);
    if (mods & MOD_CONTROL) label += L"Ctrl + ";
    if (mods & MOD_ALT) label += L"Alt + ";
    if (mods & MOD_SHIFT) label += L"Shift + ";
    if (mods & MOD_WIN) label += L"Win + ";
    const auto key = LOWORD(shortcut);
    if (key == VK_SPACE) return label + L"Space";
    if (key >= VK_F1 && key <= VK_F24) return label + L"F" + std::to_wstring(key - VK_F1 + 1);
    return label + static_cast<wchar_t>(key);
}

bool valid(DWORD shortcut) {
    const UINT key = LOWORD(shortcut), mods = HIWORD(shortcut);
    if (mods & ~(MOD_SHIFT | MOD_ALT | MOD_CONTROL | MOD_WIN)) return false;
    if (key >= VK_F1 && key <= VK_F24) return key != VK_F12;
    if (mods == MOD_CONTROL && key == 'V') return false;
    return (mods & (MOD_CONTROL | MOD_ALT | MOD_WIN)) &&
        (key == VK_SPACE || (key >= '0' && key <= '9') || (key >= 'A' && key <= 'Z'));
}

struct Destination {
    HWND window{}, focus{};
    static Destination current() {
        HWND active = GetForegroundWindow();
        GUITHREADINFO info{sizeof(info)};
        if (active) GetGUIThreadInfo(GetWindowThreadProcessId(active, nullptr), &info);
        return {active, info.hwndFocus};
    }
    bool matches() const {
        const auto now = current();
        return window && window == now.window && focus == now.focus;
    }
};

bool copyText(HWND owner, const std::wstring& text) {
    const auto bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL data = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!data) return false;
    void* memory = GlobalLock(data);
    if (!memory) {
        GlobalFree(data);
        return false;
    }
    std::memcpy(memory, text.c_str(), bytes);
    GlobalUnlock(data);
    bool copied = false;
    if (OpenClipboard(owner)) {
        copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, data);
        CloseClipboard();
    }
    if (!copied) GlobalFree(data);
    return copied;
}

bool paste() {
    INPUT keys[4]{};
    for (auto& k : keys) k.type = INPUT_KEYBOARD;
    keys[0].ki.wVk = keys[3].ki.wVk = VK_CONTROL;
    keys[1].ki.wVk = keys[2].ki.wVk = 'V';
    keys[2].ki.dwFlags = keys[3].ki.dwFlags = KEYEVENTF_KEYUP;
    const auto sent = SendInput(4, keys, sizeof(INPUT));
    const auto error = sent == 4 ? ERROR_SUCCESS : GetLastError();
    diagnostics::log("paste_input sent=", sent, " requested=4 win32_error=", error);
    return sent == 4;
}

std::wstring unicode(const std::string& text) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (!n) return {};
    std::wstring out(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, out.data(), n);
    out.pop_back();
    return out;
}

LRESULT CALLBACK indicatorProc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(window, &ps);
        RECT rect;
        GetClientRect(window, &rect);
        SetDCBrushColor(dc, RGB(20, 68, 62));
        FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        SelectObject(dc, reinterpret_cast<HFONT>(GetWindowLongPtrW(window, GWLP_USERDATA)));
        wchar_t label[200];
        GetWindowTextW(window, label, 200);
        DrawTextW(dc, label, -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        EndPaint(window, &ps);
        return 0;
    }
    return DefWindowProcW(window, msg, wp, lp);
}

enum class Phase { loading, unavailable, ready, recording, decoding, copying, pasting };

struct App {
    HWND window{}, indicator{};
    HFONT titleFont{}, statusFont{};
    NOTIFYICONDATAW tray{sizeof(tray)};
    const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    Phase phase = Phase::loading;
    DWORD shortcut{}, clipboardSequence{};
    bool registered{}, choosing{}, autoPaste{};
    ULONGLONG deadline{};
    Destination target;
    Speech speech;
    Microphone mic;
    std::thread worker;
    std::wstring lastText, decoded;
    std::filesystem::path logDirectory;

    void status(const wchar_t* text, bool popup = false) {
        SetDlgItemTextW(window, IDC_STATUS, text);
        KillTimer(window, HIDE);
        if (!popup) {
            ShowWindow(indicator, SW_HIDE);
            return;
        }
        MONITORINFO monitor{sizeof(monitor)};
        GetMonitorInfoW(MonitorFromWindow(target.window, MONITOR_DEFAULTTOPRIMARY), &monitor);
        auto area = monitor.rcWork;
        const auto dpi = GetDpiForWindow(window);
        const int width = MulDiv(420, dpi, 96), height = MulDiv(42, dpi, 96);
        SetWindowTextW(indicator, text);
        SetWindowPos(indicator, HWND_TOPMOST, (area.left + area.right - width) / 2,
                     area.bottom - height * 2, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(indicator, nullptr, FALSE);
        if (phase == Phase::ready) SetTimer(window, HIDE, 2200, nullptr);
    }

    void controls(bool enable) {
        for (int id : {IDC_SHORTCUT, IDC_PASTE, IDC_LANGUAGE})
            EnableWindow(GetDlgItem(window, id), enable);
        EnableWindow(GetDlgItem(window, IDC_COPY), enable && !lastText.empty());
    }

    bool bind(DWORD combo) {
        if (!valid(combo)) {
            diagnostics::log("shortcut_invalid");
            return false;
        }
        if (RegisterHotKey(window, 1, HIWORD(combo) | MOD_NOREPEAT, LOWORD(combo))) return true;
        const auto error = GetLastError();
        diagnostics::log("shortcut_registration_failed win32_error=", error);
        return false;
    }

    void finish(const wchar_t* message) {
        KillTimer(window, TICK);
        phase = Phase::ready;
        controls(true);
        status(message, true);
    }

    void init(HWND hwnd) {
        window = hwnd;
        HINSTANCE instance = GetModuleHandleW(nullptr);
        auto icon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
        tray.hWnd = hwnd;
        tray.uID = 1;
        tray.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        tray.uCallbackMessage = WM_TRAY;
        tray.hIcon = icon;
        lstrcpyW(tray.szTip, L"Govori - Dictation");
        Shell_NotifyIconW(NIM_ADD, &tray);

        LOGFONTW font{};
        GetObjectW(reinterpret_cast<HFONT>(SendMessageW(hwnd, WM_GETFONT, 0, 0)), sizeof(font), &font);
        font.lfWeight = FW_SEMIBOLD;
        statusFont = CreateFontIndirectW(&font);
        font.lfHeight = MulDiv(font.lfHeight, 16, 10);
        titleFont = CreateFontIndirectW(&font);
        SendDlgItemMessageW(hwnd, IDC_TITLE, WM_SETFONT, reinterpret_cast<WPARAM>(titleFont), TRUE);
        SendDlgItemMessageW(hwnd, IDC_STATUS, WM_SETFONT, reinterpret_cast<WPARAM>(statusFont), TRUE);
        WNDCLASSW wc{};
        wc.hInstance = instance;
        wc.lpfnWndProc = indicatorProc;
        wc.lpszClassName = L"Govori.Indicator";
        RegisterClassW(&wc);
        indicator = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST |
                                    WS_EX_TRANSPARENT | WS_EX_LAYERED,
                                    wc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0,
                                    nullptr, nullptr, instance, nullptr);
        SetLayeredWindowAttributes(indicator, 0, 242, LWA_ALPHA);
        SetWindowLongPtrW(indicator, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(statusFont));

#ifndef GOVORI_GIGAAM
        for (const wchar_t* item : {L"Russian", L"Auto-detect", L"English"})
            SendDlgItemMessageW(hwnd, IDC_LANGUAGE, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
        DWORD lang = setting(L"Language", 0);
        SendDlgItemMessageW(hwnd, IDC_LANGUAGE, CB_SETCURSEL, lang < 3 ? lang : 0, 0);
#endif
        autoPaste = setting(L"Paste", 1) != 0;
        CheckDlgButton(hwnd, IDC_PASTE, autoPaste ? BST_CHECKED : BST_UNCHECKED);
        shortcut = setting(L"Shortcut", MAKELONG('D', MOD_CONTROL | MOD_ALT));
        SetDlgItemTextW(hwnd, IDC_SHORTCUT, keyName(shortcut).c_str());
        EnableWindow(GetDlgItem(hwnd, IDC_LOGS), !logDirectory.empty());
        controls(false);
        std::wstring path(32768, 0);
        path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
        wchar_t cpuOverride[2]{};
        const bool preferGpu = GetEnvironmentVariableW(L"GOVORI_CPU_ONLY", cpuOverride, 2) != 1 ||
                               cpuOverride[0] != L'1';
        worker = std::thread([this, path, preferGpu] {
            try {
                speech.load(std::filesystem::path(path).parent_path(), preferGpu);
                PostMessageW(window, WM_DONE, TRUE, 0);
            } catch (...) {
                diagnostics::log("speech_startup_failed");
                PostMessageW(window, WM_DONE, FALSE, 0);
            }
        });
    }

    void start() {
        if (phase != Phase::ready || choosing || !registered || !down(LOWORD(shortcut))) return;
        target = Destination::current();
        if (!mic.start()) {
            finish(L"Can't open the microphone. Check Windows settings.");
            return;
        }
        phase = Phase::recording;
#ifdef GOVORI_GIGAAM
        deadline = GetTickCount64() + 120000;
#endif
        diagnostics::log("recording_started");
        // Changing the focus of our own controls must never generate an automatic paste.
        if (target.window == window) target.window = nullptr;
        controls(false);
        status(L"Listening...", true);
        SetTimer(window, TICK, 15, nullptr);
    }

    void tick() {
        if (phase == Phase::recording) {
            bool held = down(LOWORD(shortcut)) && (modifiers() & HIWORD(shortcut)) == HIWORD(shortcut);
#ifdef GOVORI_GIGAAM
            held = held && GetTickCount64() < deadline;
#endif
            if (held) {
                if (!mic.collect()) finish(L"Recording failed. Check your microphone.");
                return;
            }
            KillTimer(window, TICK);
            auto audio = mic.finish();
            diagnostics::log("recording_finished samples=", audio.size());
            if (audio.empty()) {
                finish(L"No audio received from the microphone.");
                return;
            }
            phase = Phase::decoding;
            status(L"Transcribing...", true);
            const auto lang = language();
            worker = std::thread([this, data = std::move(audio), lang]() mutable {
                try {
                    decoded = unicode(speech.transcribe(std::move(data), languages[lang]));
                    PostMessageW(window, WM_DONE, TRUE, 0);
                } catch (...) {
                    diagnostics::log("transcription_failed");
                    PostMessageW(window, WM_DONE, FALSE, 0);
                }
            });
            return;
        }
        if (phase == Phase::copying) {
            if (!copyText(window, lastText)) {
                if (GetTickCount64() >= deadline) {
                    diagnostics::log("clipboard_copy_failed");
                    finish(L"Clipboard busy. Copy the text from Govori.");
                }
                return;
            }
            diagnostics::log("clipboard_copied");
            if (!autoPaste || !target.window) {
                diagnostics::log("paste_skipped reason=", autoPaste ? "no_target" : "disabled");
                finish(L"Copied to the clipboard.");
                return;
            }
            clipboardSequence = GetClipboardSequenceNumber();
            deadline = GetTickCount64() + 3000;
            phase = Phase::pasting;
        }
        if (phase == Phase::pasting) {
            const bool sameTarget = target.matches();
            if (clipboardSequence != GetClipboardSequenceNumber() || GetClipboardOwner() != window) {
                diagnostics::log("paste_skipped reason=clipboard_changed");
                finish(L"Clipboard changed. Copy the text from Govori.");
            } else if (!sameTarget || GetTickCount64() >= deadline) {
                diagnostics::log("paste_skipped reason=", sameTarget ? "timeout" : "focus_changed");
                finish(L"Text copied. Press Ctrl+V to paste.");
            } else if (!modifiers() && !down(LOWORD(shortcut)) && !down('V')) {
                finish(paste() ? L"Done" : L"Text copied. Press Ctrl+V to paste.");
            }
        }
    }

    void done(bool ok) {
        worker.join();
        PROCESS_MEMORY_COUNTERS_EX memory{};
        if (K32GetProcessMemoryInfo(GetCurrentProcess(),
                reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory))) {
            diagnostics::log("process_memory stage=", phase == Phase::loading ? "startup" : "transcription",
                             " working_set_kib=", memory.WorkingSetSize / 1024,
                             " private_kib=", memory.PrivateUsage / 1024);
        }
        if (ok || phase != Phase::loading) {
#ifdef GOVORI_GIGAAM
            SetDlgItemTextW(window, IDC_BACKEND, speech.usingGpu() ? L"Backend: DirectML (GPU + CPU)" : L"Backend: CPU");
#else
            SetDlgItemTextW(window, IDC_BACKEND, speech.usingGpu() ? L"Backend: Vulkan GPU" : L"Backend: CPU");
#endif
        }
        if (phase == Phase::loading) {
            if (!ok) {
                phase = Phase::unavailable;
                status(L"Could not start the speech engine.");
#ifdef GOVORI_GIGAAM
                SetDlgItemTextW(window, IDC_HINT, L"Extract the complete archive. Keep the models and runtime folders next to Govori.exe.");
#else
                SetDlgItemTextW(window, IDC_HINT, L"Keep the models and bundled DLLs next to Govori.exe. See the logs for details.");
#endif
                return;
            }
            phase = Phase::ready;
            controls(true);
            registered = bind(shortcut);
            status(registered ? L"Ready for dictation" : L"Shortcut already in use. Choose another.");
        } else if (!ok) {
            finish(L"Transcription failed. Try again.");
        } else if (decoded.empty()) {
#ifdef GOVORI_GIGAAM
            finish(speech.emptyMessage());
#else
            finish(L"No speech detected.");
#endif
        } else {
            lastText = std::move(decoded);
            SetDlgItemTextW(window, IDC_RESULT, lastText.c_str());
            phase = Phase::copying;
            deadline = GetTickCount64() + 1500;
            SetTimer(window, TICK, 30, nullptr);
            tick();
        }
    }

    UINT language() const {
#ifdef GOVORI_GIGAAM
        return 1;
#else
        UINT index = static_cast<UINT>(SendDlgItemMessageW(window, IDC_LANGUAGE, CB_GETCURSEL, 0, 0));
        return index < 3 ? index : 0;
#endif
    }

    void endChoice(DWORD combo) {
        choosing = false;
        registered = bind(combo);
        if (registered) {
            shortcut = combo;
            save(L"Shortcut", shortcut);
            status(L"Ready for dictation");
        } else {
            registered = bind(shortcut);
            status(registered ? L"Shortcut in use. Previous shortcut restored." : L"Shortcut already in use. Choose another.");
        }
        SetDlgItemTextW(window, IDC_SHORTCUT, keyName(shortcut).c_str());
        SetDlgItemTextW(window, IDC_HINT, hint);
    }

    bool capture(const MSG& message) {
        if (!choosing || (message.message != WM_KEYDOWN && message.message != WM_SYSKEYDOWN))
            return false;
        if (message.lParam & (1L << 30)) return true;
        const auto key = message.wParam;
        if (key == VK_ESCAPE) {
            endChoice(shortcut);
        } else if (key != VK_CONTROL && key != VK_MENU && key != VK_SHIFT && key != VK_LWIN && key != VK_RWIN) {
            DWORD combo = MAKELONG(key, modifiers());
            if (valid(combo)) endChoice(combo);
            else status(L"Unsupported shortcut. Try another.");
        }
        return true;
    }

    void command(int id, int event) {
        if (choosing) {
            endChoice(shortcut);
            if (id == IDC_SHORTCUT || id == IDCANCEL) return;
        }
        switch (id) {
        case IDC_SHORTCUT:
            if (event != BN_CLICKED || phase != Phase::ready) break;
            if (registered) UnregisterHotKey(window, 1);
            choosing = true;
            SetDlgItemTextW(window, IDC_SHORTCUT, L"Press a shortcut...");
            SetDlgItemTextW(window, IDC_HINT, L"Use Ctrl, Alt, or Win with a letter, number, or Space, or choose a function key. Esc cancels.");
            break;
        case IDC_LANGUAGE:
            if (event == CBN_SELCHANGE) save(L"Language", language());
            break;
        case IDC_PASTE:
            autoPaste = IsDlgButtonChecked(window, IDC_PASTE) == BST_CHECKED;
            save(L"Paste", autoPaste);
            break;
        case IDC_COPY:
            if (!lastText.empty()) status(copyText(window, lastText) ? L"Copied to the clipboard." : L"Clipboard busy. Try again.");
            break;
        case IDC_LOGS:
            if (reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open", logDirectory.c_str(),
                                                       nullptr, nullptr, SW_SHOWNORMAL)) <= 32) {
                MessageBoxW(window, L"Could not open the diagnostic log folder.", L"Govori", MB_ICONERROR);
            }
            break;
        case IDC_TRAY:
        case IDCANCEL:
            if (Shell_NotifyIconW(NIM_MODIFY, &tray) || Shell_NotifyIconW(NIM_ADD, &tray))
                ShowWindow(window, SW_HIDE);
            else ShowWindow(window, SW_MINIMIZE);
            break;
        }
    }

    void shutdown() {
        if (registered) UnregisterHotKey(window, 1);
        if (phase == Phase::recording) mic.finish();
        speech.stopping = true;
#ifdef GOVORI_GIGAAM
        if (worker.joinable()) speech.cancel();
#endif
        if (worker.joinable()) worker.join();
        speech.close();
        diagnostics::log("session_ended");
        Shell_NotifyIconW(NIM_DELETE, &tray);
        DestroyWindow(indicator);
        DeleteObject(titleFont);
        DeleteObject(statusFont);
        PostQuitMessage(0);
    }
};

App app;

INT_PTR CALLBACK dialog(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_INITDIALOG: app.init(window); return TRUE;
    case WM_HOTKEY: app.start(); return TRUE;
    case WM_DONE: app.done(wp != 0); return TRUE;
    case WM_COMMAND: app.command(LOWORD(wp), HIWORD(wp)); return TRUE;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE && app.choosing) app.endChoice(app.shortcut);
        return FALSE;
    case WM_TIMER:
        if (wp == TICK) app.tick();
        if (wp == HIDE && app.phase == Phase::ready) {
            ShowWindow(app.indicator, SW_HIDE);
            KillTimer(window, HIDE);
        }
        return TRUE;
    case WM_TRAY:
        if (lp == WM_LBUTTONUP || lp == WM_RBUTTONUP) {
            ShowWindow(window, SW_RESTORE);
            SetForegroundWindow(window);
        }
        return TRUE;
    case WM_CTLCOLORSTATIC:
        if (GetDlgCtrlID(reinterpret_cast<HWND>(lp)) == IDC_TITLE ||
            GetDlgCtrlID(reinterpret_cast<HWND>(lp)) == IDC_STATUS) {
            auto dc = reinterpret_cast<HDC>(wp);
            SetTextColor(dc, RGB(23, 102, 90));
            SetBkMode(dc, TRANSPARENT);
            return reinterpret_cast<INT_PTR>(GetSysColorBrush(COLOR_3DFACE));
        }
        return FALSE;
    case WM_CLOSE: DestroyWindow(window); return TRUE;
    case WM_DESTROY: app.shutdown(); return TRUE;
    default:
        if (msg == app.taskbarCreated) Shell_NotifyIconW(NIM_ADD, &app.tray);
        return FALSE;
    }
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int show) {
    HANDLE guard = CreateMutexW(nullptr, FALSE, L"Local\\Govori.App.v1");
    if (guard && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (auto previous = FindWindowW(L"#32770", L"Govori")) {
            ShowWindow(previous, SW_RESTORE);
            SetForegroundWindow(previous);
        }
        return 0;
    }
    app.logDirectory = initializeDiagnostics();
    OSVERSIONINFOW os{sizeof(os)};
    using VersionFunction = LONG (WINAPI*)(OSVERSIONINFOW*);
    if (const auto version = reinterpret_cast<VersionFunction>(
            GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"))) version(&os);
    diagnostics::log("session_started app_version=", GOVORI_VERSION, " os=", os.dwMajorVersion,
                     ".", os.dwMinorVersion, ".", os.dwBuildNumber,
                     " logical_cpus=", std::thread::hardware_concurrency());
#ifndef GOVORI_GIGAAM
    int cpu[4];
    __cpuidex(cpu, 7, 0);
    if ((cpu[1] & 0x120) != 0x120) {
        diagnostics::log("unsupported_cpu missing=avx2_or_bmi2");
        MessageBoxW(nullptr, L"This build requires a CPU with AVX2 and BMI2.", L"Govori", MB_ICONERROR);
        return 1;
    }
#endif
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    HWND main = CreateDialogW(instance, MAKEINTRESOURCEW(IDD_MAIN), nullptr, dialog);
    if (!main) return 1;
    ShowWindow(main, show);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (app.capture(msg) || IsDialogMessageW(main, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (guard) CloseHandle(guard);
    return 0;
}
