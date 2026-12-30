#include "explorer.h"
#include <commdlg.h>
#include <commctrl.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <windowsx.h>
#include <algorithm>
#include <cwchar>
#include <memory>
#include <optional>
#include <thread>

namespace bz {
namespace {
constexpr wchar_t ClassName[] = L"BloodZip.Explorer.Window";
constexpr UINT ProgressMessage = WM_APP + 1;
constexpr UINT FinishMessage = WM_APP + 2;
constexpr UINT ConflictMessage = WM_APP + 3;
constexpr UINT TelemetryMessage = WM_APP + 4;
constexpr int Destination = 101, Browse = 102, Level = 103, Threads = 104, Start = 105;

template<class T> struct ComRelease { void operator()(T* object) const { if (object) object->Release(); } };
template<class T> using Com = std::unique_ptr<T, ComRelease<T>>;

fs::path from_item(IShellItem* item) {
    PWSTR path = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) return {};
    fs::path result(path);
    CoTaskMemFree(path);
    return result;
}

std::wstring control_text(HWND control) {
    int length = GetWindowTextLengthW(control);
    std::wstring text(length + 1, L'\0');
    text.resize(GetWindowTextW(control, text.data(), length + 1));
    return text;
}

fs::path choose_destination(HWND parent, const fs::path& suggested, bool zip) {
    IFileDialog* raw = nullptr;
    HRESULT hr = CoCreateInstance(zip ? CLSID_FileSaveDialog : CLSID_FileOpenDialog,
        nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&raw));
    if (FAILED(hr)) return {};
    Com<IFileDialog> dialog(raw);
    DWORD flags = 0;
    dialog->GetOptions(&flags);
    flags |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST;
    if (zip) {
        flags &= ~FOS_OVERWRITEPROMPT;
        const COMDLG_FILTERSPEC type{L"ZIP archive", L"*.zip"};
        dialog->SetFileTypes(1, &type);
        dialog->SetDefaultExtension(L"zip");
        dialog->SetFileName(suggested.filename().c_str());
        dialog->SetTitle(L"Save ZIP archive");
    } else {
        flags |= FOS_PICKFOLDERS;
        dialog->SetTitle(L"Choose an extraction destination");
    }
    dialog->SetOptions(flags);
    IShellItem* item = nullptr;
    auto folder = zip ? suggested.parent_path() : suggested;
    if (!folder.empty() &&
        SUCCEEDED(SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_PPV_ARGS(&item)))) {
        Com<IShellItem> owned(item);
        dialog->SetFolder(item);
    }
    if (FAILED(dialog->Show(parent)) || FAILED(dialog->GetResult(&item))) return {};
    Com<IShellItem> owned(item);
    return from_item(item);
}

struct Update { std::wstring name, status; };
struct Outcome { int code = 0; std::wstring error; };
struct ConflictPrompt {
    const fs::path& path;
    bool can_replace;
    ConflictChoice choice = ConflictChoice::Cancel;
};

enum class View { Config, Working };

struct Window {
    HINSTANCE instance;
    Job job;
    View view;
    HWND hwnd = nullptr, name = nullptr, status = nullptr, bar = nullptr, percent = nullptr;
    HWND bytes = nullptr, rate = nullptr, files = nullptr, current = nullptr;
    HWND action = nullptr, cancel = nullptr, path = nullptr, level = nullptr, threads = nullptr;
    HFONT body = nullptr;
    std::atomic_bool stop = false;
    std::thread worker;
    std::optional<ConflictChoice> repeat_conflict;
    int dpi = 96, result = 0;
    bool cancelling = false;
    bool marquee = true;

