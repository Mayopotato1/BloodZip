#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <cstdio>
#include <vector>

int wmain(int n, wchar_t** v) {
    if (n < 3) return 2;
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 3;
    CLSID id{0x6ad96da5,0x7738,0x41b8,{0xbf,0x58,0x6e,0xab,0x7a,0xd5,0x89,(unsigned char)_wtoi(v[1])}};
    std::vector<PCIDLIST_ABSOLUTE> paths;
    for (int i=2; i<n; ++i) {
        PIDLIST_ABSOLUTE path = nullptr;
        if (FAILED(SHParseDisplayName(v[i], nullptr, &path, 0, nullptr))) return 4;
        paths.push_back(path);
    }
    IShellItemArray* array = nullptr;
    HRESULT hr=SHCreateShellItemArrayFromIDLists((UINT)paths.size(),paths.data(),&array);
    for (auto path:paths) CoTaskMemFree((void*)path);
    IExecuteCommand* command=nullptr;
    if (SUCCEEDED(hr)) hr=CoCreateInstance(id,nullptr,CLSCTX_LOCAL_SERVER,IID_PPV_ARGS(&command));
    IObjectWithSelection* selected=nullptr;
    if (SUCCEEDED(hr)) hr=command->QueryInterface(IID_PPV_ARGS(&selected));
    if (SUCCEEDED(hr)) hr=selected->SetSelection(array);
    if (SUCCEEDED(hr)) hr=command->Execute();
    if (selected) selected->Release();
    if (command) command->Release();
    if (array) array->Release();
    CoUninitialize();
    if (FAILED(hr)) { std::printf("Shell verb error %08lx\n",(unsigned long)hr); return 5; }
    return 0;
}
