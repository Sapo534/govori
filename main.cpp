#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <intrin.h>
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
constexpr auto hint = L"Поставьте курсор в поле ввода. Удерживайте сочетание, пока говорите, и отпустите для распознавания.";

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
    return SendInput(4, keys, sizeof(INPUT)) == 4;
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
        return valid(combo) && RegisterHotKey(window, 1, HIWORD(combo) | MOD_NOREPEAT, LOWORD(combo));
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
        lstrcpyW(tray.szTip, L"Говори — диктовка");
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

        for (const wchar_t* item : {L"Русский", L"Автоопределение", L"Английский"})
            SendDlgItemMessageW(hwnd, IDC_LANGUAGE, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
        DWORD lang = setting(L"Language", 0);
        SendDlgItemMessageW(hwnd, IDC_LANGUAGE, CB_SETCURSEL, lang < 3 ? lang : 0, 0);
        autoPaste = setting(L"Paste", 1) != 0;
        CheckDlgButton(hwnd, IDC_PASTE, autoPaste ? BST_CHECKED : BST_UNCHECKED);
        shortcut = setting(L"Shortcut", MAKELONG('D', MOD_CONTROL | MOD_ALT));
        SetDlgItemTextW(hwnd, IDC_SHORTCUT, keyName(shortcut).c_str());
        controls(false);
        std::wstring path(32768, 0);
        path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
        worker = std::thread([this, path] {
            try {
                speech.load(std::filesystem::path(path).parent_path());
                PostMessageW(window, WM_DONE, TRUE, 0);
            } catch (...) {
                PostMessageW(window, WM_DONE, FALSE, 0);
            }
        });
    }

    void start() {
        if (phase != Phase::ready || choosing || !registered || !down(LOWORD(shortcut))) return;
        target = Destination::current();
        if (!mic.start()) {
            finish(L"Нет доступа к микрофону. Проверьте настройки Windows.");
            return;
        }
        phase = Phase::recording;
        // Changing the focus of our own controls must never generate an automatic paste.
        if (target.window == window) target.window = nullptr;
        controls(false);
        status(L"Слушаю…", true);
        SetTimer(window, TICK, 15, nullptr);
    }

    void tick() {
        if (phase == Phase::recording) {
            if (down(LOWORD(shortcut)) && (modifiers() & HIWORD(shortcut)) == HIWORD(shortcut)) {
                if (!mic.collect()) finish(L"Ошибка записи. Проверьте микрофон.");
                return;
            }
            KillTimer(window, TICK);
            auto audio = mic.finish();
            if (audio.empty()) {
                finish(L"Нет звука с микрофона.");
                return;
            }
            phase = Phase::decoding;
            status(L"Распознаю…", true);
            const auto lang = language();
            worker = std::thread([this, data = std::move(audio), lang]() mutable {
                try {
                    decoded = unicode(speech.transcribe(std::move(data), languages[lang]));
                    PostMessageW(window, WM_DONE, TRUE, 0);
                } catch (...) {
                    PostMessageW(window, WM_DONE, FALSE, 0);
                }
            });
            return;
        }
        if (phase == Phase::copying) {
            if (!copyText(window, lastText)) {
                if (GetTickCount64() >= deadline) finish(L"Буфер занят. Текст доступен в окне «Говори».");
                return;
            }
            if (!autoPaste || !target.window) {
                finish(L"Скопировано в буфер обмена.");
                return;
            }
            clipboardSequence = GetClipboardSequenceNumber();
            deadline = GetTickCount64() + 3000;
            phase = Phase::pasting;
        }
        if (phase == Phase::pasting) {
            if (clipboardSequence != GetClipboardSequenceNumber() || GetClipboardOwner() != window)
                finish(L"Буфер изменился. Текст доступен в окне «Говори».");
            else if (!target.matches() || GetTickCount64() >= deadline)
                finish(L"Текст в буфере. Для вставки нажмите Ctrl+V.");
            else if (!modifiers() && !down(LOWORD(shortcut)) && !down('V'))
                finish(paste() ? L"Готово" : L"Текст в буфере. Для вставки нажмите Ctrl+V.");
        }
    }

    void done(bool ok) {
        worker.join();
        if (phase == Phase::loading) {
            if (!ok) {
                phase = Phase::unavailable;
                status(L"Не удалось загрузить модели.");
                SetDlgItemTextW(window, IDC_HINT, L"Распакуйте весь архив. Оба файла .bin должны лежать рядом с Govori.exe. Затем перезапустите программу.");
                return;
            }
            phase = Phase::ready;
            controls(true);
            registered = bind(shortcut);
            status(registered ? L"Готово к диктовке" : L"Сочетание занято. Выберите другое.");
        } else if (!ok) {
            finish(L"Не удалось распознать речь. Попробуйте ещё раз.");
        } else if (decoded.empty()) {
            finish(L"Речь не обнаружена.");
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
        UINT index = static_cast<UINT>(SendDlgItemMessageW(window, IDC_LANGUAGE, CB_GETCURSEL, 0, 0));
        return index < 3 ? index : 0;
    }

    void endChoice(DWORD combo) {
        choosing = false;
        registered = bind(combo);
        if (registered) {
            shortcut = combo;
            save(L"Shortcut", shortcut);
            status(L"Готово к диктовке");
        } else {
            registered = bind(shortcut);
            status(registered ? L"Сочетание занято. Возвращено прежнее." : L"Сочетание занято. Выберите другое.");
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
            else status(L"Недоступное сочетание. Попробуйте другое.");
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
            SetDlgItemTextW(window, IDC_SHORTCUT, L"Нажмите сочетание…");
            SetDlgItemTextW(window, IDC_HINT, L"Ctrl или Alt + буква, цифра или пробел. Можно добавить Shift или выбрать F1–F11. Esc — отмена.");
            break;
        case IDC_LANGUAGE:
            if (event == CBN_SELCHANGE) save(L"Language", language());
            break;
        case IDC_PASTE:
            autoPaste = IsDlgButtonChecked(window, IDC_PASTE) == BST_CHECKED;
            save(L"Paste", autoPaste);
            break;
        case IDC_COPY:
            if (!lastText.empty()) status(copyText(window, lastText) ? L"Скопировано в буфер обмена." : L"Буфер занят. Повторите попытку.");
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
        if (worker.joinable()) worker.join();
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
        if (auto previous = FindWindowW(L"#32770", L"Говори")) {
            ShowWindow(previous, SW_RESTORE);
            SetForegroundWindow(previous);
        }
        return 0;
    }
    int cpu[4];
    __cpuidex(cpu, 7, 0);
    if ((cpu[1] & 0x120) != 0x120) {
        MessageBoxW(nullptr, L"Для этой сборки нужен процессор с AVX2 и BMI2.", L"Говори", MB_ICONERROR);
        return 1;
    }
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
