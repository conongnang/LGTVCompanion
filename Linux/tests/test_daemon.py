#!/usr/bin/env python3
"""Runs the real binaries against a fake TV, a fake logind and a fake /sys/class/drm.

Run as root in the build container (UDP port 9 and a private system bus are needed): Linux/build.sh test
"""
import json, os, subprocess, sys, tempfile, threading, time, unittest

import dbus, dbus.mainloop.glib, dbus.service
from gi.repository import GLib
from fake_tv import FakeTv, KEY

BIN = os.environ.get("BIN", os.path.join(os.path.dirname(__file__), "../build"))
MANAGER = "org.freedesktop.login1.Manager"


class Logind(dbus.service.Object):
    def __init__(self, bus):
        self.name = dbus.service.BusName("org.freedesktop.login1", bus)
        super().__init__(bus, "/org/freedesktop/login1")
        self.locks, self.sleeping = [], False

    @dbus.service.method(MANAGER, in_signature="ssss", out_signature="h")
    def Inhibit(self, what, who, why, mode):
        r, w = os.pipe()
        self.locks.append(r)
        fd = dbus.types.UnixFd(w)
        os.close(w)
        return fd

    @dbus.service.method("org.freedesktop.DBus.Properties", in_signature="ss", out_signature="v")
    def Get(self, interface, name):
        return dbus.Boolean(self.sleeping)

    @dbus.service.signal(MANAGER, signature="b")
    def PrepareForSleep(self, start): pass

    @dbus.service.signal(MANAGER, signature="b")
    def PrepareForShutdown(self, start): pass

    @dbus.service.signal(MANAGER, signature="ba{sv}")
    def PrepareForShutdownWithMetadata(self, start, metadata): pass

    def wait_released(self, timeout=6):
        """Seconds until the daemon let go of its lock"""
        start = time.monotonic()
        fd = self.locks[-1]
        import select
        ready, _, _ = select.select([fd], [], [], timeout)
        assert ready, "the lock was not released in time"
        return time.monotonic() - start


def read(path):
    with open(path) as f:
        return f.read()


def wait(condition, timeout=6):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if condition():
            return True
        time.sleep(0.02)
    return False


class DaemonTest(unittest.TestCase):
    session_key = KEY
    connector = ("connected", "On")
    settings = {}
    persistent = 1
    tv_on = False

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        d = self.tmp.name
        self.tv = FakeTv(d, port=3001)
        self.tv.set_power(self.tv_on)
        self.config = os.path.join(d, "config.json")
        config = {"Device1": {"Name": "Test TV", "IP": "127.0.0.1", "MAC": ["00:11:22:33:44:55"], "SessionKey": self.session_key,
                               "WOL": 2, "SetHdmiInput": True, "SetHdmiInputDelay": 0, "SourceHdmiInput": 2, "NewSockConnect": True,
                               "PersistentConnectionLevel": self.persistent, "CheckHdmiInputWhenPoweringOff": False, "Enabled": True, "NicLuid": 1689399783849984},
                   "LGTV Companion": {"Version": 3, "LogLevel": 4, "PowerOnTimeOut": 20, "RemoteStream": True, **self.settings}}
        with open(self.config, "w") as f:
            json.dump(config, f)
        for name in ("card1-HDMI-A-1", "card1-DP-1", "card1-Writeback-1"):
            os.makedirs(os.path.join(d, "drm", name))
        self.drm("disconnected", "Off", "card1-DP-1")
        self.drm("unknown", "On", "card1-Writeback-1")
        self.drm(*self.connector)
        self.env = dict(os.environ, LGTV_COMPANION_DATA=d, LGTV_COMPANION_SOCKET=os.path.join(d, "s"), LGTV_COMPANION_DRM=os.path.join(d, "drm"))
        logind.locks.clear()
        logind.sleeping = False
        self.daemon = subprocess.Popen([os.path.join(BIN, "lgtv-companiond")], env=self.env)
        self.assertTrue(wait(lambda: logind.locks), "daemon did not take a lock")

    def tearDown(self):
        self.daemon.terminate()
        self.assertEqual(self.daemon.wait(8), 0)
        self.tv.close()
        result = self._outcome.result
        if any(t is self for t, _ in result.failures + result.errors):
            print(read(os.path.join(self.tmp.name, "log.txt")))
        self.tmp.cleanup()

    def drm(self, status, dpms, name="card1-HDMI-A-1"):
        for file, value in (("dpms", dpms), ("status", status)):
            with open(os.path.join(self.tmp.name, "drm", name, file), "w") as f:
                f.write(value + "\n")

    def cli(self, *args):
        out = subprocess.run([os.path.join(BIN, "lgtvcli"), *args], env=self.env, capture_output=True, text=True, timeout=25).stdout
        return json.loads(out)

    def hook(self):
        return subprocess.Popen([os.path.join(BIN, "lgtv-companiond"), "--nm-pre-down"], env=self.env)

    def wait_on(self):
        self.assertTrue(wait(lambda: self.tv.on), "the TV was not turned on")
        self.assertTrue(wait(lambda: any(x.startswith("system.launcher/launch") for _, x in self.tv.log)), "HDMI was not set")


