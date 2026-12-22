#pragma once
// Windows types and calls that the shared code uses, for platforms that do not have them
#ifdef _WIN32
#include <windows.h>
#else
#include <chrono>
#include <cstdint>
#include <cstring>
#include <thread>

typedef uint8_t		BYTE;
typedef uint32_t	DWORD;
typedef void*		LPVOID;
struct NET_LUID { uint64_t Value; };	// Windows only. Kept so that the value in a shared config.json is preserved

inline void Sleep(DWORD ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
#endif
