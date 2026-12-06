// C++/WinRT side of the notification backends (see winrt_bridge.hpp). No Qt headers here.
#include "winrt_bridge.hpp"

#include <winrt/base.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Data.Xml.Dom.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Notifications.Management.h>
#include <winrt/Windows.UI.Notifications.h>

namespace qmlhost::desktop::winrt_bridge {

using namespace winrt;
using namespace winrt::Windows::UI::Notifications;
using namespace winrt::Windows::UI::Notifications::Management;

namespace {
void ensureApartment() {
	try {
		init_apartment(apartment_type::multi_threaded);
	} catch (const hresult_error&) {
		// Already initialized (possibly STA): fine for these calls.
	}
}
} // namespace

bool listenerAvailable(std::wstring& status) {
	ensureApartment();
	try {
		auto listener = UserNotificationListener::Current();
		auto access = listener.GetAccessStatus();
		switch (access) {
		case UserNotificationListenerAccessStatus::Allowed: status = L"UserNotificationListener access allowed"; return true;
		case UserNotificationListenerAccessStatus::Denied: status = L"UserNotificationListener access denied by the user"; return false;
		default: status = L"UserNotificationListener access not granted (unspecified; needs package identity and consent)"; return false;
		}
	} catch (const hresult_error& e) {
		status = L"UserNotificationListener unavailable (no package identity): " + std::wstring(e.message().c_str());
		return false;
	} catch (...) {
		status = L"UserNotificationListener unavailable";
		return false;
	}
}

std::vector<ListenerToast> listenerRead() {
	std::vector<ListenerToast> out;
	ensureApartment();
	try {
		auto listener = UserNotificationListener::Current();
		auto list = listener.GetNotificationsAsync(NotificationKinds::Toast).get();
		for (const auto& n: list) {
			ListenerToast t;
			t.id = n.Id();
			try {
				t.appName = n.AppInfo().DisplayInfo().DisplayName().c_str();
				t.aumid = n.AppInfo().AppUserModelId().c_str();
			} catch (...) {}
			t.createdFileTime = n.CreationTime().time_since_epoch().count();
			try {
				auto binding = n.Notification().Visual().GetBinding(KnownNotificationBindings::ToastGeneric());
				if (binding) {
					for (const auto& text: binding.GetTextElements()) t.texts.emplace_back(text.Text().c_str());
				}
			} catch (...) {}
			out.push_back(std::move(t));
		}
	} catch (...) {
		out.clear();
	}
	return out;
}

bool showToast(const std::wstring& aumid, const std::wstring& xml, const std::wstring& tag, std::wstring& error) {
	ensureApartment();
	try {
		winrt::Windows::Data::Xml::Dom::XmlDocument doc;
		doc.LoadXml(xml);
		ToastNotification toast(doc);
		if (!tag.empty()) toast.Tag(tag);
		auto notifier = ToastNotificationManager::CreateToastNotifier(aumid);
		notifier.Show(toast);
		return true;
	} catch (const hresult_error& e) {
		error = std::wstring(e.message().c_str());
		return false;
	} catch (...) {
		error = L"unknown error";
		return false;
	}
}

} // namespace qmlhost::desktop::winrt_bridge