class Power(DaemonTest):
    def test_boot_wakes_tv_and_sets_input(self):
        self.wait_on()
        self.assertGreater(self.tv.wol, 0)
        self.assertIn("com.webos.app.hdmi2", self.tv.log[-1][1])

    def test_displays_off_and_on(self):
        self.wait_on()
        self.drm("connected", "Off")
        self.assertTrue(wait(lambda: not self.tv.on))
        self.drm("connected", "On")
        self.assertTrue(wait(lambda: self.tv.on))

    def test_short_display_off_is_ignored(self):
        self.wait_on()
        self.drm("connected", "Off")
        time.sleep(1)
        self.drm("connected", "On")
        time.sleep(3)
        self.assertEqual(self.tv.count("system/turnOff"), 0)

    def test_disconnect_while_on_or_off_is_ignored(self):
        self.wait_on()
        self.drm("disconnected", "Off")
        time.sleep(3)
        self.assertEqual(self.tv.count("system/turnOff"), 0)
        self.drm("connected", "Off")
        self.assertTrue(wait(lambda: not self.tv.on))
        wol = self.tv.wol
        self.drm("disconnected", "Off")  # the TV drops HDMI because it was turned off
        time.sleep(3)
        self.assertEqual(self.tv.wol, wol)
        self.assertFalse(self.tv.on)

    def test_suspend_and_resume(self):
        self.wait_on()
        logind.sleeping = True
        logind.PrepareForSleep(True)
        hooks = [self.hook(), self.hook()]  # two network interfaces
        self.assertLess(logind.wait_released(), 2)
        self.assertEqual(self.tv.count("system/turnOff"), 1)  # was off before the lock was released
        for h in hooks:
            self.assertEqual(h.wait(3), 0)
        self.drm("connected", "Off")
        time.sleep(3)
        logind.sleeping = False
        logind.PrepareForSleep(False)
        time.sleep(1)
        self.assertFalse(self.tv.on)
        self.drm("connected", "On")
        self.assertTrue(wait(lambda: self.tv.on))
        self.assertEqual(self.tv.count("system/turnOff"), 1)
        self.assertEqual(len(logind.locks), 2)  # a new lock for the next suspend

    def test_network_hook_is_enough(self):
        self.wait_on()
        logind.sleeping = True
        self.assertEqual(self.hook().wait(5), 0)
        self.assertEqual(self.tv.count("system/turnOff"), 1)

    def test_network_hook_without_suspend_does_nothing(self):
        self.wait_on()
        self.assertEqual(self.hook().wait(5), 0)
        time.sleep(0.5)
        self.assertEqual(self.tv.count("system/turnOff"), 0)

    def test_suspend_with_unresponsive_tv_stays_in_time_limit(self):
        self.wait_on()
        self.tv.answer_power_off = False
        logind.PrepareForSleep(True)
        self.assertLess(logind.wait_released(), 4.7)

    def test_shutdown(self):
        self.wait_on()
        logind.PrepareForShutdownWithMetadata(True, {"type": "power-off"})
        logind.PrepareForShutdown(True)
        self.assertLess(logind.wait_released(), 4.7)
        self.assertEqual(self.tv.count("system/turnOff"), 1)

    def test_reboot_keeps_tv_on(self):
        self.wait_on()
        logind.PrepareForShutdownWithMetadata(True, {"type": "reboot"})
        logind.PrepareForShutdown(True)
        logind.wait_released()
        self.drm("connected", "Off")
        time.sleep(3)
        self.assertEqual(self.tv.count("system/turnOff"), 0)

    def test_restart_of_service_keeps_tv_on(self):
        self.wait_on()
        self.daemon.terminate()
        self.daemon.wait(6)
        self.assertEqual(self.tv.count("system/turnOff"), 0)

    def test_cli(self):
        self.wait_on()
        state = self.cli("-request", "com.webos.service.tvpower/power/getPowerState")
        self.assertEqual(state["Device1"]["payload"]["state"], "Active")
        self.assertEqual(self.cli("-status")["displays"], "on")
        self.cli("-streaming_connect")
        self.assertTrue(wait(lambda: not self.tv.on))
        self.cli("-streaming_disconnect")
        self.assertTrue(wait(lambda: self.tv.on))
        self.cli("-poweroff", "test tv")
        self.assertTrue(wait(lambda: not self.tv.on))
        self.assertIn("payload", self.cli("-poweron")["Device1"])
        self.assertTrue(self.tv.on)

    def test_cli_when_tv_ignores_a_handshake(self):
        self.wait_on()
        self.tv.ignore_next = True
        state = self.cli("-request", "com.webos.service.tvpower/power/getPowerState")
        self.assertEqual(state["Device1"]["payload"]["state"], "Active")
        self.assertEqual(self.tv.count("IGNORED"), 1)

    def test_settings_window(self):
        self.wait_on()
        pictures = os.environ.get("PICTURES", self.tmp.name)
        done = subprocess.run([os.path.join(BIN, "gui_test"), pictures], capture_output=True, text=True, timeout=50,
                              env=dict(self.env, LGTV_COMPANION_BIN=BIN, QT_QPA_PLATFORM="offscreen"))
        print(done.stdout, done.stderr)
        self.assertEqual(done.returncode, 0)

    def test_autodisable(self):
        self.wait_on()
        self.cli("-autodisable", "Test TV")
        time.sleep(0.2)
        self.drm("connected", "Off")
        time.sleep(3)
        self.assertEqual(self.tv.count("system/turnOff"), 0)


