// Variables of MixSets by name, when it was built with a .pdb file, or a float of the game by its address
#pragma once
#include "Game.h"
#include <dbghelp.h>

class Symbols {
public:
	struct Variable {
		uintptr_t address = 0;
		ULONG64 size = 0;
		DWORD type = 0;
	};

	static Variable Find(const std::string& name) {
		Variable variable;
		if (name.starts_with("0x")) {
			variable.address = std::strtoul(name.c_str(), nullptr, 16);
			variable.type = FLOAT_TYPE;
			return variable;
		}
		if (const DWORD64 module = Module())
			SymEnumSymbols(SESSION, module, ("*" + name).c_str(), [](SYMBOL_INFO* symbol, ULONG, void* result) -> BOOL {
				Variable& variable = *static_cast<Variable*>(result);
				variable.address = uintptr_t(symbol->Address);
				SymGetTypeInfo(SESSION, symbol->ModBase, symbol->TypeIndex, TI_GET_BASETYPE, &variable.type);
				SymGetTypeInfo(SESSION, symbol->ModBase, symbol->TypeIndex, TI_GET_LENGTH, &variable.size);
				return FALSE;
			}, &variable);
		return variable;
	}

	static double Get(const Variable& variable) {
		return !variable.address ? NAN : variable.type == FLOAT_TYPE ? At<float>(variable.address) : variable.size == 1 ? At<uint8_t>(variable.address) : At<int>(variable.address);
	}

	static void Set(const Variable& variable, double value) {
		if (!variable.address)
			return;
		if (variable.type == FLOAT_TYPE)
			At<float>(variable.address) = float(value);
		else if (variable.size == 1)
			At<uint8_t>(variable.address) = uint8_t(value);
		else
			At<int>(variable.address) = int(value);
	}

	// For tests/profile.py
	static void SaveFunctions(const std::string& path) {
		FILE* const file = Module() ? _fsopen(path.c_str(), "w", 0x40) : nullptr;
		if (!file)
			return;
		SymEnumSymbols(SESSION, Module(), "*", [](SYMBOL_INFO* symbol, ULONG, void* file) -> BOOL {
			constexpr ULONG FUNCTION = 5;
			if (symbol->Tag == FUNCTION)
				fprintf(static_cast<FILE*>(file), "%08X\t%X\t%s\n", unsigned(symbol->Address - symbol->ModBase), unsigned(symbol->Size), symbol->Name);
			return TRUE;
		}, file);
		fclose(file);
	}

private:
	static constexpr DWORD FLOAT_TYPE = 8;
	static inline const HANDLE SESSION = reinterpret_cast<HANDLE>(0x4D535453); // Any number. Crash handlers of other mods use the one of the process

	static DWORD64 Module() {
		static const DWORD64 module = Load();
		return module;
	}

	static DWORD64 Load() {
		const HMODULE mod = GetModuleHandleA("MixSets.asi");
		char pdb[MAX_PATH] = "";
		if (!mod || !GetEnvironmentVariableA("MIXSETS_TEST_PDB", pdb, MAX_PATH))
			return 0;
		SymSetOptions(SYMOPT_UNDNAME | SYMOPT_CASE_INSENSITIVE);
		SymInitialize(SESSION, nullptr, FALSE);
		return SymLoadModuleEx(SESSION, nullptr, pdb, "MixSets", reinterpret_cast<uintptr_t>(mod), 0x1000000, nullptr, 0);
	}
};
