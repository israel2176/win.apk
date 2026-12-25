// jump_list.h -- the jump list of an app: the menu of its taskbar button and Start entry, whose tasks start
// Win.apk.exe --run <app> --view <url> (native_shortcuts.cpp gives it the app's shortcuts). No Java in it:
// winapk-jump-list-test drives it.

#pragma once

#include <string>
#include <vector>

#include <windows.h>

namespace winapk::host::jump_list {

struct Entry {
    std::wstring url, label, icon;  // icon: an .ico, empty for the launcher's own
};

// Makes `entries` the tasks of the AppUserModelID `id`; none takes its list away. On a thread in a
// single-threaded apartment.
HRESULT publish(const std::wstring& id, const std::wstring& launcher, const std::wstring& apk,
                const std::vector<Entry>& entries);

}  // namespace winapk::host::jump_list
