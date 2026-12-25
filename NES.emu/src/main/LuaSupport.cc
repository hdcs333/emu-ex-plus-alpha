#include <string>
#include <cstdarg>
#include <cstdio>
#include <cstdint>
#include <stdint.h>
#include <fceu/types.h>
#include <fceu/debug.h>
#include <fceu/video.h>
#include <fceu/cheat.h>
#include <fceu/driver.h>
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

// FCEUX Lua console callbacks (no debugger window in NES.emu)
int LuaPrintfToWindowConsole(const char *__restrict format, ...) throw()
{
	va_list ap;
	va_start(ap, format);
	int ret = vfprintf(stderr, format, ap);
	va_end(ap);
	return ret;
}
void PrintToWindowConsole(intptr_t, const char *) {}
void WinLuaOnStart(intptr_t) {}
void WinLuaOnStop(intptr_t) {}

// Screen pixel access for Lua gui.getpixel / gui.gdscreenshot
extern uint8 *XBuf;
extern uint8 *XBackBuf;

uint32 GetScreenPixel(int x, int y, bool usebackup)
{
	if(x < 0 || x > 255 || y < 0 || y > 255)
		return (uint32)-1;
	uint8 *buf = usebackup ? XBackBuf : XBuf;
	if(!buf)
		return (uint32)-1;
	uint8 idx = buf[(y * 256) + x];
	uint8 r = fceuPaletteRGB[idx][0];
	uint8 g = fceuPaletteRGB[idx][1];
	uint8 b = fceuPaletteRGB[idx][2];
	return ((uint32)r << 16) | ((uint32)g << 8) | (uint32)b;
}

int GetScreenPixelPalette(int x, int y, bool usebackup)
{
	if(x < 0 || x > 255 || y < 0 || y > 255)
		return -1;
	uint8 *buf = usebackup ? XBackBuf : XBuf;
	if(!buf)
		return -1;
	return buf[(y * 256) + x] & 0x3f;
}

// memory.readbyte() source
uint8 GetMem(uint16 A)
{
	return (uint8)FCEU_CheatGetByte(A);
}

// Old FCEUX cheat API used by Lua emu.addgamegenie/emu.delgamegenie; backed by NES.emu's cheats list
void RebuildSubCheats(void);

int FCEUI_AddCheat(const char *name, uint32 addr, uint8 val, int compare, int type, int status, bool rebuild)
{
	CHEATF c;
	c.name = name ? name : "";
	c.status = status;
	CHEATCODE code;
	code.addr = (uint16)addr;
	code.val = val;
	code.compare = compare;
	code.type = type;
	c.codes.push_back(code);
	cheats.push_back(std::move(c));
	if(rebuild)
		RebuildSubCheats();
	return 1;
}

int FCEUI_DelCheat(uint32 which)
{
	if(which >= cheats.size())
		return 0;
	cheats.erase(cheats.begin() + which);
	RebuildSubCheats();
	return 1;
}

int FCEUI_GetCheat(uint32 which, std::string *name, uint32 *a, uint8 *v, int *compare, int *s, int *type)
{
	if(which >= cheats.size())
		return 0;
	auto &c = cheats[which];
	if(name)
		*name = c.name;
	if(a)
		*a = c.codes.empty() ? 0 : (uint32)c.codes[0].addr;
	if(v)
		*v = c.codes.empty() ? 0 : c.codes[0].val;
	if(compare)
		*compare = c.codes.empty() ? -1 : c.codes[0].compare;
	if(s)
		*s = c.status;
	if(type)
		*type = c.codes.empty() ? 0 : c.codes[0].type;
	return 1;
}
