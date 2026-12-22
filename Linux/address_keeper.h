#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <thread>
#include <vector>

// When the PC suspends, NetworkManager first removes the addresses that it got through DHCP, and then waits for the
// pre-down hook with the link still up. The TV would be out of reach, so the address is put back until the TV is off.
// Needs CAP_NET_ADMIN
class AddressKeeper
{
	struct Address
	{
		std::string interface;
		uint32_t address = 0;
		uint32_t mask = 0;
		std::chrono::steady_clock::time_point seen;
	};
	const std::vector<std::string> tvs_;
	std::map<std::string, Address> addresses_;	// by IP of the TV: the address of this PC in the same subnet
	std::vector<Address> added_;
	std::thread thread_;
	std::atomic<bool> stop_{ false };

	void restore();

public:
	explicit AddressKeeper(std::vector<std::string> tvs) : tvs_(std::move(tvs)) {}
	~AddressKeeper() { stop(); }
	void update();	// remembers the current addresses. Call this regularly, but not between start and stop
	void start();
	void stop();
};
