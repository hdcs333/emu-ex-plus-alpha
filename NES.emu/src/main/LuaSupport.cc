#include <string>
#include <fceu/types.h>
#include <fceu/debug.h>
#include <fceu/video.h>
#include "LuaSupport.hh"

// debugger counters referenced by fceu/lua-engine.cpp; NES.emu frontend doesn't compile debug.cpp
bool break_asap = false;
uint64 total_cycles_base = 0;
uint64 total_instructions = 0;
void ResetDebugStatisticsCounters() {}
void ResetCyclesCounter() {}
void ResetInstructionsCounter() {}

// 256-entry RGB palette for FCEUD_GetPalette (filled from FCEUD_SetPalette in Main.cc)
unsigned char fceuPaletteRGB[256][3];

void fceuWrapperRequestAppExit(void) {}
void FCEUI_SaveSnapshotAs() {}
void FCEUI_SetSnapshotAsName(std::string) {}
