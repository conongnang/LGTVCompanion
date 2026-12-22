#pragma once
#include "platform.h"
#include <cstdint>
#include <vector>
#include <string>

namespace tools
{
	std::wstring							widen(std::string input);
	std::string								narrow(std::wstring input);
	std::string								tolower(std::string input);
	std::wstring							tolower(std::wstring input);
	std::vector<std::string>				stringsplit(std::string, std::string);
#ifdef _WIN32
	std::wstring							getWndText(HWND);
#endif
	void									removeFile(const std::wstring& file);
	void									replaceAllInPlace(std::string& str, const std::string& from, const std::string& to);
	std::string								validateArgument(std::string argument, std::string validation_list);
#ifdef _WIN32
	DWORD									keyCodeFromWmKeyDown(LPARAM lParam);
	DWORD									keyCodeFromRawKeyboard(const RAWKEYBOARD& keyboard);
	std::wstring							keyNameFromCode(DWORD key_code);
#endif
	std::vector <std::string>				getLocalIP(void);
	std::string								getSubnetMask(std::string ip);
	bool									isSameSubnet(const char* ip1, const char* ip2, const char* subnetMask);
#ifdef _WIN32
	bool									startScheduledTask(std::wstring task_folder, std::wstring task_name);
#endif
	bool									compareUsingWildcard(const std::wstring& text, const std::wstring& pattern);
#ifdef _WIN32
	std::string								getIPfromLUID(uint64_t&);
	std::string								getIPfromLUIDandEndpoint(uint64_t&, std::string& );
#else
	std::wstring							dataPath(void);						// folder of the configuration and log, ends with a slash
	std::string								getInterfaceForIP(const std::string& ip);	// name of the network interface that is on the same subnet, or empty
#endif
}

