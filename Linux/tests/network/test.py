#!/usr/bin/env python3
"""The real NetworkManager deactivates a network with DHCP while the daemon turns off a fake TV for a suspend.

NetworkManager removes a DHCP address before it runs the pre-down hook, so the daemon has to keep it for a moment.
Only logind is simulated, as a container cannot suspend. Run it with: Linux/build.sh test-network
"""
import json, os, subprocess, sys, tempfile, threading, time
sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
import fake_tv

DIR = "/run/fake"


def sh(command, check=True):
    env = {k: v for k, v in os.environ.items() if k != "DBUS_SYSTEM_BUS_ADDRESS"}  # the real one
    done = subprocess.run(command, shell=True, capture_output=True, text=True, env=env)
    if check and done.returncode:
        sys.exit(f"FAILED  {command}: {done.stderr}")
    return done.stdout


if sys.argv[1:] == ["tv"]:  # in its own network namespace. Controlled through files
    tv = fake_tv.FakeTv(tempfile.mkdtemp())
    tv.set_power(True)
    while True:
        with open(DIR + "/tv.new", "w") as f:
            json.dump({"on": tv.on, "log": [x for _, x in tv.log]}, f)
        os.rename(DIR + "/tv.new", DIR + "/tv")
        time.sleep(0.02)


def tv():
    with open(DIR + "/tv") as f:
        return json.load(f)


def wait(what, condition, timeout=10):
    start = time.monotonic()
    while not condition():
        if time.monotonic() - start > timeout:
            print("FAILED ", what)
            print(sh("tail -n 40 /var/lib/lgtv-companion/log.txt | grep -v client-key; ip -4 addr show lan0; journalctl -n 30 --no-pager -u NetworkManager -u lgtv-companion", False))
            sys.exit(1)
        time.sleep(0.02)
    print(f"ok      {what} ({time.monotonic() - start:.2f} s)", flush=True)


def address():
    return "10.9.0." in sh("ip -4 addr show lan0")


os.makedirs(DIR + "/drm/card1-HDMI-A-1", exist_ok=True)
for name, value in (("dpms", "On"), ("status", "connected")):
    with open(f"{DIR}/drm/card1-HDMI-A-1/{name}", "w") as f:
        f.write(value)

# the network with the TV and a DHCP server
sh("""ip netns add tv; ip link add lan0 type veth peer name tv0 netns tv
nsenter --net=/run/netns/tv sh -c "ip addr add 10.9.0.1/24 dev tv0; ip link set tv0 up; ip link set lo up"
mkdir -p /etc/NetworkManager/conf.d; printf '[main]\nno-auto-default=*\n' > /etc/NetworkManager/conf.d/test.conf
systemctl restart NetworkManager
nmcli con add type ethernet ifname lan0 con-name lan ipv6.method disabled""")
subprocess.Popen("nsenter --net=/run/netns/tv dnsmasq -k -p 0 -i tv0 --dhcp-range=10.9.0.50,10.9.0.60 --log-facility=/run/fake/dnsmasq", shell=True)
subprocess.Popen(["nsenter", "--net=/run/netns/tv", sys.executable, __file__, "tv"])
sh("nmcli device set lan0 managed yes; nmcli -w 20 con up lan")
wait("address from the DHCP server", address)
wait("TV is running", lambda: os.path.exists(DIR + "/tv"))

# logind
bus = subprocess.Popen(["dbus-daemon", "--session", "--nofork", "--print-address=1", f"--address=unix:path={DIR}/bus"], stdout=subprocess.PIPE, text=True)
os.environ["DBUS_SYSTEM_BUS_ADDRESS"] = bus.stdout.readline().strip()
import dbus, dbus.mainloop.glib
from gi.repository import GLib
from test_daemon import Logind
dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
logind = Logind(dbus.bus.BusConnection(os.environ["DBUS_SYSTEM_BUS_ADDRESS"]))
threading.Thread(target=GLib.MainLoop().run, daemon=True).start()

# the daemon, installed as on a real system
os.makedirs("/etc/systemd/system/lgtv-companion.service.d", exist_ok=True)
with open("/etc/systemd/system/lgtv-companion.service.d/test.conf", "w") as f:
    f.write(f"[Service]\nEnvironment=DBUS_SYSTEM_BUS_ADDRESS=unix:path={DIR}/bus LGTV_COMPANION_DRM={DIR}/drm\n")
persistent = int(os.environ.get("PERSISTENT", 1))
with open(DIR + "/config.json", "w") as f:
    json.dump({"Device1": {"Name": "TV", "IP": "10.9.0.1", "MAC": ["00:11:22:33:44:55"], "SessionKey": fake_tv.KEY, "WOL": 1, "Subnet": "255.255.255.0",
                           "NewSockConnect": True, "PersistentConnectionLevel": persistent, "Enabled": True},
               "LGTV Companion": {"Version": 3, "LogLevel": 4, "PowerOnTimeOut": 20}}, f)
sh("/src/Linux/install.sh --config /run/fake/config.json")
wait("daemon is ready", lambda: logind.locks)
wait("daemon talked to the TV", lambda: "Power state is ON" in sh("cat /var/lib/lgtv-companion/log.txt", False))
time.sleep(2.5)

for attempt in range(2):
    locks = len(logind.locks)
    logind.sleeping = True
    # NetworkManager leaves virtual interfaces alone when it sleeps, but this deactivates it in the same way
    subprocess.Popen(["env", "-u", "DBUS_SYSTEM_BUS_ADDRESS", "nmcli", "device", "disconnect", "lan0"], stdout=subprocess.DEVNULL)
    while address():  # the worst case: NetworkManager is faster than the daemon
        pass
    logind.PrepareForSleep(True)
    wait("TV is off", lambda: not tv()["on"], 4.5)
    logind.wait_released(5)
    wait("NetworkManager has finished", lambda: "(disconnected)" in sh("nmcli -g GENERAL.STATE device show lan0"), 5)
    assert not address(), "the address was left behind"

    logind.sleeping = False
    logind.PrepareForSleep(False)
    sh("nmcli -w 20 con up lan")
    wait("address is back", address, 15)
    wait("TV is on", lambda: tv()["on"], 20)
    wait("lock was taken again", lambda: len(logind.locks) > locks)
    time.sleep(3)
    lifetime = sh("ip -4 addr show lan0")
    assert "valid_lft 10sec" not in lifetime and address(), lifetime
print("ok      all")
bus.terminate()
