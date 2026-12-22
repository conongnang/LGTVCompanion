#pragma once
#include <cerrno>
#include <cstring>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <sys/socket.h>
#include <unistd.h>

// A request to the kernel to change an address or a neighbour. Body is ifaddrmsg or ndmsg
template <typename Body> struct NetlinkRequest
{
	nlmsghdr header{};
	Body body{};
	char attributes[128] = {};

	NetlinkRequest(unsigned short type, unsigned short flags)
	{
		header.nlmsg_len = NLMSG_LENGTH(sizeof(Body));
		header.nlmsg_type = type;
		header.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK | flags;
	}
	void add(unsigned short type, const void* data, size_t size)
	{
		rtattr* attribute = (rtattr*)((char*)this + NLMSG_ALIGN(header.nlmsg_len));
		attribute->rta_type = type;
		attribute->rta_len = RTA_LENGTH(size);
		memcpy(RTA_DATA(attribute), data, size);
		header.nlmsg_len = NLMSG_ALIGN(header.nlmsg_len) + RTA_ALIGN(attribute->rta_len);
	}
	// Returns 0 or an errno value
	int send()
	{
		int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
		if (fd < 0)
			return errno;
		int result = EIO;
		char reply[4096];
		if (::send(fd, this, header.nlmsg_len, 0) < 0)
			result = errno;
		else if (recv(fd, reply, sizeof(reply), 0) >= (ssize_t)NLMSG_LENGTH(sizeof(nlmsgerr)) && ((nlmsghdr*)reply)->nlmsg_type == NLMSG_ERROR)
			result = -((nlmsgerr*)NLMSG_DATA((nlmsghdr*)reply))->error;
		close(fd);
		return result;
	}
};
