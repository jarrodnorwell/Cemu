#pragma once

// Cached interpreter for Cafe OS usermode code. Used instead of Cemu's regular interpreter when the recompiler is off.
// Every instruction is decoded once. The result lives in a table with one 8 byte slot per PPC instruction, see CachedInterpreter.cpp
// Cemu itself only calls CemuIOS::RunTimeslice() and CemuIOS::CodeChanged(). The bridge turns it on and off for each game.

// returns false if there is not enough address space, in which case the regular interpreter is used
bool CachedInterpreter_Init();
void CachedInterpreter_Shutdown(); // no PPC code may be running
