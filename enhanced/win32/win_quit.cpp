// enhanced/win32/win_quit.cpp: a game that is closed goes away (P0231). Names made up.
//
// The original ends with ExitProcess, which unloads every DLL in turn on a thread whose fellows have just been killed
// where they stood: one that held a lock a DLL then wants (a graphics driver's, say) leaves the process there for good,
// with no window, spinning on a core. By then the game has shut everything of its own down, so there is nothing left to
// unload properly: the exe's ExitProcess is TerminateProcess here. And a game whose window is closed while a frame is
// stuck in the driver never reads the "quit" that posts, and one that quits can wait for ever on the way down (for the
// render thread, a driver, a file): both are ended after a while.
#if defined(T6_STORE)
#include "enhanced/win_quit.h"
#include <windows.h>

extern "C" __declspec(dllimport) BOOL WINAPI TerminateProcess(HANDLE process, UINT exitCode);

extern volatile int com_quitInProgress;  // set by Com_Quit_f as it starts

namespace
{
enum { PATIENCE_MS = 10000 };  // saving, stopping the recorder and leaving a match take a second or two

void WINAPI EndNow(UINT exitCode)
{
	TerminateProcess(GetCurrentProcess(), exitCode);
}

volatile bool s_closed;  // the window was

DWORD WINAPI Watch(void *)
{
	while (!s_closed && !com_quitInProgress)
		Sleep(500);
	Sleep(PATIENCE_MS);
	TerminateProcess(GetCurrentProcess(), 1);
	return 0;
}

bool Same(const char *a, const char *b)
{
	while (*a && *a == *b)
		++a, ++b;
	return *a == *b;
}
}  // namespace

void Quit_Prepare()
{
	static bool done;
	if (done)
		return;
	done = true;
	if (const HANDLE thread = CreateThread(nullptr, 0, Watch, nullptr, 0, nullptr))
		CloseHandle(thread);
	using ProtectFunction = BOOL(WINAPI *)(void *address, SIZE_T size, DWORD protection, DWORD *previous);
	const auto Protect = reinterpret_cast<ProtectFunction>(GetProcAddress(GetModuleHandleA("kernel32.dll"), "VirtualProtect"));
	if (Protect == nullptr)
		return;
	unsigned char *const exe = reinterpret_cast<unsigned char *>(GetModuleHandleA(nullptr));
	const auto at = [&](DWORD rva) { return reinterpret_cast<const DWORD *>(exe + rva); };
	const DWORD header = *at(0x3C);
	// the import directory: name table, time, forwarder, DLL name, address table
	for (const DWORD *import = at(*at(header + 0x90)); import[4]; import += 5)
	{
		if (!import[0])
			continue;
		const unsigned long long *name = reinterpret_cast<const unsigned long long *>(at(import[0]));
		void **slot = reinterpret_cast<void **>(exe + import[4]);
		for (; *name; ++name, ++slot)
		{
			if (*name >> 63 || !Same(reinterpret_cast<const char *>(exe + static_cast<DWORD>(*name) + 2), "ExitProcess"))
				continue;
			DWORD protection;
			if (Protect(slot, sizeof(*slot), PAGE_READWRITE, &protection))
			{
				*slot = reinterpret_cast<void *>(&EndNow);
				Protect(slot, sizeof(*slot), protection, &protection);
			}
		}
	}
}

void Quit_Watch()
{
	s_closed = true;
}
#endif