class NoPersistentConnection(DaemonTest):
    persistent = 0

    def test_suspend_when_tv_ignores_a_handshake(self):
        self.wait_on()
        time.sleep(3.5)  # the idle connection is closed
        self.tv.ignore_next = True
        logind.PrepareForSleep(True)
        self.assertLess(logind.wait_released(), 3.5)
        self.assertEqual(self.tv.count("IGNORED"), 1)
        self.assertEqual(self.tv.count("system/turnOff"), 1)


class NothingConnectedAtBoot(DaemonTest):
    connector = ("disconnected", "Off")

    def test_tv_is_turned_on(self):
        self.wait_on()


class Pairing(DaemonTest):
    session_key = ""

    def test_key_is_saved(self):
        self.assertTrue(wait(lambda: self.tv.count("PAIRING")))
        self.assertTrue(wait(lambda: json.loads(read(self.config))["Device1"]["SessionKey"] == KEY))
        self.assertEqual(json.loads(read(self.config))["Device1"]["NicLuid"], 1689399783849984)


class Cli(unittest.TestCase):
    def test_unreachable_tv_does_not_block(self):
        # 192.0.2.0/24 is reserved for documentation, so there is never an answer
        with tempfile.TemporaryDirectory() as d:
            env = dict(os.environ, LGTV_COMPANION_DATA=d)
            subprocess.run([os.path.join(BIN, "lgtv-companiond"), "--add-device", "TV", "192.0.2.1", "00:11:22:33:44:55"], env=env, check=True, capture_output=True)
            config = json.loads(read(os.path.join(d, "config.json")))
            config["Device1"]["SessionKey"] = KEY
            with open(os.path.join(d, "config.json"), "w") as f:
                json.dump(config, f)
            out = subprocess.run([os.path.join(BIN, "lgtvcli"), "-request", "x"], env=env, capture_output=True, text=True, timeout=10).stdout
            self.assertIn("error", json.loads(out)["Device1"])


