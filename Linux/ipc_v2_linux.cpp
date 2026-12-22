#include "ipc_v2_linux.h"
#include "../Common/common_app_define.h"
#include "../Common/tools.h"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

using boost::system::error_code;
using boost::asio::local::stream_protocol;

std::string ipc::socketPath(void)
{
	const char* path = std::getenv("LGTV_COMPANION_SOCKET");
	return path && *path ? path : tools::narrow(PIPENAME);
}
bool ipc::sendToDaemon(const std::string& line, std::string* reply, int timeout_ms)
{
	sockaddr_un address{};
	address.sun_family = AF_UNIX;
	std::string path = socketPath();
	if (path.size() >= sizeof(address.sun_path))
		return false;
	path.copy(address.sun_path, path.size());
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return false;
	timeval timeout{ timeout_ms / 1000, (timeout_ms % 1000) * 1000 };
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
	std::string out = line + "\n";
	bool ok = connect(fd, (sockaddr*)&address, sizeof(address)) == 0
		&& ::send(fd, out.data(), out.size(), MSG_NOSIGNAL) == (ssize_t)out.size();
	if (ok && reply)
	{
		char c;
		ssize_t n;
		reply->clear();
		while ((n = recv(fd, &c, 1, 0)) == 1 && c != '\n')
			*reply += c;
		ok = n == 1;
	}
	close(fd);
	return ok;
}

IpcServer2::IpcServer2(std::wstring, void (*callback)(std::wstring, LPVOID), LPVOID object)
	: path_(ipc::socketPath()), callback_(callback), object_(object)
{
	try
	{
		unlink(path_.c_str());
		stream_protocol::endpoint endpoint(path_);
		acceptor_.open(endpoint.protocol());
		mode_t old_mask = umask(0177); // closed until the group is set
		error_code ec;
		acceptor_.bind(endpoint, ec);
		umask(old_mask);
		if (ec)
			throw boost::system::system_error(ec);
		struct stat data;
		if (stat(tools::narrow(tools::dataPath()).c_str(), &data) == 0 && chown(path_.c_str(), (uid_t)-1, data.st_gid) == 0)
			chmod(path_.c_str(), 0660);
		acceptor_.listen();
		accept();
	}
	catch (std::exception const& e)
	{
		std::cerr << "Commands are unavailable, could not listen on " << path_ << ": " << e.what() << std::endl;
	}
	thread_ = std::thread([this] {
		auto work = boost::asio::make_work_guard(io_);
		io_.run();
		});
}
IpcServer2::~IpcServer2()
{
	terminate();
}
void IpcServer2::accept()
{
	acceptor_.async_accept([this](error_code ec, Socket socket)
		{
			if (ec == boost::asio::error::operation_aborted)
				return;
			if (!ec)
			{
				auto client = std::make_shared<Client>(std::move(socket));
				clients_.push_back(client);
				read(client);
			}
			else
				Sleep(100); // e.g. out of file descriptors
			accept();
		});
}
void IpcServer2::read(std::shared_ptr<Client> client)
{
	boost::asio::async_read_until(client->socket, client->buffer, '\n', [this, client](error_code ec, std::size_t)
		{
			if (ec)
				return drop(client);
			std::string line;
			std::istream stream(&client->buffer);
			std::getline(stream, line);
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			try
			{
				if (!line.empty() && line[0] == '@')
					queue(client, control_handler ? control_handler(line) : "unsupported");
				else if (!line.empty())
					callback_(tools::widen(line), object_);
			}
			catch (std::exception const& e)
			{
				std::cerr << "Error while processing a command: " << e.what() << std::endl;
			}
			read(client);
		});
}
void IpcServer2::queue(std::shared_ptr<Client> client, std::string line)
{
	if (client->outgoing.size() > 1000) // the client does not read
		return drop(client);
	client->outgoing.push_back(std::move(line) + "\n");
	if (client->outgoing.size() == 1)
		write(client);
}
void IpcServer2::write(std::shared_ptr<Client> client)
{
	boost::asio::async_write(client->socket, boost::asio::buffer(client->outgoing.front()), [this, client](error_code ec, std::size_t)
		{
			if (ec)
				return drop(client);
			client->outgoing.pop_front();
			if (!client->outgoing.empty())
				write(client);
		});
}
void IpcServer2::drop(std::shared_ptr<Client> client)
{
	error_code ec;
	client->socket.close(ec);
	clients_.erase(std::remove(clients_.begin(), clients_.end(), client), clients_.end());
}
bool IpcServer2::send(std::wstring msg, int index)
{
	boost::asio::post(io_, [this, index, line = tools::narrow(msg)]
		{
			auto clients = clients_;
			for (int i = 0; i < (int)clients.size(); i++)
				if (index < 0 || index == i)
					queue(clients[i], line);
		});
	return true;
}
bool IpcServer2::terminate()
{
	if (!thread_.joinable())
		return false;
	io_.stop();
	thread_.join();
	unlink(path_.c_str());
	return true;
}
