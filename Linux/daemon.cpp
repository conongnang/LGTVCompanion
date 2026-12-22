// lgtv-companiond: feeds the power events of a Linux system into the same Companion core as the Windows service.
//
//   logind PrepareForSleep / PrepareForShutdown	-> suspend, resume, shutdown, reboot
//   /sys/class/drm/*/dpms							-> displays on / off
//   NetworkManager pre-down hook					-> the TV is off before the network goes down for suspend
#include "address_keeper.h"
#include "../LGTV Companion Service/companion.h"
#include "../Common/common_app_define.h"
#include "../Common/tools.h"
#include "ipc_v2_linux.h"
#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <linux/input.h>
#include <map>
#include <poll.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <systemd/sd-bus.h>
#include <unistd.h>

namespace fs = std::filesystem;

#define POLL_INTERVAL		500		// ms between checks of the display state
#define STABLE_POLLS		4		// "off" and "nothing connected" must last this many checks, so that changing session or mode is ignored
#define BUSY_LIMIT			4000	// ms to wait for the TV. logind allows 5 seconds by default (InhibitDelayMaxSec)

#define LOGIN1				"org.freedesktop.login1"
#define LOGIN1_PATH			"/org/freedesktop/login1"
#define LOGIN1_MANAGER		"org.freedesktop.login1.Manager"

namespace {

enum class Displays { Unknown, On, Off, None };	// None: nothing is connected, e.g. the TV dropped HDMI when it was turned off

const char* toString(Displays d)
{
	switch (d)
	{
	case Displays::On:		return "on";
	case Displays::Off:		return "off";
	case Displays::None:	return "none connected";
	default:				return "unknown";
	}
}
std::string environment(const char* name, const char* fallback)
{
	const char* value = std::getenv(name);
	return value && *value ? value : fallback;
}
std::string readLine(const fs::path& file)
{
	std::string line;
	std::ifstream stream(file);
	std::getline(stream, line);
	return line;
}
Displays readDisplays(const std::string& drm)
{
	Displays result = Displays::None;
	std::error_code ec;
	for (auto& entry : fs::directory_iterator(drm, ec))
	{
		if (readLine(entry.path() / "status") != "connected")
			continue;
		if (readLine(entry.path() / "dpms") == "On")
			return Displays::On;
		result = Displays::Off;
	}
	return result;
}

// Tells that somebody uses the PC. Only looks at whether there was input, and only while it is needed
class InputActivity
{
	std::map<std::string, int> devices_;
public:
	~InputActivity() { stop(); }
	void stop()
	{
		for (auto& device : devices_)
			close(device.second);
		devices_.clear();
	}
	bool poll()
	{
		std::error_code ec;
		for (auto& entry : fs::directory_iterator("/dev/input", ec))
		{
			std::string path = entry.path().string();
			if (entry.path().filename().string().rfind("event", 0) != 0 || devices_.count(path))
				continue;
			int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
			if (fd >= 0)
				devices_[path] = fd;
		}
		bool active = false;
		for (auto it = devices_.begin(); it != devices_.end();)
		{
			input_event event;
			ssize_t n;
			while ((n = read(it->second, &event, sizeof(event))) == sizeof(event))
				if (event.type == EV_KEY || event.type == EV_REL) // not EV_ABS, as the sticks of a gamepad drift
					active = true;
			if (n < 0 && errno != EAGAIN && errno != EINTR) // unplugged
			{
				close(it->second);
				it = devices_.erase(it);
			}
			else
				++it;
		}
		return active;
	}
};

class Daemon
{
	Companion& companion_;
	sd_bus* bus_ = nullptr;
	int lock_ = -1;
	std::mutex suspend_mutex_;			// the logind signal and the network hook both report a suspend
	bool suspended_ = false;
	std::atomic<bool> suspending_{ false };
	bool shutting_down_ = false;
	std::atomic<Displays> displays_{ Displays::Unknown };
	Displays last_reading_ = Displays::Unknown;
	int same_readings_ = 0;
	InputActivity input_;
	AddressKeeper addresses_;
	const std::string drm_ = environment("LGTV_COMPANION_DRM", "/sys/class/drm");

