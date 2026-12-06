// Debug aid: QMLHOST_WATCHDOG=<seconds>. If the GUI thread does not process events for that long,
// print its native stack (DbgHelp; exported names when there is no PDB) to stderr, once.
// Used to diagnose hangs in --render of large configs. Off unless the variable is set.
#include <qcoreapplication.h>
#include <qtenvironmentvariables.h>
#include <qtimer.h>

#include <atomic>
#include <cstdio>
#include <thread>

#include <windows.h>
// windows.h first
#include <dbghelp.h>

#include "launch.hpp"

namespace qmlhost {

namespace {

std::atomic<qint64> g_lastBeat {0};

void dumpThread(HANDLE thread) {
	HANDLE process = GetCurrentProcess();
	SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
	SymInitialize(process, nullptr, TRUE);
	SuspendThread(thread);
	CONTEXT ctx {};
	ctx.ContextFlags = CONTEXT_FULL;
	GetThreadContext(thread, &ctx);
	STACKFRAME64 frame {};
	frame.AddrPC.Offset = ctx.Rip;
	frame.AddrPC.Mode = AddrModeFlat;
	frame.AddrFrame.Offset = ctx.Rbp;
	frame.AddrFrame.Mode = AddrModeFlat;
	frame.AddrStack.Offset = ctx.Rsp;
	frame.AddrStack.Mode = AddrModeFlat;
	fprintf(stderr, "QmlHost watchdog: GUI thread stack\n");
	for (int i = 0; i < 80; i++) {
		if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, thread, &frame, &ctx, nullptr, SymFunctionTableAccess64,
		        SymGetModuleBase64, nullptr))
			break;
		if (frame.AddrPC.Offset == 0) break;
		char buf[sizeof(SYMBOL_INFO) + 512] = {};
		auto* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
		sym->SizeOfStruct = sizeof(SYMBOL_INFO);
		sym->MaxNameLen = 511;
		DWORD64 disp = 0;
		char module[MAX_PATH] = "?";
		auto base = SymGetModuleBase64(process, frame.AddrPC.Offset);
		if (base) GetModuleFileNameA(reinterpret_cast<HMODULE>(base), module, MAX_PATH);
		const char* modName = strrchr(module, '\\') ? strrchr(module, '\\') + 1 : module;
		if (SymFromAddr(process, frame.AddrPC.Offset, &disp, sym)) {
			IMAGEHLP_LINE64 line {};
			line.SizeOfStruct = sizeof(line);
			DWORD ld = 0;
			if (SymGetLineFromAddr64(process, frame.AddrPC.Offset, &ld, &line))
				fprintf(stderr, "  #%02d %s!%s+0x%llx (%s:%lu)\n", i, modName, sym->Name, disp, line.FileName, line.LineNumber);
			else
				fprintf(stderr, "  #%02d %s!%s+0x%llx\n", i, modName, sym->Name, disp);
		} else {
			fprintf(stderr, "  #%02d %s+0x%llx\n", i, modName, frame.AddrPC.Offset - base);
		}
	}
	fflush(stderr);
	ResumeThread(thread);
}

} // namespace

void installWatchdog() {
	auto secs = qEnvironmentVariableIntValue("QMLHOST_WATCHDOG");
	if (secs <= 0 || !QCoreApplication::instance()) return;
	HANDLE gui = nullptr;
	DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &gui, 0, FALSE, DUPLICATE_SAME_ACCESS);
	auto* beat = new QTimer(QCoreApplication::instance());
	QObject::connect(beat, &QTimer::timeout, [] { g_lastBeat = static_cast<qint64>(GetTickCount64()); });
	beat->start(100);
	g_lastBeat = static_cast<qint64>(GetTickCount64());
	std::thread([gui, secs] {
		for (;;) {
			Sleep(500);
			auto now = static_cast<qint64>(GetTickCount64());
			if (now - g_lastBeat > secs * 1000LL) {
				dumpThread(gui);
				return;
			}
		}
	}).detach();
}

} // namespace qmlhost
