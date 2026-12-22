// Drives the settings window without a display. Needs LGTV_COMPANION_DATA with a config.json and LGTV_COMPANION_BIN.
// Pictures of the pages are written to the folder given as argument.
#include "../gui/main_window.h"
#include <QApplication>
#include <QCheckBox>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTabWidget>
#include <cstdio>
#include <functional>

static int failures = 0;
static void check(bool ok, const char* what)
{
	printf("%s  %s\n", ok ? "ok    " : "FAILED", what);
	failures += !ok;
}
static bool waitFor(std::function<bool()> condition, int ms = 15000)
{
	QElapsedTimer timer;
	timer.start();
	while (!condition() && timer.elapsed() < ms)
		QApplication::processEvents(QEventLoop::AllEvents, 20);
	return condition();
}
static QJsonObject config()
{
	QFile file(qEnvironmentVariable("LGTV_COMPANION_DATA") + "/config.json");
	file.open(QIODevice::ReadOnly);
	return QJsonDocument::fromJson(file.readAll()).object();
}
static bool shows(MainWindow& window, const QString& text)
{
	for (auto* label : window.findChildren<QLabel*>())
		if (label->text().contains(text))
			return true;
	return false;
}
template <typename T> static T* byText(MainWindow& window, const QString& text)
{
	for (auto* widget : window.findChildren<T*>())
		if (widget->text() == text)
			return widget;
	return nullptr;
}

int main(int argc, char* argv[])
{
	QApplication app(argc, argv);
	const QJsonObject before = config();
	const QString key = before["Device1"].toObject()["SessionKey"].toString();
	MainWindow window;
	window.ask_ = false;
	window.show();
	auto* save = byText<QPushButton>(window, "Save");
	check(!window.isDirty() && !save->isEnabled(), "nothing to save after start");

	byText<QPushButton>(window, "Test connection")->click();
	check(waitFor([&] { return shows(window, "connection works (on)"); }), "test connection");

	if (qEnvironmentVariableIsSet("TEST_SCAN")) // on a real network, with the configured TV turned on
	{
		byText<QPushButton>(window, "Find TVs")->click();
		check(waitFor([&] { return shows(window, "No other TVs found"); }), "the scan finds the configured TV");
	}
	auto* tabs = window.findChild<QTabWidget*>();
	const char* names[] = { "tvs", "settings", "log" };
	for (int i = 0; i < 3 && argc > 1; i++)
	{
		tabs->setCurrentIndex(i);
		QApplication::processEvents();
		window.grab().save(QString("%1/%2.png").arg(argv[1], names[i]));
	}
	tabs->setCurrentIndex(0);

	auto* reboot = byText<QCheckBox>(window, "Only turn off while this PC's input is shown");
	reboot->click();
	check(window.isDirty() && save->isEnabled(), "a change can be saved");
	reboot->click();
	check(!window.isDirty(), "undone change needs no saving");
	reboot->click();
	save->click();
	check(waitFor([&] { return shows(window, "Saved, and"); }), "save");
	QJsonObject after = config(), expected = before;
	QJsonObject device = expected["Device1"].toObject();
	device["CheckHdmiInputWhenPoweringOff"] = true;
	expected["Device1"] = device;
	check(after == expected, "only the changed setting differs, unknown ones are kept");

	window.addTv("Second", "10.0.0.300", "00:11:22:33:44:66");
	save->click();
	check(shows(window, "IP address is not valid"), "invalid IP is refused");
	check(config() == expected, "nothing was written");
	for (auto* field : window.findChildren<QLineEdit*>())
		if (field->text() == "10.0.0.300")
		{
			field->setText("10.0.0.3");
			emit field->textEdited("10.0.0.3");
		}
	byText<QPushButton>(window, "Test connection")->click();
	check(shows(window, "not paired yet"), "test of an unpaired TV explains itself");
	save->click();
	check(waitFor([&] { return shows(window, "Accept the request"); }), "save a second TV");
	check(config()["Device2"].toObject()["IP"] == "10.0.0.3" && config()["Device1"].toObject()["SessionKey"] == key, "both TVs are stored, key is kept");

	QString log = "{\"client-key\":\"abc123\"} \"SessionKey\": \"def456\" Pairing key received: ghi789";
	log = MainWindow::redact(log);
	check(!log.contains("abc123") && !log.contains("def456") && !log.contains("ghi789"), "keys are hidden in the log");
	return failures ? 1 : 0;
}