    Window(HINSTANCE module, Request request, View initial)
        : instance(module), job{std::move(request)}, view(initial) {}
    ~Window() {
        if (worker.joinable()) worker.join();
        if (body) DeleteObject(body);
    }
    int s(int value) const { return MulDiv(value, dpi, 96); }
    HWND child(const wchar_t* klass, const wchar_t* text, DWORD style,
               int x, int y, int w, int h, int id = 0, DWORD extended = 0) {
        HWND handle = CreateWindowExW(extended, klass, text, WS_CHILD | WS_VISIBLE | style,
            s(x), s(y), s(w), s(h), hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
        SendMessageW(handle, WM_SETFONT, reinterpret_cast<WPARAM>(body ? body : GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        return handle;
    }
    void label(const wchar_t* text, int x, int y, int w) {
        child(L"STATIC", text, SS_LEFT, x, y, w, 22);
    }
    void size(int width, int height) {
        RECT bounds{0, 0, s(width), s(height)};
        AdjustWindowRectExForDpi(&bounds, WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_CONTROLPARENT, dpi);
        SetWindowPos(hwnd, nullptr, 0, 0, bounds.right - bounds.left, bounds.bottom - bounds.top,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    void set_heading(const wchar_t* text) {
        child(L"STATIC", text, SS_LEFT | SS_NOPREFIX, 22, 26, 438, 24);
    }
    void clear() {
        while (HWND component = GetWindow(hwnd, GW_CHILD)) DestroyWindow(component);
        name = status = bar = percent = bytes = rate = files = current = nullptr;
        action = cancel = path = level = threads = nullptr;
    }
    void center() {
        RECT window{};
        GetWindowRect(hwnd, &window);
        MONITORINFO monitor{sizeof(monitor)};
        POINT cursor{};
        GetCursorPos(&cursor);
        GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &monitor);
        RECT r = monitor.rcWork;
        int x = r.left + (r.right - r.left - window.right + window.left) / 2;
        int y = r.top + (r.bottom - r.top - window.bottom + window.top) / 2;
        SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    void settings() {
        bool packing = packs(job.request.action);
        if (packing) job.destination = default_zip(job.request);
        else job.destination = job.request.inputs.front().parent_path();
        size(482, packing ? 304 : 240);
        set_heading(packing ? L"Compress with BloodZip" : L"Extract with BloodZip");
        auto detail = job.request.inputs.size() == 1 ? job.request.inputs.front().filename().wstring()
            : std::to_wstring(job.request.inputs.size()) + L" selected items";
        name = child(L"STATIC", detail.c_str(), SS_LEFTNOWORDWRAP | SS_ENDELLIPSIS | SS_NOPREFIX,
                     22, 58, 438, 23);
        label(packing ? L"Output ZIP" : L"Destination folder", 22, 103, 350);
        path = child(L"EDIT", job.destination.c_str(), WS_TABSTOP | ES_AUTOHSCROLL, 22, 128, 345, 27,
                     Destination, WS_EX_CLIENTEDGE);
        child(L"BUTTON", L"Browse…", WS_TABSTOP | BS_PUSHBUTTON, 377, 127, 83, 30, Browse);
        if (packing) {
            label(L"Compression level", 22, 174, 205);
            level = child(L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 22, 200, 210, 200, Level);
            for (auto text : {L"Fast", L"Normal", L"Maximum"})
                SendMessageW(level, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
            SendMessageW(level, CB_SETCURSEL, 1, 0);
            label(L"Threads", 247, 174, 213);
            threads = child(L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 247, 200, 213, 220, Threads);
            SendMessageW(threads, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Automatic"));
            for (int i = 1; i <= 16; ++i) {
                const auto value = std::to_wstring(i);
                SendMessageW(threads, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(value.c_str()));
            }
            SendMessageW(threads, CB_SETCURSEL, 0, 0);
        }
        int y = packing ? 252 : 186;
        cancel = child(L"BUTTON", L"Cancel", WS_TABSTOP | BS_PUSHBUTTON, 253, y, 96, 34, IDCANCEL);
        action = child(L"BUTTON", packing ? L"Compress" : L"Extract", WS_TABSTOP | BS_DEFPUSHBUTTON,
                       360, y, 100, 34, Start);
        SetFocus(path);
    }
    void working() {
        clear();
        view = View::Working;
        if (packs(job.request.action) && job.destination.empty()) job.destination = default_zip(job.request);
        size(482, 296);
        set_heading(packs(job.request.action) ? L"Compressing" : L"Extracting");
        name = child(L"STATIC", job.request.inputs.front().filename().c_str(),
                     SS_LEFTNOWORDWRAP | SS_ENDELLIPSIS | SS_NOPREFIX, 22, 58, 438, 23);
        status = child(L"STATIC", L"Preparing…", SS_NOPREFIX, 22, 90, 438, 21);
        bar = child(PROGRESS_CLASSW, L"Operation progress", PBS_MARQUEE, 22, 121, 384, 17);
        percent = child(L"STATIC", L"—", SS_RIGHT, 410, 119, 50, 23);
        bytes = child(L"STATIC", L"Data processed: —", SS_NOPREFIX, 22, 150, 438, 20);
        rate = child(L"STATIC", L"Speed: —     Time remaining: —", SS_NOPREFIX, 22, 172, 438, 20);
        files = child(L"STATIC", L"Files remaining: —", SS_NOPREFIX, 22, 194, 438, 20);
        current = child(L"STATIC", L"Current file: —", SS_LEFTNOWORDWRAP | SS_ENDELLIPSIS | SS_NOPREFIX,
                        22, 216, 438, 20);
        cancel = child(L"BUTTON", L"Cancel", WS_TABSTOP | BS_PUSHBUTTON, 354, 248, 106, 33, IDCANCEL);
        marquee = true;
        SendMessageW(bar, PBM_SETMARQUEE, TRUE, 0);
        InvalidateRect(hwnd, nullptr, TRUE);
        SetFocus(cancel);
        worker = std::thread([this] {
            Outcome done;
            try {
                perform(job, stop, [this](std::wstring file, std::wstring stage) {
                    auto update = std::make_unique<Update>(Update{std::move(file), std::move(stage)});
                    if (PostMessageW(hwnd, ProgressMessage, 0, reinterpret_cast<LPARAM>(update.get()))) update.release();
                }, [this](const fs::path& target, bool can_replace) {
                    ConflictPrompt prompt{target, can_replace};
                    SendMessageW(hwnd, ConflictMessage, 0, reinterpret_cast<LPARAM>(&prompt));
                    return prompt.choice;
                }, [this](Transfer stats) {
                    auto update = std::make_unique<Transfer>(std::move(stats));
                    if (PostMessageW(hwnd, TelemetryMessage, 0, reinterpret_cast<LPARAM>(update.get()))) update.release();
                });
            } catch (const Cancelled&) {
                done.code = 130;
            } catch (const Failure& error) {
                done = {1, error.message};
            } catch (const std::exception& error) {
                done = {1, L"Windows could not complete the operation.\n" + utf8_text(error.what())};
            }
            auto outcome = std::make_unique<Outcome>(std::move(done));
            if (PostMessageW(hwnd, FinishMessage, 0, reinterpret_cast<LPARAM>(outcome.get()))) outcome.release();
        });
    }
    void show_error(const std::wstring& message) {
        TASKDIALOGCONFIG dialog{};
        dialog.cbSize = sizeof(dialog);
        dialog.hwndParent = hwnd;
        dialog.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
        dialog.dwCommonButtons = TDCBF_CLOSE_BUTTON;
        dialog.pszWindowTitle = L"BloodZip";
        dialog.pszMainIcon = TD_ERROR_ICON;
        dialog.pszMainInstruction = L"The operation couldn’t be completed";
        if (message.size() <= 400) dialog.pszContent = message.c_str();
        else dialog.pszExpandedInformation = message.c_str();
        if (FAILED(TaskDialogIndirect(&dialog, nullptr, nullptr, nullptr)))
            MessageBoxW(hwnd, message.c_str(), L"BloodZip", MB_OK | MB_ICONERROR);
        DestroyWindow(hwnd);
    }
    static std::wstring megabytes(uint64_t value) {
        wchar_t text[48]{};
        swprintf_s(text, L"%.2f MB", static_cast<double>(value) / 1'000'000);
        return text;
    }
    void show_transfer(const Transfer& stats) {
        if (view != View::Working || cancelling) return;
        if (stats.known && marquee) {
            SendMessageW(bar, PBM_SETMARQUEE, FALSE, 0);
            SetWindowLongPtrW(bar, GWL_STYLE, GetWindowLongPtrW(bar, GWL_STYLE) & ~PBS_MARQUEE);
            SendMessageW(bar, PBM_SETRANGE32, 0, 10000);
            marquee = false;
        }
        if (stats.known) {
            int position = stats.total ? static_cast<int>(
                static_cast<double>(std::min(stats.total, stats.bytes)) * 10000 / stats.total)
                : stats.files ? static_cast<int>(std::min(stats.files, stats.completed) * 10000 / stats.files)
                : stats.final ? 10000 : 0;
            SendMessageW(bar, PBM_SETPOS, position, 0);
            SetWindowTextW(percent, (std::to_wstring(position / 100) + L"%").c_str());
        }
        auto data = L"Data processed: " + megabytes(stats.bytes);
        if (stats.known) data += L" of " + megabytes(stats.total);
        SetWindowTextW(bytes, data.c_str());
        auto speed = stats.speed ? megabytes(stats.speed) + L"/s" : L"—";
        std::wstring eta = L"—";
        if (stats.known && stats.speed && stats.bytes < stats.total) {
            uint64_t left = stats.total - stats.bytes;
            uint64_t seconds = left / stats.speed + (left % stats.speed != 0);
            if (seconds >= 3600)
                eta = std::to_wstring(seconds / 3600) + L" h " + std::to_wstring(seconds / 60 % 60) + L" min";
            else if (seconds >= 60)
                eta = std::to_wstring(seconds / 60) + L" min " + std::to_wstring(seconds % 60) + L" s";
            else eta = std::to_wstring(seconds) + L" s";
        }
        SetWindowTextW(rate, (L"Speed: " + speed + L"     Time remaining: " + eta).c_str());
        auto remaining = stats.files - std::min(stats.files, stats.completed);
        auto count = L"Files remaining: " + std::to_wstring(remaining) +
                     L"     Completed: " + std::to_wstring(stats.completed);
        if (stats.skipped) count += L"     Skipped: " + std::to_wstring(stats.skipped);
        SetWindowTextW(files, count.c_str());
        SetWindowTextW(current, (L"Current file: " + (stats.current.empty() ? L"—" : stats.current)).c_str());
    }
    void resolve_conflict(ConflictPrompt& prompt) {
        if (stop.load()) return;
        if (prompt.can_replace && repeat_conflict) {
            prompt.choice = *repeat_conflict;
            return;
        }
        constexpr int Replace = 201, Skip = 202;
        const TASKDIALOG_BUTTON buttons[] = {{Replace, L"Replace"}, {Skip, L"Skip"}};
        TASKDIALOGCONFIG dialog{};
        dialog.cbSize = sizeof(dialog);
        dialog.hwndParent = hwnd;
        dialog.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
        dialog.dwCommonButtons = TDCBF_CANCEL_BUTTON;
        dialog.pszWindowTitle = L"BloodZip";
        dialog.pszMainIcon = TD_WARNING_ICON;
        dialog.pszMainInstruction = prompt.can_replace ? L"Replace the existing file?" : L"This item cannot be replaced";
        dialog.pszContent = prompt.path.c_str();
        dialog.cButtons = prompt.can_replace ? 2 : 1;
        dialog.pButtons = buttons + (prompt.can_replace ? 0 : 1);
        dialog.nDefaultButton = Skip;
        if (prompt.can_replace) dialog.pszVerificationText = L"Use this choice for remaining file conflicts";
        int button = IDCANCEL;
        BOOL repeat = FALSE;
        if (FAILED(TaskDialogIndirect(&dialog, &button, nullptr, &repeat))) return;
        if (button == Replace) prompt.choice = ConflictChoice::Replace;
        if (button == Skip) prompt.choice = ConflictChoice::Skip;
        if (repeat && prompt.choice != ConflictChoice::Cancel) repeat_conflict = prompt.choice;
    }
    void abort() {
        if (view == View::Working) {
            stop.store(true);
            cancelling = true;
            EnableWindow(cancel, FALSE);
            SetWindowTextW(cancel, L"Cancelling");
            SetWindowTextW(status, L"Cancelling safely…");
        } else {
            if (view == View::Config) result = 130;
            DestroyWindow(hwnd);
        }
    }

};

LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
        auto data = reinterpret_cast<CREATESTRUCTW*>(lparam);
        auto self = static_cast<Window*>(data->lpCreateParams);
        self->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    auto self = reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, message, wparam, lparam);
    switch (message) {
    case WM_CREATE: {
        self->dpi = GetDpiForWindow(hwnd);
        NONCLIENTMETRICSW metrics{};
        metrics.cbSize = sizeof(metrics);
        if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, self->dpi))
            self->body = CreateFontIndirectW(&metrics.lfMessageFont);
        if (self->view == View::Config) self->settings();
        else self->working();
        self->center();
        return 0;
    }
    case DM_GETDEFID:
        return self->action ? MAKELRESULT(Start, DC_HASDEFID) : 0;
    case WM_COMMAND:
        switch (LOWORD(wparam)) {
        case Browse: {
            auto chosen = choose_destination(hwnd, control_text(self->path), packs(self->job.request.action));
            if (!chosen.empty()) SetWindowTextW(self->path, chosen.c_str());
            return 0;
        }
        case IDOK: case Start:
            if (self->view != View::Config) return 0;
            self->job.destination = control_text(self->path);
            if (self->job.destination.empty() || self->job.destination.is_relative()) {
                MessageBoxW(hwnd, L"Enter a full destination path or use Browse.", L"BloodZip", MB_OK | MB_ICONWARNING);
                return 0;
            }
            if (packs(self->job.request.action)) {
                int pick = static_cast<int>(SendMessageW(self->level, CB_GETCURSEL, 0, 0));
                self->job.level = pick == 0 ? 1 : pick == 2 ? 9 : 3;
                self->job.threads = std::max(0, static_cast<int>(SendMessageW(self->threads, CB_GETCURSEL, 0, 0)));
            }
            self->working();
            return 0;
        case IDCANCEL: self->abort(); return 0;
        }
        break;
    case ProgressMessage: {
        std::unique_ptr<Update> update(reinterpret_cast<Update*>(lparam));
        if (!self->cancelling) {
            SetWindowTextW(self->name, update->name.c_str());
            SetWindowTextW(self->status, update->status.c_str());
        }
        return 0;
    }
    case ConflictMessage:
        self->resolve_conflict(*reinterpret_cast<ConflictPrompt*>(lparam));
        return 0;
    case TelemetryMessage: {
        std::unique_ptr<Transfer> update(reinterpret_cast<Transfer*>(lparam));
        self->show_transfer(*update);
        return 0;
    }
    case FinishMessage: {
        std::unique_ptr<Outcome> done(reinterpret_cast<Outcome*>(lparam));
        if (self->worker.joinable()) self->worker.join();
        self->result = done->code;
        if (done->code == 1) self->show_error(done->error);
        else DestroyWindow(hwnd);
        return 0;
    }
    case WM_CLOSE: self->abort(); return 0;
    case WM_DESTROY: PostQuitMessage(self->result); return 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}
}

bool pick_files(Request& request) {
    IFileOpenDialog* raw = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&raw)))) return false;
    Com<IFileOpenDialog> dialog(raw);
    DWORD flags = 0;
    dialog->GetOptions(&flags);
    dialog->SetOptions(flags | FOS_FORCEFILESYSTEM | FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST);
    const COMDLG_FILTERSPEC types[] = {{L"Supported archives", L"*.zip;*.zst;*.zstd;*.lz4"}};
    dialog->SetFileTypes(ARRAYSIZE(types), types);
    dialog->SetTitle(L"Open archives with BloodZip");
    if (FAILED(dialog->Show(nullptr))) return false;
    IShellItemArray* items = nullptr;
    if (FAILED(dialog->GetResults(&items))) return false;
    Com<IShellItemArray> owned(items);
    DWORD count = 0;
    items->GetCount(&count);
    for (DWORD index = 0; index < count; ++index) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(items->GetItemAt(index, &item))) {
            Com<IShellItem> owned_item(item);
            auto path = from_item(item);
            if (!path.empty()) request.inputs.push_back(std::move(path));
        }
    }
    return !request.inputs.empty();
}

int desktop(HINSTANCE instance, Request request) {
    bool config = request.action == Action::PackOptions || request.action == Action::ExtractOptions;
    Window window(instance, std::move(request), config ? View::Config : View::Working);
    INITCOMMONCONTROLSEX init{sizeof(init), ICC_STANDARD_CLASSES | ICC_PROGRESS_CLASS};
    InitCommonControlsEx(&init);
    WNDCLASSW wc{};
    wc.lpfnWndProc = window_proc;
    wc.hInstance = instance;
    wc.lpszClassName = ClassName;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    if (!RegisterClassW(&wc)) return 1;
    HWND hwnd = CreateWindowExW(WS_EX_CONTROLPARENT, ClassName, L"BloodZip", WS_CAPTION | WS_SYSMENU,
        CW_USEDEFAULT, CW_USEDEFAULT, 490, 260, nullptr, nullptr, instance, &window);
    if (!hwnd) return 1;
    ShowWindow(hwnd, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    return window.result;
}
}