	void takeLock()
	{
		if (lock_ >= 0)
			return;
		sd_bus_message* reply = nullptr;
		sd_bus_error error = SD_BUS_ERROR_NULL;
		int fd = -1;
		if (sd_bus_call_method(bus_, LOGIN1, LOGIN1_PATH, LOGIN1_MANAGER, "Inhibit", &error, &reply, "ssss",
			"sleep:shutdown", "LGTV Companion", "Turning off the TV", "delay") >= 0 && sd_bus_message_read(reply, "h", &fd) >= 0)
			lock_ = fcntl(fd, F_DUPFD_CLOEXEC, 3);
		else
			std::cerr << "Could not get a delay lock from logind: " << (error.message ? error.message : "unknown error") << std::endl;
		sd_bus_error_free(&error);
		sd_bus_message_unref(reply);
	}
	void releaseLock()
	{
		if (lock_ >= 0)
			close(lock_);
		lock_ = -1;
	}
	void waitForTv()
	{
		for (int ms = 0; ms < BUSY_LIMIT; ms += 50)
		{
			Sleep(50);
			if (!companion_.isBusy())
				return;
		}
	}
	void setDisplays(Displays state)
	{
		displays_ = state;
		input_.stop();
		companion_.systemEvent(state == Displays::On ? EVENT_SYSTEM_DISPLAYON : EVENT_SYSTEM_DISPLAYOFF);
	}
	void onSleep(bool start)
	{
		if (start)
		{
			suspend();
			releaseLock();
			return;
		}
		takeLock();
		{
			std::lock_guard<std::mutex> guard(suspend_mutex_);
			suspended_ = false;
		}
		companion_.systemEvent(EVENT_SYSTEM_RESUME);
		displays_ = Displays::Unknown; // reports DISPLAYON when a display is on
		last_reading_ = Displays::Unknown;
		suspending_ = false;
	}
	void onShutdown(bool start, const std::string& type)
	{
		if (!start)
		{
			// cancelled
			shutting_down_ = false;
			displays_ = Displays::Unknown;
			takeLock();
			return;
		}
		if (shutting_down_)
			return;
		shutting_down_ = true;
		int kind = EVENT_SHUTDOWN_TYPE_UNSURE;
		if (type == "reboot" || type == "soft-reboot" || type == "kexec")
			kind = EVENT_SHUTDOWN_TYPE_REBOOT;
		else if (type == "power-off" || type == "halt")
			kind = EVENT_SHUTDOWN_TYPE_SHUTDOWN;
		companion_.systemEvent(kind, type.empty() ? "unknown" : type);
		companion_.systemEvent(EVENT_SYSTEM_SHUTDOWN);
		companion_.shutdown(true);
		waitForTv();
		releaseLock();
	}
	static int onSleepSignal(sd_bus_message* message, void* self, sd_bus_error*)
	{
		int start = 0;
		if (sd_bus_message_read(message, "b", &start) >= 0)
			((Daemon*)self)->onSleep(start);
		return 0;
	}
	static int onShutdownSignal(sd_bus_message* message, void* self, sd_bus_error*)
	{
		// PrepareForShutdownWithMetadata (systemd 255) comes first. PrepareForShutdown is for older versions
		int start = 0;
		std::string type;
		if (sd_bus_message_read(message, "b", &start) < 0)
			return 0;
		if (sd_bus_message_has_signature(message, "ba{sv}") > 0 && sd_bus_message_enter_container(message, 'a', "{sv}") > 0)
		{
			while (sd_bus_message_enter_container(message, 'e', "sv") > 0)
			{
				const char* key = nullptr;
				const char* value = nullptr;
				sd_bus_message_read(message, "s", &key);
				if (key && std::string(key) == "type" && sd_bus_message_read(message, "v", "s", &value) >= 0 && value)
					type = value;
				else
					sd_bus_message_skip(message, "v");
				sd_bus_message_exit_container(message);
			}
		}
		((Daemon*)self)->onShutdown(start, type);
		return 0;
	}

public:
	Daemon(Companion& companion, std::vector<std::string> tvs) : companion_(companion), addresses_(std::move(tvs)) {}
	~Daemon()
	{
		releaseLock();
		sd_bus_flush_close_unref(bus_);
	}
	// May be called by the bus (main thread) and by the network hook (socket thread). The second one waits for the first
	void suspend()
	{
		std::lock_guard<std::mutex> guard(suspend_mutex_);
		if (suspended_)
			return;
		suspended_ = true;
		suspending_ = true;
		addresses_.start();
		companion_.systemEvent(EVENT_SYSTEM_SUSPEND); // returns when the TV is off
		addresses_.stop();
	}
	std::string control(const std::string& request)
	{
		if (request == "@predown")
		{
			// a network interface goes down. Only of interest if it is because of a suspend
			sd_bus* bus = nullptr;
			int sleeping = 0;
			if (sd_bus_open_system(&bus) >= 0)
				sd_bus_get_property_trivial(bus, LOGIN1, LOGIN1_PATH, LOGIN1_MANAGER, "PreparingForSleep", nullptr, 'b', &sleeping);
			sd_bus_flush_close_unref(bus);
			if (sleeping)
				suspend();
			return "ok";
		}
		if (request == "@status")
		{
			nlohmann::json status;
			status["version"] = tools::narrow(APP_VERSION);
			status["displays"] = toString(displays_);
			status["displays_now"] = toString(readDisplays(drm_));
			status["suspending"] = suspending_.load();
			return status.dump();
		}
		return "unknown request";
	}
	bool connect()
	{
		int r = sd_bus_open_system(&bus_);
		if (r >= 0)
			r = sd_bus_match_signal(bus_, nullptr, LOGIN1, LOGIN1_PATH, LOGIN1_MANAGER, "PrepareForSleep", onSleepSignal, this);
		if (r >= 0)
			r = sd_bus_match_signal(bus_, nullptr, LOGIN1, LOGIN1_PATH, LOGIN1_MANAGER, "PrepareForShutdownWithMetadata", onShutdownSignal, this);
		if (r >= 0)
			r = sd_bus_match_signal(bus_, nullptr, LOGIN1, LOGIN1_PATH, LOGIN1_MANAGER, "PrepareForShutdown", onShutdownSignal, this);
		if (r < 0)
		{
			std::cerr << "Could not connect to logind: " << strerror(-r) << std::endl;
			return false;
		}
		takeLock();
		return true;
	}
	void checkDisplays()
	{
		if (suspending_ || shutting_down_) // the displays go off by themselves
			return;
		{
			std::lock_guard<std::mutex> guard(suspend_mutex_); // the network hook may be first to report a suspend
			if (!suspended_)
				addresses_.update();
		}
		Displays reading = readDisplays(drm_);
		same_readings_ = reading == last_reading_ ? same_readings_ + 1 : 1;
		last_reading_ = reading;

		if (reading == Displays::On)
		{
			if (displays_ != Displays::On)
				setDisplays(Displays::On);
		}
		else if (reading == Displays::Off)
		{
			if (same_readings_ < STABLE_POLLS)
				return;
			if (displays_ == Displays::On)
				setDisplays(Displays::Off);
			else
				displays_ = Displays::Off;
			input_.stop();
		}
		else if (same_readings_ >= STABLE_POLLS)
		{
			// A TV that is off can look disconnected, and then the desktop has no display to turn on.
			// After boot and resume turn it on, and after "displays off" do so when the PC is used.
			// While the displays are on it was turned off by other means, e.g. the remote: leave it alone
			if (displays_ == Displays::Unknown || (displays_ == Displays::Off && input_.poll()))
				setDisplays(Displays::On);
		}
	}
	int run(int signal_fd)
	{
		while (true)
		{
			int r;
			while ((r = sd_bus_process(bus_, nullptr)) > 0);
			if (r < 0)
			{
				std::cerr << "Lost the connection to the system bus: " << strerror(-r) << std::endl;
				return 1;
			}
			checkDisplays();
			pollfd fds[2] = { { sd_bus_get_fd(bus_), (short)sd_bus_get_events(bus_), 0 }, { signal_fd, POLLIN, 0 } };
			poll(fds, 2, POLL_INTERVAL);
			if (fds[1].revents)
			{
				if (!shutting_down_)
				{
					// stopped or restarted by the administrator: leave the TV as it is
					companion_.shutdown(true);
					waitForTv();
				}
				return 0;
			}
		}
	}
};

int addDevice(int argc, char* argv[])
{
	in_addr address;
	std::string mac = argc > 4 ? argv[4] : "";
	int digits = 0;
	for (unsigned char c : mac)
		digits += isxdigit(c) ? 1 : 0;
	int hdmi = argc > 5 ? atoi(argv[5]) : 0;
	if (argc < 5 || argc > 6 || inet_pton(AF_INET, argv[3], &address) != 1 || digits != 12 || (argc == 6 && (hdmi < 1 || hdmi > 4)))
	{
		std::cerr << "Usage: lgtv-companiond --add-device NAME IP MAC [HDMI input of this PC, 1-4]" << std::endl;
		return 2;
	}
	Preferences prefs(CONFIG_FILE);
	if (!prefs.isInitialised())
	{
		std::cerr << "The existing configuration file is invalid" << std::endl;
		return 1;
	}
	Device device;
	device.name = argv[2];
	device.ip = argv[3];
	device.mac_addresses.push_back(mac);
	device.subnet = tools::getSubnetMask(device.ip);
	if (hdmi)
	{
		device.sourceHdmiInput = hdmi;
		device.set_hdmi_input_on_power_on = true;
	}
	prefs.devices_.push_back(device);
	umask(0027); // the pairing key will be stored in this file
	if (!prefs.writeToDisk())
	{
		std::cerr << "Could not write the configuration to " << prefs.data_path_ << std::endl;
		return 1;
	}
	std::cout << "Added. Now run 'sudo systemctl restart lgtv-companion' and accept the pairing request on the TV." << std::endl;
	return 0;
}

// Replaces the configuration with the JSON on stdin and restarts the service. The settings window runs this with pkexec
int writeConfig()
{
	std::string text;
	char buffer[4096];
	while (std::cin.read(buffer, sizeof(buffer)) || std::cin.gcount() > 0)
		if (text.append(buffer, std::cin.gcount()).size() > 1024 * 1024)
			break;

	umask(0027);
	const fs::path folder = tools::narrow(tools::dataPath());
	const fs::path target = folder / "config.json", temporary = folder / "config.json.new";
	std::error_code ec;
	auto fail = [&](const std::string& message) {
		fs::remove(temporary, ec);
		std::cerr << message << std::endl;
		return 1;
	};
	try
	{
		nlohmann::json config = nlohmann::json::parse(text);
		size_t devices = 0;
		if (!config.at("LGTV Companion").at("Version").is_number())
			return fail("Invalid configuration");
		for (auto& item : config.items())
		{
			if (item.key() == "LGTV Companion")
				continue;
			in_addr address;
			devices++;
			if (item.key().rfind("Device", 0) != 0 || inet_pton(AF_INET, item.value().at("IP").get<std::string>().c_str(), &address) != 1)
				return fail("Invalid IP address of " + item.key());
			for (auto& mac : item.value().at("MAC"))
			{
				int digits = 0;
				for (unsigned char c : mac.get<std::string>())
					digits += isxdigit(c) ? 1 : 0;
				if (digits != 12)
					return fail("Invalid MAC address of " + item.key());
			}
		}
		{
			std::ofstream out(temporary);
			out << config.dump(4) << std::endl;
			if (!out)
				return fail("Could not write to " + folder.string());
		}
		// the service must be able to read it
		Preferences check(L"config.json.new");
		if (!check.isInitialised() || check.devices_.size() != devices)
			return fail("Invalid configuration");
	}
	catch (std::exception const& e)
	{
		return fail(std::string("Invalid configuration: ") + e.what());
	}
	fs::rename(temporary, target, ec);
	if (ec)
		return fail("Could not replace " + target.string() + ": " + ec.message());
	if (!std::getenv("LGTV_COMPANION_DATA") && std::system("/usr/bin/systemctl restart lgtv-companion.service") != 0)
	{
		std::cerr << "Saved, but the service could not be restarted" << std::endl;
		return 1;
	}
	return 0;
}
} // namespace

