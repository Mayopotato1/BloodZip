#include "explorer.h"
#include <shobjidl.h>
#include <shellapi.h>
#include <memory>
#include <new>

namespace bz {
namespace {
constexpr UINT ExecuteMessage = WM_APP + 20;
CLSID command_id(Action action) {
    return {0x6ad96da5, 0x7738, 0x41b8, {0xbf,0x58,0x6e,0xab,0x7a,0xd5,0x89,
        static_cast<unsigned char>(1 + static_cast<int>(action))}};
}
class Command final : public IExecuteCommand, public IObjectWithSelection {
    ULONG refs = 1;
    Action action;
    DWORD thread;
    IShellItemArray* selected = nullptr;
    BOOL silent = FALSE;
public:
    Command(Action value, DWORD caller) : action(value), thread(caller) {}
    ~Command() { if (selected) selected->Release(); }
    IFACEMETHODIMP QueryInterface(REFIID id, void** out) override {
        *out = nullptr;
        if (id == IID_IUnknown || id == IID_IExecuteCommand) *out = static_cast<IExecuteCommand*>(this);
        else if (id == IID_IObjectWithSelection) *out = static_cast<IObjectWithSelection*>(this);
        else return E_NOINTERFACE;
        AddRef(); return S_OK;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return ++refs; }
    IFACEMETHODIMP_(ULONG) Release() override { auto count = --refs; if (!count) delete this; return count; }
    IFACEMETHODIMP SetKeyState(DWORD) override { return S_OK; }
    IFACEMETHODIMP SetParameters(LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP SetPosition(POINT) override { return S_OK; }
    IFACEMETHODIMP SetShowWindow(int) override { return S_OK; }
    IFACEMETHODIMP SetNoShowUI(BOOL value) override { silent = value; return S_OK; }
    IFACEMETHODIMP SetDirectory(LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP SetSelection(IShellItemArray* items) override {
        if (items) items->AddRef();
        if (selected) selected->Release();
        selected = items; return S_OK;
    }
    IFACEMETHODIMP GetSelection(REFIID id, void** out) override {
        *out = nullptr; return selected ? selected->QueryInterface(id, out) : E_FAIL;
    }
    IFACEMETHODIMP Execute() override {
        if (!selected || silent) return E_ABORT;
        try {
            auto request = std::make_unique<Request>(Request{action});
            DWORD count = 0;
            if (FAILED(selected->GetCount(&count))) return E_FAIL;
            for (DWORD i = 0; i < count; ++i) {
                IShellItem* item = nullptr;
                if (FAILED(selected->GetItemAt(i, &item))) return E_FAIL;
                PWSTR path = nullptr;
                auto hr = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
                item->Release();
                if (FAILED(hr)) return hr;
                std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> owned(path, CoTaskMemFree);
                request->inputs.emplace_back(path);
            }
            if (request->inputs.empty()) return E_INVALIDARG;
            if (!PostThreadMessageW(thread, ExecuteMessage, 0, reinterpret_cast<LPARAM>(request.get()))) return E_FAIL;
            request.release(); return S_OK;
        } catch (...) { return E_OUTOFMEMORY; }
    }
};
class Factory final : public IClassFactory {
    ULONG refs = 1;
    Action action;
    DWORD thread = GetCurrentThreadId();
public:
    explicit Factory(Action value) : action(value) {}
    IFACEMETHODIMP QueryInterface(REFIID id, void** out) override {
        *out = nullptr;
        if (id != IID_IUnknown && id != IID_IClassFactory) return E_NOINTERFACE;
        *out = static_cast<IClassFactory*>(this); AddRef(); return S_OK;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return ++refs; }
    IFACEMETHODIMP_(ULONG) Release() override { return --refs; }
    IFACEMETHODIMP CreateInstance(IUnknown* outer, REFIID id, void** out) override {
        *out = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        auto object = new (std::nothrow) Command(action, thread);
        if (!object) return E_OUTOFMEMORY;
        auto hr = object->QueryInterface(id, out);
        object->Release(); return hr;
    }
    IFACEMETHODIMP LockServer(BOOL) override { return S_OK; }
};
}
int shell_server(Action action, Request& request) {
    MSG message{};
    PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE);
    Factory factory(action);
    DWORD cookie = 0;
    if (FAILED(CoRegisterClassObject(command_id(action), &factory, CLSCTX_LOCAL_SERVER, REGCLS_SINGLEUSE, &cookie)))
        return 1;
    auto timer = SetTimer(nullptr, 0, 20000, nullptr);
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (message.message == ExecuteMessage) {
            std::unique_ptr<Request> incoming(reinterpret_cast<Request*>(message.lParam));
            request = std::move(*incoming);
            break;
        }
        if (message.message == WM_TIMER && message.wParam == timer) break;
        DispatchMessageW(&message);
    }
    KillTimer(nullptr, timer);
    CoRevokeClassObject(cookie);
    return request.inputs.empty() ? 1 : 0;
}
}
int WINAPI wWinMain(HINSTANCE module, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return 1;
    int count = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!argv) { CoUninitialize(); return 1; }
    bz::Request request{bz::Action::ExtractOptions};
    int result = 0;
    bool proceed = true;
    if (count >= 3 && std::wstring(argv[1]) == L"--server") {
        proceed = bz::parse_action(argv[2], request.action) && bz::shell_server(request.action, request) == 0;
    } else if (count >= 3 && bz::parse_action(argv[1], request.action)) {
        for (int i = 2; i < count; ++i) request.inputs.emplace_back(argv[i]);
    } else if (count == 1) {
        proceed = bz::pick_files(request);
    } else {
        MessageBoxW(nullptr, L"Use a BloodZip command from File Explorer.", L"BloodZip", MB_OK | MB_ICONERROR);
        proceed = false;
        result = 1;
    }
    LocalFree(argv);
    if (proceed) result = bz::desktop(module, std::move(request));
    CoUninitialize();
    return result;
}
