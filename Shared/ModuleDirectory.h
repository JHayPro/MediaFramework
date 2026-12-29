// ModuleDirectory.h
#pragma once
#include <filesystem>
#include <windows.h>

// Folder containing the calling DLL (each DLL gets its own copy of this inline function)
inline std::filesystem::path ModuleDirectory()
{
	HMODULE module = nullptr;
	wchar_t path[MAX_PATH]{};
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			reinterpret_cast<LPCWSTR>(&ModuleDirectory), &module) ||
		!GetModuleFileNameW(module, path, MAX_PATH)) {
		return L"Data\\F4SE\\Plugins";
	}
	return std::filesystem::path(path).parent_path();
}
