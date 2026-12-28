// A game that is closed goes away (P0231; enhanced/win32/win_quit.cpp).
#pragma once

// Once, at startup: the exe's ExitProcess ends the process at once.
void Quit_Prepare();
// The window was closed: the process ends even if the game never gets to it.
void Quit_Watch();
