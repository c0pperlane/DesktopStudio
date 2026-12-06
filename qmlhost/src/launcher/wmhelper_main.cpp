// QmlHostWmHelper.exe: elevated WM helper (/SUBSYSTEM:WINDOWS, no Qt, static CRT).
// Runs elevated via Scheduled Task to position/decorate elevated windows that UIPI blocks
// QmlHostCore.exe from touching. Uses wWinMain so Windows never allocates a console window.
#include <string>

#include <windows.h>

#include "win/wmhelper.hpp"

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
	namespace wh = qmlhost::wmhelper;
	auto client = wh::clientArg(GetCommandLineW());
	if (client.empty()) {
		auto dir = wh::moduleDir();
		client = dir + L"\\qt\\QmlHostCore.exe";
		if (!wh::fileExists(client)) client = dir + L"\\QmlHostCore.exe";
	}
	return wh::runHelper(client);
}
