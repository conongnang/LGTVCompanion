#include "../LGTV Companion Service/transient_arp.h"
#include "../Common/tools.h"
#include <arpa/inet.h>
#include <linux/neighbour.h>
#include <linux/rtnetlink.h>
#include <net/if.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {
	// Adds (mac given) or deletes a neighbour entry. Returns 0 or an errno value
	int changeNeighbour(int if_index, uint32_t address, const unsigned char* mac)
	{
		struct {
			nlmsghdr header;
			ndmsg neighbour;
			char attributes[64];
		} request{};
		request.header.nlmsg_len = NLMSG_LENGTH(sizeof(ndmsg));
		request.header.nlmsg_type = mac ? RTM_NEWNEIGH : RTM_DELNEIGH;
		request.header.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK | (mac ? NLM_F_CREATE | NLM_F_REPLACE : 0);
		request.neighbour.ndm_family = AF_INET;
		request.neighbour.ndm_ifindex = if_index;
		request.neighbour.ndm_state = NUD_PERMANENT;
		auto add = [&](unsigned short type, const void* data, size_t size)
			{
				rtattr* attribute = (rtattr*)((char*)&request + NLMSG_ALIGN(request.header.nlmsg_len));
				attribute->rta_type = type;
				attribute->rta_len = RTA_LENGTH(size);
				memcpy(RTA_DATA(attribute), data, size);
				request.header.nlmsg_len = NLMSG_ALIGN(request.header.nlmsg_len) + RTA_ALIGN(attribute->rta_len);
			};
		add(NDA_DST, &address, sizeof(address));
		if (mac)
			add(NDA_LLADDR, mac, 6);

		int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
		if (fd < 0)
			return errno;
		int result = EIO;
		char reply[4096];
		if (send(fd, &request, request.header.nlmsg_len, 0) < 0)
			result = errno;
		else if (recv(fd, reply, sizeof(reply), 0) >= (ssize_t)NLMSG_LENGTH(sizeof(nlmsgerr)) && ((nlmsghdr*)reply)->nlmsg_type == NLMSG_ERROR)
			result = -((nlmsgerr*)NLMSG_DATA((nlmsghdr*)reply))->error;
		close(fd);
		return result;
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
