#pragma once
// C++/WinRT calls kept out of Qt translation units (Qt's keyword macros and C++/WinRT headers do
// not mix well). Plain std types only.

#include <cstdint>
#include <string>
#include <vector>

namespace qmlhost::desktop::winrt_bridge {

// UserNotificationListener: true when access is Allowed. `status` explains otherwise
// (no package identity, denied, unspecified).
bool listenerAvailable(std::wstring& status);

struct ListenerToast {
	uint32_t id = 0;
	std::wstring appName;
	std::wstring aumid;
	int64_t createdFileTime = 0;
	std::vector<std::wstring> texts;
};
// Current toasts (newest last). Call off the GUI thread; empty on error.
std::vector<ListenerToast> listenerRead();

// Shows a toast through ToastNotificationManager for `aumid`. Returns false with `error` set.
bool showToast(const std::wstring& aumid, const std::wstring& xml, const std::wstring& tag, std::wstring& error);

} // namespace qmlhost::desktop::winrt_bridge