class WriteConfig(unittest.TestCase):
    def test_invalid_configuration_is_refused(self):
        good = {"Device1": {"Name": "TV", "IP": "10.0.0.3", "MAC": ["00:11:22:33:44:55"]}, "LGTV Companion": {"Version": 3}}
        bad = ["", "[]", "{}", json.dumps({**good, "Device1": {"IP": "10.0.0.3"}}), json.dumps({**good, "Other": good["Device1"]}),
               json.dumps({**good, "Device1": {**good["Device1"], "IP": "x"}}), json.dumps({**good, "Device1": {**good["Device1"], "MAC": ["00"]}})]
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "config.json")
            def write(text):
                return subprocess.run([os.path.join(BIN, "lgtv-companiond"), "--write-config"], input=text, text=True, capture_output=True,
                                      env=dict(os.environ, LGTV_COMPANION_DATA=d)).returncode
            self.assertEqual(write(json.dumps(good)), 0)
            self.assertEqual(os.stat(path).st_mode & 0o777, 0o640)
            for text in bad:
                self.assertEqual(write(text), 1, text)
                self.assertEqual(json.loads(read(path)), good)
                self.assertEqual(os.listdir(d), ["config.json"])


class AddDevice(unittest.TestCase):
    def test_add_device(self):
        with tempfile.TemporaryDirectory() as d:
            def add(*args):
                return subprocess.run([os.path.join(BIN, "lgtv-companiond"), "--add-device", *args], capture_output=True,
                                      env=dict(os.environ, LGTV_COMPANION_DATA=d)).returncode
            self.assertEqual(add("TV", "10.0.0.300", "00:11:22:33:44:55"), 2)
            self.assertEqual(add("TV", "10.0.0.3", "00:11:22:33:44"), 2)
            self.assertEqual(add("Living room", "10.0.0.3", "00:11:22:33:44:55", "2"), 0)
            self.assertEqual(add("Second", "10.0.0.4", "00:11:22:33:44:66"), 0)
            config = json.loads(read(os.path.join(d, "config.json")))
            self.assertEqual(config["Device1"]["Name"], "Living room")
            self.assertEqual(config["Device1"]["SourceHdmiInput"], 2)
            self.assertEqual(config["Device2"]["IP"], "10.0.0.4")


if __name__ == "__main__":
    if sys.argv[1:] == ["--list"]:
        for suite in unittest.defaultTestLoader.loadTestsFromModule(sys.modules["__main__"]):
            for test in suite:
                print(test.id().replace("__main__.", ""))
        sys.exit()
    dbus.mainloop.glib.threads_init()
    dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
    logind = Logind(dbus.bus.BusConnection(os.environ["DBUS_SYSTEM_BUS_ADDRESS"]))
    threading.Thread(target=GLib.MainLoop().run, daemon=True).start()
    unittest.main()
