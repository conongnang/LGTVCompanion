// Linux implementations of the platform dependent functions in Common/tools.h
#include "../Common/tools.h"
#include <arpa/inet.h>
#include <codecvt>
#include <cstdlib>
#include <ifaddrs.h>
#include <locale>
#include <net/if.h>

namespace {
	using Utf8 = std::wstring_convert<std::codecvt_utf8<wchar_t>>;

	// Calls fn(name, address, netmask) for every IPv4 interface address, until it returns true
	template <typename F> void forEachIPv4(F fn)
	{
		ifaddrs* list = nullptr;
		if (getifaddrs(&list) != 0)
			return;
		for (ifaddrs* i = list; i; i = i->ifa_next)
		{
			if (!i->ifa_addr || !i->ifa_netmask || i->ifa_addr->sa_family != AF_INET || (i->ifa_flags & IFF_LOOPBACK))
				continue;
			if (fn(std::string(i->ifa_name), ((sockaddr_in*)i->ifa_addr)->sin_addr, ((sockaddr_in*)i->ifa_netmask)->sin_addr))
				break;
		}
		freeifaddrs(list);
	}
	std::string toString(in_addr address)
	{
		char buf[INET_ADDRSTRLEN] = {};
		inet_ntop(AF_INET, &address, buf, sizeof(buf));
		return buf;
	}
}
std::wstring tools::widen(std::string input)
{
	try { return Utf8().from_bytes(input); }
	catch (std::range_error const&) { return L""; }
}
std::string tools::narrow(std::wstring input)
{
	try { return Utf8().to_bytes(input); }
	catch (std::range_error const&) { return ""; }
}
std::vector<std::string> tools::getLocalIP(void)
{
	std::vector<std::string> ips;
	forEachIPv4([&](const std::string&, in_addr address, in_addr mask)
		{
			ips.push_back(toString(address) + "/" + std::to_string(__builtin_popcount(mask.s_addr)));
			return false;
		});
	return ips;
}
std::string tools::getSubnetMask(std::string ip)
{
	std::string result = "255.255.255.0";
	in_addr target{};
	if (inet_pton(AF_INET, ip.c_str(), &target) == 1)
		forEachIPv4([&](const std::string&, in_addr address, in_addr mask)
			{
				if ((address.s_addr & mask.s_addr) != (target.s_addr & mask.s_addr))
					return false;
				result = toString(mask);
				return true;
			});
	return result;
}
std::string tools::getInterfaceForIP(const std::string& ip)
{
	std::string result;
	uint32_t longest = 0;
	in_addr target{};
	if (inet_pton(AF_INET, ip.c_str(), &target) == 1)
		forEachIPv4([&](const std::string& name, in_addr address, in_addr mask)
			{
				// prefer the most specific subnet, like the routing table does
				if ((address.s_addr & mask.s_addr) == (target.s_addr & mask.s_addr) && ntohl(mask.s_addr) > longest)
				{
					longest = ntohl(mask.s_addr);
					result = name;
				}
				return false;
			});
	return result;
}
std::wstring tools::dataPath(void)
{
	const char* dir = std::getenv("LGTV_COMPANION_DATA");
	std::string path = dir && *dir ? dir : "/var/lib/lgtv-companion";
	if (path.back() != '/')
		path += '/';
	return tools::widen(path);
}
