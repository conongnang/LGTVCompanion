#include "../LGTV Companion Service/transient_arp.h"
#include "../Common/tools.h"
#include "netlink.h"
#include <arpa/inet.h>
#include <linux/neighbour.h>
#include <net/if.h>

namespace {
	// Adds (mac given) or deletes a neighbour entry. Returns 0 or an errno value
	int changeNeighbour(int if_index, uint32_t address, const unsigned char* mac)
	{
		NetlinkRequest<ndmsg> request(mac ? RTM_NEWNEIGH : RTM_DELNEIGH, mac ? NLM_F_CREATE | NLM_F_REPLACE : 0);
		request.body.ndm_family = AF_INET;
		request.body.ndm_ifindex = if_index;
		request.body.ndm_state = NUD_PERMANENT;
		request.add(NDA_DST, &address, sizeof(address));
		if (mac)
			request.add(NDA_LLADDR, mac, 6);
		return request.send();
	}
}
void TransientArp::createTransientLocalNetEntry(std::string ip, unsigned char mac[6], NET_LUID&, std::string& status)
{
	std::string nic = tools::getInterfaceForIP(ip);
	in_addr address{};
	if (nic.empty() || inet_pton(AF_INET, ip.c_str(), &address) != 1)
	{
		status = "ARP override skipped, the device is not on a local subnet";
		return;
	}
	int index = (int)if_nametoindex(nic.c_str());
	int error = changeNeighbour(index, address.s_addr, mac);
	if (error)
	{
		status = "ARP override failed on " + nic + ": " + strerror(error);
		return;
	}
	status = "ARP override on " + nic;
	if_index_ = index;
	address_ = address.s_addr;
}
TransientArp::~TransientArp()
{
	if (if_index_)
		changeNeighbour(if_index_, address_, nullptr);
}
