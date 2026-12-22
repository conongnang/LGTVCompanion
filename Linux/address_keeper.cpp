#include "address_keeper.h"
#include "netlink.h"
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <iostream>
#include <net/if.h>

#define REMEMBER_SECONDS	10	// the address may already be gone when the suspend is noticed
#define LIFETIME_SECONDS	10	// the kernel removes the address by itself if this process does not

namespace {
	// Calls fn(name, address, mask) for every IPv4 address
	template <typename F> bool forEachAddress(F fn)
	{
		ifaddrs* list = nullptr;
		if (getifaddrs(&list) != 0)
			return false;
		for (ifaddrs* i = list; i; i = i->ifa_next)
			if (i->ifa_addr && i->ifa_netmask && i->ifa_addr->sa_family == AF_INET && !(i->ifa_flags & IFF_LOOPBACK))
				fn(std::string(i->ifa_name), ((sockaddr_in*)i->ifa_addr)->sin_addr.s_addr, ((sockaddr_in*)i->ifa_netmask)->sin_addr.s_addr);
		freeifaddrs(list);
		return true;
	}
	int changeAddress(bool add, const std::string& interface, uint32_t address, uint32_t mask)
	{
		NetlinkRequest<ifaddrmsg> request(add ? RTM_NEWADDR : RTM_DELADDR, add ? NLM_F_CREATE | NLM_F_EXCL : 0);
		request.body.ifa_family = AF_INET;
		request.body.ifa_prefixlen = __builtin_popcount(mask);
		request.body.ifa_index = if_nametoindex(interface.c_str());
		uint32_t broadcast = address | ~mask;
		request.add(IFA_LOCAL, &address, sizeof(address));
		request.add(IFA_ADDRESS, &address, sizeof(address));
		request.add(IFA_BROADCAST, &broadcast, sizeof(broadcast));
		if (add)
		{
			ifa_cacheinfo lifetime{};
			lifetime.ifa_prefered = lifetime.ifa_valid = LIFETIME_SECONDS;
			request.add(IFA_CACHEINFO, &lifetime, sizeof(lifetime));
		}
		return request.send();
	}
}
void AddressKeeper::update()
{
	std::map<std::string, Address> current;
	const auto now = std::chrono::steady_clock::now();
	forEachAddress([&](const std::string& name, uint32_t address, uint32_t mask)
		{
			for (auto& ip : tvs_)
			{
				in_addr tv{};
				if (inet_pton(AF_INET, ip.c_str(), &tv) != 1 || (address & mask) != (tv.s_addr & mask))
					continue;
				Address& entry = current[ip];
				if (ntohl(mask) > ntohl(entry.mask)) // the most specific subnet, like the routing table
					entry = { name, address, mask, now };
			}
		});
	for (auto& [ip, entry] : current)
		addresses_[ip] = entry;
}
void AddressKeeper::restore()
{
	for (auto& [ip, entry] : addresses_)
	{
		if (std::chrono::steady_clock::now() - entry.seen > std::chrono::seconds(REMEMBER_SECONDS))
			continue;
		bool present = false;
		if (!forEachAddress([&, &wanted = entry](const std::string&, uint32_t address, uint32_t) { present |= address == wanted.address; }) || present)
			continue;
		if (changeAddress(true, entry.interface, entry.address, entry.mask) == 0)
			added_.push_back(entry);
	}
}
void AddressKeeper::start()
{
	stop();
	for (auto& [ip, entry] : addresses_) // so that the time limit only applies to what happened before
		if (std::chrono::steady_clock::now() - entry.seen <= std::chrono::seconds(REMEMBER_SECONDS))
			entry.seen = std::chrono::steady_clock::now();
	stop_ = false;
	thread_ = std::thread([this] {
		while (!stop_)
		{
			restore();
			std::this_thread::sleep_for(std::chrono::milliseconds(20));
		}
		});
}
void AddressKeeper::stop()
{
	stop_ = true;
	if (thread_.joinable())
		thread_.join();
	for (auto& entry : added_)
		changeAddress(false, entry.interface, entry.address, entry.mask);
	if (!added_.empty())
		std::cout << "Kept the address on " << added_.front().interface << " until the TV was off" << std::endl;
	added_.clear();
}