int main(int argc, char* argv[])
{
	std::string option = argc > 1 ? argv[1] : "";
	if (option == "--add-device")
		return addDevice(argc, argv);
	if (option == "--write-config")
		return writeConfig();
	if (option == "--nm-pre-down")
	{
		std::string reply;
		ipc::sendToDaemon("@predown", &reply);
		return 0; // never hold up the network because of an error here
	}
	if (option != "")
	{
		std::cout << "lgtv-companiond " << tools::narrow(APP_VERSION) << "\nOptions: --add-device NAME IP MAC [HDMI]" << std::endl;
		return option == "--version" || option == "--help" ? 0 : 2;
	}

	// before any thread is created, so that all of them inherit it
	sigset_t signals;
	sigemptyset(&signals);
	sigaddset(&signals, SIGTERM);
	sigaddset(&signals, SIGINT);
	pthread_sigmask(SIG_BLOCK, &signals, nullptr);
	signal(SIGPIPE, SIG_IGN);
	int signal_fd = signalfd(-1, &signals, SFD_CLOEXEC);

	Preferences prefs(CONFIG_FILE);
	if (!prefs.isInitialised())
	{
		std::cerr << "Could not read " << prefs.data_path_ << "config.json" << std::endl;
		return 1;
	}
	if (prefs.devices_.empty())
	{
		std::cerr << "No devices configured. Add one with: sudo lgtv-companiond --add-device NAME IP MAC [HDMI]" << std::endl;
		return 0;
	}
	if (prefs.user_idle_mode_)
		std::cerr << "User idle mode is enabled in the configuration, but is not supported on Linux yet" << std::endl;
	if (prefs.topology_support_)
	{
		std::cerr << "Monitor topology is enabled in the configuration, but is not supported on Linux yet" << std::endl;
		prefs.topology_support_ = false;
	}

	std::atomic<Daemon*> daemon_ptr{ nullptr };
	IpcServer2::control_handler = [&](const std::string& request) {
		Daemon* daemon = daemon_ptr;
		return daemon ? daemon->control(request) : std::string("starting");
	};
	int result;
	{
		Companion companion(prefs);
		std::vector<std::string> tvs;
		for (auto& device : prefs.devices_)
			tvs.push_back(device.ip);
		Daemon daemon(companion, tvs);
		if (!daemon.connect())
			return 1;
		daemon_ptr = &daemon;
		companion.systemEvent(EVENT_SYSTEM_BOOT);
		result = daemon.run(signal_fd);
		companion.shutdown(false);
	}
	std::cout.flush();
	std::cerr.flush();
	// The I/O threads of the core are detached and may still wait for a TV that does not answer
	_exit(result);
}
