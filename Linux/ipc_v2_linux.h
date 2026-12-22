#pragma once
#include "../Common/platform.h"
#include <boost/asio.hpp>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Same interface as the named pipe server on Windows, on a Unix socket with newline-delimited UTF-8 messages.
// Who may connect is decided by the permissions of the socket: root and the group that owns the data folder.
class IpcServer2
{
public:
	IpcServer2(std::wstring name, void (*callback)(std::wstring, LPVOID), LPVOID object);
	~IpcServer2();
	bool send(std::wstring msg, int client = -1);
	bool terminate();

	// Lines that start with '@' are requests to the daemon itself. The returned text is sent back as one line.
	// Set this before the server is created.
	inline static std::function<std::string(const std::string&)> control_handler;

private:
	using Socket = boost::asio::local::stream_protocol::socket;
	struct Client {
		Socket socket;
		boost::asio::streambuf buffer{ 64 * 1024 };
		std::deque<std::string> outgoing;
		explicit Client(Socket s) : socket(std::move(s)) {}
	};
	void accept();
	void read(std::shared_ptr<Client>);
	void queue(std::shared_ptr<Client>, std::string);
	void write(std::shared_ptr<Client>);
	void drop(std::shared_ptr<Client>);

	std::string path_;
	void (*callback_)(std::wstring, LPVOID);
	LPVOID object_;
	boost::asio::io_context io_;	// run by one thread, which owns clients_
	boost::asio::local::stream_protocol::acceptor acceptor_{ io_ };
	std::vector<std::shared_ptr<Client>> clients_;
	std::thread thread_;
};

namespace ipc
{
	std::string socketPath(void);
	// Send one line to the daemon. If reply is given, wait for one line back
	bool sendToDaemon(const std::string& line, std::string* reply = nullptr, int timeout_ms = 5000);
}
