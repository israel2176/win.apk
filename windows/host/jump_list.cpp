// jump_list.cpp -- see jump_list.h.

#include "jump_list.h"

#include <propsys.h>
#include <shlobj.h>

namespace winapk::host::jump_list {

namespace {

// PKEY_Title
const PROPERTYKEY kTitle = {{0xf29f85e0, 0x4ff9, 0x1068, {0xab, 0x91, 0x08, 0x00, 0x2b, 0x27, 0xb3, 0xd9}}, 2};

IShellLinkW* link_to(const std::wstring& launcher, const std::wstring& apk, const Entry& e) {
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) return nullptr;
    link->SetPath(launcher.c_str());
    link->SetArguments((L"--run \"" + apk + L"\" --view \"" + e.url + L"\"").c_str());
    if (!e.icon.empty()) link->SetIconLocation(e.icon.c_str(), 0);
    IPropertyStore* props = nullptr;
    bool titled = false;
    if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&props)))) {
        PROPVARIANT v;
        PropVariantInit(&v);
        v.vt = VT_LPWSTR;
        v.pwszVal = const_cast<wchar_t*>(e.label.c_str());  // read, not freed: no PropVariantClear
        titled = SUCCEEDED(props->SetValue(kTitle, v)) && SUCCEEDED(props->Commit());
        props->Release();
    }
    if (titled) return link;
    link->Release();
    return nullptr;
}

}  // namespace

HRESULT publish(const std::wstring& id, const std::wstring& launcher, const std::wstring& apk,
                const std::vector<Entry>& entries) {
    ICustomDestinationList* list = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_DestinationList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&list));
    if (FAILED(hr)) return hr;
    if (entries.empty()) {
        hr = list->DeleteList(id.c_str());
        list->Release();
        return hr;
    }
    UINT slots = 0;
    IObjectArray* removed = nullptr;
    IObjectCollection* tasks = nullptr;
    hr = list->SetAppID(id.c_str());
    if (SUCCEEDED(hr)) hr = list->BeginList(&slots, IID_PPV_ARGS(&removed));
    if (SUCCEEDED(hr)) {
        removed->Release();
        hr = CoCreateInstance(CLSID_EnumerableObjectCollection, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&tasks));
    }
    if (SUCCEEDED(hr)) {
        for (const Entry& e : entries) {
            if (IShellLinkW* link = link_to(launcher, apk, e)) {
                tasks->AddObject(link);
                link->Release();
            }
        }
        IObjectArray* all = nullptr;
        hr = tasks->QueryInterface(IID_PPV_ARGS(&all));
        if (SUCCEEDED(hr)) {
            hr = list->AddUserTasks(all);
            all->Release();
        }
        if (SUCCEEDED(hr)) hr = list->CommitList();
        tasks->Release();
    }
    list->Release();
    return hr;
}

}  // namespace winapk::host::jump_list
