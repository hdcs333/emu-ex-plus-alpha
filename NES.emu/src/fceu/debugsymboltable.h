#pragma once
// Minimal stub for FCEUX debug symbols (not used by NES.emu frontend)
#include <cstdint>
struct debugSymbol_t { uint32_t offset() const { return 0; } };
class DebugSymbolTable
{
public:
	debugSymbol_t *getSymbol(int, const char *) { return nullptr; }
	debugSymbol_t *getSymbolAtAnyBank(const char *) { return nullptr; }
};
static DebugSymbolTable debugSymbolTable;
