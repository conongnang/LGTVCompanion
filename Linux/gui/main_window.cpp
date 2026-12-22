#include "main_window.h"
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QCoreApplication>
#include <QFile>
#include <QFormLayout>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHostAddress>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkDatagram>
#include <QNetworkInterface>
#include <QNetworkReply>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSpinBox>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QUdpSocket>
#include <memory>

static const QString NODE = "LGTV Companion";
static const QString INSTALLED_DAEMON = "/usr/local/bin/lgtv-companiond";

static QJsonObject readConfig(const QString& path, bool* ok = nullptr)
{
	QFile file(path);
	QJsonDocument document;
	if (file.open(QIODevice::ReadOnly))
	{
		QByteArray data = file.readAll();
		if (data.startsWith("\xEF\xBB\xBF"))
			data.remove(0, 3);
		document = QJsonDocument::fromJson(data);
	}
	if (ok)
		*ok = document.isObject();
	return document.object();
}
static QStringList macs(const QString& text)
{
	return text.split(QRegularExpression("[,;\\s]+"), Qt::SkipEmptyParts);
}

MainWindow::MainWindow()
{
	data_path_ = qEnvironmentVariable("LGTV_COMPANION_DATA", "/var/lib/lgtv-companion") + "/";
	bin_path_ = qEnvironmentVariable("LGTV_COMPANION_BIN", QCoreApplication::applicationDirPath()) + "/";
	setup_script_ = qEnvironmentVariable("LGTV_COMPANION_SETUP"); // set by the AppImage
	setWindowTitle("LGTV Companion");
	resize(760, 640);

	auto* central = new QWidget;
	auto* layout = new QVBoxLayout(central);
	status_ = new QLabel;
	layout->addWidget(status_);
	setup_ = new QWidget;
	auto* setup_layout = new QHBoxLayout(setup_);
	setup_layout->setContentsMargins(0, 0, 0, 0);
	setup_text_ = new QLabel;
	setup_text_->setWordWrap(true);
	setup_button_ = new QPushButton(QIcon::fromTheme("run-install"), "Install");
	setup_layout->addWidget(setup_text_, 1);
	setup_layout->addWidget(setup_button_);
	layout->addWidget(setup_);
	connect(setup_button_, &QPushButton::clicked, this, [this] { installService(); });
	auto* tabs = tabs_ = new QTabWidget;
	tabs->addTab(createTvPage(), "TVs");
	tabs->addTab(createSettingsPage(), "Settings");
	tabs->addTab(createLogPage(), "Log");
	connect(tabs, &QTabWidget::currentChanged, this, [this](int index) { if (index == 2) refreshLog(); });
	layout->addWidget(tabs, 1);

	auto* bottom = new QHBoxLayout;
	message_ = new QLabel;
	message_->setWordWrap(true);
	message_->setTextFormat(Qt::PlainText);
	revert_ = new QPushButton(QIcon::fromTheme("edit-undo"), "Discard changes");
	save_ = new QPushButton(QIcon::fromTheme("document-save"), "Save");
	bottom->addWidget(message_, 1);
	bottom->addWidget(revert_);
	bottom->addWidget(save_);
	layout->addLayout(bottom);
	setCentralWidget(central);
	connect(revert_, &QPushButton::clicked, this, [this] { reload(); message(""); });
	connect(save_, &QPushButton::clicked, this, [this] { save(); });

	reload();
	checkSetup();
	refreshStatus();
	auto* timer = new QTimer(this);
	connect(timer, &QTimer::timeout, this, [this] {
		refreshStatus();
		// the service stores the key when the pairing request was accepted
		if (!isDirty() && !saving_ && readConfig(data_path_ + "config.json") != saved_)
			reload();
		});
	timer->start(3000);
}
QWidget* MainWindow::createTvPage()
{
	auto* page = new QWidget;
	auto* layout = new QHBoxLayout(page);
	auto* left = new QVBoxLayout;
	list_ = new QListWidget;
	list_->setMaximumWidth(190);
	scan_ = new QPushButton(QIcon::fromTheme("search"), "Find TVs");
	auto* add = new QPushButton(QIcon::fromTheme("list-add"), "Add by hand");
	remove_ = new QPushButton(QIcon::fromTheme("list-remove"), "Remove");
	left->addWidget(list_, 1);
	for (auto* button : { scan_, add, remove_ })
		left->addWidget(button);
	layout->addLayout(left);

	form_ = new QWidget;
	auto* right = new QVBoxLayout(form_);
	right->setContentsMargins(0, 0, 0, 0);
	auto* form = new QFormLayout;
	name_ = new QLineEdit;
	ip_ = new QLineEdit;
	mac_ = new QLineEdit;
	mac_->setToolTip("Needed to turn the TV on. Separate several addresses with a comma, e.g. for cable and Wi-Fi");
	pairing_ = new QLabel;
	pair_ = new QPushButton("Pair again");
	auto* pairing = new QHBoxLayout;
	pairing->addWidget(pairing_, 1);
	pairing->addWidget(pair_);
	enabled_ = new QCheckBox("Turn on and off together with this PC");
	set_input_ = new QCheckBox("Switch to this PC's input when turning on, after");
	input_delay_ = new QSpinBox;
	input_delay_->setRange(0, 30);
	input_delay_->setSuffix(" s");
	auto* set_input = new QHBoxLayout;
	set_input->addWidget(set_input_);
	set_input->addWidget(input_delay_);
	set_input->addStretch();
	check_input_ = new QCheckBox("Only turn off while this PC's input is shown");
	input_ = new QComboBox;
	for (int i = 1; i <= 4; i++)
		input_->addItem(QString("HDMI %1").arg(i), i);
	form->addRow("Name", name_);
	form->addRow("IP address", ip_);
	form->addRow("MAC address", mac_);
	form->addRow("Pairing", pairing);
	form->addRow("PC is connected to", input_);
	form->addRow("", enabled_);
	form->addRow("", set_input);
	form->addRow("", check_input_);
	right->addLayout(form);

	auto* advanced = new QGroupBox("Connection");
	auto* advanced_form = new QFormLayout(advanced);
	wol_ = new QComboBox;
	wol_->addItem("Automatic", 4);
	wol_->addItem("Broadcast to the network", 1);
	wol_->addItem("Directly to the IP address", 2);
	wol_->addItem("Broadcast to the subnet", 3);
	subnet_ = new QLineEdit;
	persistent_ = new QComboBox;
	persistent_->addItem("Only when needed", 0);
	persistent_->addItem("Stay connected", 1);
	persistent_->addItem("Stay connected and keep alive", 2);
	ssl_ = new QCheckBox("Encrypted connection (needed by newer TVs)");
	advanced_form->addRow("Wake-on-LAN", wol_);
	advanced_form->addRow("Subnet mask", subnet_);
	advanced_form->addRow("Connection", persistent_);
	advanced_form->addRow("", ssl_);
	right->addWidget(advanced);

	auto* actions = new QHBoxLayout;
	test_ = new QPushButton(QIcon::fromTheme("network-connect"), "Test connection");
	actions->addWidget(test_);
	actions->addStretch();
	auto control_button = [&](const char* text, const char* command, const char* description, const char* question) {
		auto* button = new QPushButton(text);
		actions->addWidget(button);
		controls_.append(button);
		connect(button, &QPushButton::clicked, this, [=, this] {
			if (!*question || confirm(question))
				control({ command }, description);
			});
	};
	control_button("Turn on", "-poweron", "Turned on", "");
	control_button("Turn off", "-poweroff", "Turned off", "Turn off the TV? If it is your only screen, use its remote to turn it on again.");
	control_button("Blank", "-screenoff", "Blanked", "Blank the screen? The TV stays on with a black picture. Press a button on its remote to see the picture again.");
	control_button("Unblank", "-screenon", "Unblanked", "");
	right->addLayout(actions);
	right->addStretch();
	layout->addWidget(form_, 1);

	connect(list_, &QListWidget::currentRowChanged, this, [this](int row) {
		if (!loading_)
		{
			current_ = row;
			showTv();
		}
		});
	connect(scan_, &QPushButton::clicked, this, [this] { scan(); });
	connect(add, &QPushButton::clicked, this, [this] { addTv("LG TV", "", ""); ip_->setFocus(); });
	connect(remove_, &QPushButton::clicked, this, [this] { removeTv(); });
	connect(test_, &QPushButton::clicked, this, [this] { testConnection(); });
	connect(pair_, &QPushButton::clicked, this, [this] {
		tvs_[current_].forget_key = true;
		edit("SessionKey", "");
		showTv();
		});
	connect(name_, &QLineEdit::textEdited, this, [this](const QString& text) { edit("Name", text.trimmed()); updateList(); });
	connect(ip_, &QLineEdit::textEdited, this, [this](const QString& text) { edit("IP", text.trimmed()); });
	connect(mac_, &QLineEdit::textEdited, this, [this](const QString& text) { edit("MAC", QJsonArray::fromStringList(macs(text))); });
	connect(subnet_, &QLineEdit::textEdited, this, [this](const QString& text) { edit("Subnet", text.trimmed()); });
	auto check = [this](QCheckBox* box, const char* key) {
		connect(box, &QCheckBox::toggled, this, [this, key](bool on) { edit(key, on); });
	};
	check(enabled_, "Enabled");
	check(set_input_, "SetHdmiInput");
	check(check_input_, "CheckHdmiInputWhenPoweringOff");
	check(ssl_, "NewSockConnect");
	auto combo = [this](QComboBox* box, const char* key) {
		connect(box, &QComboBox::currentIndexChanged, this, [this, box, key] { edit(key, box->currentData().toInt()); });
	};
	combo(input_, "SourceHdmiInput");
	combo(wol_, "WOL");
	combo(persistent_, "PersistentConnectionLevel");
	connect(input_delay_, &QSpinBox::valueChanged, this, [this](int value) { edit("SetHdmiInputDelay", value); });
	return page;
}
QWidget* MainWindow::createSettingsPage()
{
	auto* page = new QWidget;
	general_form_ = page;
	auto* layout = new QVBoxLayout(page);

	auto* power = new QGroupBox("Power");
	auto* power_form = new QFormLayout(power);
	timeout_ = new QSpinBox;
	timeout_->setRange(5, 100);
	timeout_->setSuffix(" s");
	mute_ = new QCheckBox("Mute the TV while its screen is blanked");
	power_form->addRow("Keep trying to turn on a TV for", timeout_);
	power_form->addRow("", mute_);
	layout->addWidget(power);

	auto* streaming = new QGroupBox("Game streaming (Sunshine, Apollo)");
	auto* streaming_form = new QFormLayout(streaming);
	stream_ = new QCheckBox("Turn the TV off while somebody streams from this PC");
	stream_mode_ = new QComboBox;
	stream_mode_->addItem("Turn off", true);
	stream_mode_->addItem("Blank the screen", false);
	auto* hint = new QLabel("In Sunshine, add these as the \"do\" and \"undo\" command:\n"
		"lgtvcli -streaming_connect\nlgtvcli -streaming_disconnect");
	hint->setTextInteractionFlags(Qt::TextSelectableByMouse);
	streaming_form->addRow("", stream_);
	streaming_form->addRow("While streaming", stream_mode_);
	streaming_form->addRow("", hint);
	layout->addWidget(streaming);

	auto* other = new QGroupBox("Other");
	auto* other_form = new QFormLayout(other);
	log_level_ = new QComboBox;
	log_level_->addItem("Off", 0);
	log_level_->addItem("Normal", 1);
	log_level_->addItem("Warnings and errors", 2);
	log_level_->addItem("Errors", 3);
	log_level_->addItem("Everything (for troubleshooting)", 4);
	api_ = new QCheckBox("Send events to scripts (external API)");
	other_form->addRow("Log", log_level_);
	other_form->addRow("", api_);
	layout->addWidget(other);
	layout->addStretch();

	connect(timeout_, &QSpinBox::valueChanged, this, [this](int value) { editGeneral("PowerOnTimeOut", value); });
	connect(mute_, &QCheckBox::toggled, this, [this](bool on) { editGeneral("MuteSpeakers", on); });
	connect(stream_, &QCheckBox::toggled, this, [this](bool on) { editGeneral("RemoteStream", on); stream_mode_->setEnabled(on); });
	connect(stream_mode_, &QComboBox::currentIndexChanged, this, [this] { editGeneral("RemoteStreamPowerOff", stream_mode_->currentData().toBool()); });
	connect(log_level_, &QComboBox::currentIndexChanged, this, [this] { editGeneral("LogLevel", log_level_->currentData().toInt()); });
	connect(api_, &QCheckBox::toggled, this, [this](bool on) { editGeneral("ExternalAPI", on); });
	return page;
}
QWidget* MainWindow::createLogPage()
{
	auto* page = new QWidget;
	auto* layout = new QVBoxLayout(page);
	log_ = new QPlainTextEdit;
	log_->setReadOnly(true);
	log_->setLineWrapMode(QPlainTextEdit::NoWrap);
	log_->setFont(QFont("monospace"));
	layout->addWidget(log_, 1);
	auto* buttons = new QHBoxLayout;
	buttons->addWidget(new QLabel("Pairing keys are hidden here."), 1);
	auto* refresh = new QPushButton(QIcon::fromTheme("view-refresh"), "Refresh");
	auto* copy = new QPushButton(QIcon::fromTheme("edit-copy"), "Copy");
	buttons->addWidget(refresh);
	buttons->addWidget(copy);
	layout->addLayout(buttons);
	connect(refresh, &QPushButton::clicked, this, [this] { refreshLog(); });
	connect(copy, &QPushButton::clicked, this, [this] { QGuiApplication::clipboard()->setText(log_->toPlainText()); });
	return page;
}
void MainWindow::reload()
{
	bool ok = false;
	const QString file = data_path_ + "config.json";
	saved_ = readConfig(file, &ok);
	if (!ok && QFile::exists(file))
		message("Could not read the configuration. Only the user who installed LGTV Companion can use this window.", true);
	else if (!ok && !QFile::exists(data_path_))
		message(setup_script_.isEmpty() ? "LGTV Companion is not installed, or was installed by another user." : "", true);
	const bool usable = ok || (!QFile::exists(file) && QFile::exists(data_path_));
	tabs_->setEnabled(usable);

	const QString selected = current_ >= 0 && current_ < tvs_.size() ? tvs_[current_].id : "";
	tvs_.clear();
	current_ = -1;
	for (auto it = saved_.begin(); it != saved_.end(); ++it)
		if (it.key() != NODE && it.value().isObject())
		{
			if (it.key() == selected)
				current_ = (int)tvs_.size();
			tvs_.append({ it.key(), it.value().toObject(), false });
		}
	if (current_ < 0 && !tvs_.isEmpty())
		current_ = 0;
	general_ = saved_.value(NODE).toObject();

	loading_ = true;
	auto select = [](QComboBox* box, const QVariant& value) { box->setCurrentIndex(qMax(0, box->findData(value))); };
	timeout_->setValue(general_.value("PowerOnTimeOut").toInt(40));
	mute_->setChecked(general_.value("MuteSpeakers").toBool());
	stream_->setChecked(general_.value("RemoteStream").toBool());
	stream_mode_->setEnabled(stream_->isChecked());
	select(stream_mode_, general_.value("RemoteStreamPowerOff").toBool(true));
	select(log_level_, general_.value("LogLevel").toInt(0));
	api_->setChecked(general_.value("ExternalAPI").toBool());
	loading_ = false;
	updateList();
	showTv();
}
void MainWindow::updateList()
{
	const bool was_loading = loading_;
	loading_ = true;
	list_->clear();
	for (auto& tv : tvs_)
		list_->addItem(tv.json.value("Name").toString());
	list_->setCurrentRow(current_);
	loading_ = was_loading;
}
void MainWindow::showTv()
{
	loading_ = true;
	const QJsonObject tv = current_ >= 0 ? tvs_[current_].json : QJsonObject();
	form_->setEnabled(current_ >= 0);
	remove_->setEnabled(current_ >= 0);
	QStringList addresses;
	for (const auto& mac : tv["MAC"].toArray())
		addresses << mac.toString();
	auto select = [](QComboBox* box, int value) { box->setCurrentIndex(qMax(0, box->findData(value))); };
	name_->setText(tv["Name"].toString());
	ip_->setText(tv["IP"].toString());
	mac_->setText(addresses.join(", "));
	subnet_->setText(tv["Subnet"].toString("255.255.255.0"));
	enabled_->setChecked(tv["Enabled"].toBool(true));
	set_input_->setChecked(tv["SetHdmiInput"].toBool());
	check_input_->setChecked(tv["CheckHdmiInputWhenPoweringOff"].toBool());
	input_delay_->setValue(tv["SetHdmiInputDelay"].toInt(1));
	ssl_->setChecked(tv["NewSockConnect"].toBool(true));
	select(input_, tv["SourceHdmiInput"].toInt(1));
	select(wol_, tv["WOL"].toInt(4));
	select(persistent_, tv["PersistentConnectionLevel"].toInt(0));
	const bool paired = !tv["SessionKey"].toString().isEmpty();
	const bool stored = current_ >= 0 && !tvs_[current_].id.isEmpty() && !tvs_[current_].forget_key;
	pairing_->setText(current_ < 0 ? "" : paired ? "Paired" : stored ? "Waiting: accept the request on the TV" : "Save, then accept the request on the TV");
	pair_->setEnabled(paired);
	loading_ = false;
	updateState();
}
void MainWindow::edit(const QString& key, const QJsonValue& value)
{
	if (loading_ || current_ < 0)
		return;
	tvs_[current_].json[key] = value;
	updateState();
}
void MainWindow::editGeneral(const QString& key, const QJsonValue& value)
{
	if (loading_)
		return;
	general_[key] = value;
	updateState();
}
QJsonObject MainWindow::compose(bool with_fresh_keys) const
{
	QJsonObject result;
	const QJsonObject fresh = with_fresh_keys ? readConfig(data_path_ + "config.json") : QJsonObject();
	int number = 1;
	for (auto& tv : tvs_)
	{
		QJsonObject json = tv.json;
		// the service may have paired since the file was loaded
		const QString key = fresh[tv.id].toObject()["SessionKey"].toString();
		if (!tv.forget_key && !tv.id.isEmpty() && !key.isEmpty())
			json["SessionKey"] = key;
		result[QString("Device%1").arg(number++)] = json;
	}
	QJsonObject general = general_;
	if (!general.contains("Version"))
		general["Version"] = 3;
	result[NODE] = general;
	return result;
}
bool MainWindow::isDirty() const
{
	if (saved_.isEmpty())
		return !tvs_.isEmpty() || !general_.isEmpty();
	return compose(false) != saved_;
}
QString MainWindow::validate() const
{
	static const QRegularExpression mac_format("^([0-9A-Fa-f]{2}[:. -]?){5}[0-9A-Fa-f]{2}$");
	for (auto& tv : tvs_)
	{
		const QString name = tv.json.value("Name").toString();
		if (name.isEmpty() || name.contains('"'))
			return "Every TV needs a name, without quotation marks.";
		const QStringList parts = tv.json.value("IP").toString().split('.');
		if (parts.size() != 4 || QHostAddress(tv.json.value("IP").toString()).protocol() != QAbstractSocket::IPv4Protocol)
			return name + ": the IP address is not valid.";
		if (QHostAddress(tv.json.value("Subnet").toString("255.255.255.0")).protocol() != QAbstractSocket::IPv4Protocol)
			return name + ": the subnet mask is not valid.";
		const QJsonArray addresses = tv.json.value("MAC").toArray();
		if (addresses.isEmpty())
			return name + ": the MAC address is missing. It is needed to turn the TV on.";
		for (const auto& mac : addresses)
			if (!mac_format.match(mac.toString()).hasMatch())
				return name + ": the MAC address is not valid.";
	}
	return "";
}
void MainWindow::updateState()
{
	const bool dirty = isDirty() && !saving_;
	save_->setEnabled(dirty);
	revert_->setEnabled(dirty);
}
void MainWindow::message(const QString& text, bool error)
{
	message_->setStyleSheet(error ? "color: #da4453" : "");
	message_->setText(text);
}
bool MainWindow::confirm(const QString& text)
{
	return !ask_ || QMessageBox::question(this, "LGTV Companion", text) == QMessageBox::Yes;
}
void MainWindow::addTv(const QString& name, const QString& ip, const QString& mac)
{
	QJsonObject json{ { "Name", name }, { "IP", ip }, { "MAC", QJsonArray::fromStringList(macs(mac)) }, { "SessionKey", "" },
		{ "Subnet", "255.255.255.0" }, { "Enabled", true }, { "WOL", 4 }, { "SourceHdmiInput", 1 }, { "SetHdmiInput", false },
		{ "SetHdmiInputDelay", 1 }, { "CheckHdmiInputWhenPoweringOff", false }, { "NewSockConnect", true }, { "PersistentConnectionLevel", 1 } };
	for (auto& interface : QNetworkInterface::allInterfaces())
		for (auto& entry : interface.addressEntries())
			if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol && !entry.ip().isLoopback() && QHostAddress(ip).isInSubnet(entry.ip(), entry.prefixLength()))
				json["Subnet"] = entry.netmask().toString();
	tvs_.append({ "", json, false });
	current_ = (int)tvs_.size() - 1;
	updateList();
	showTv();
}
void MainWindow::removeTv()
{
	if (current_ < 0 || !confirm("Remove " + tvs_[current_].json.value("Name").toString() + "?"))
		return;
	tvs_.removeAt(current_);
	current_ = qMin(current_, (int)tvs_.size() - 1);
	updateList();
	showTv();
}
void MainWindow::run(const QString& program, const QStringList& args, const QByteArray& input, const QStringList& env, int timeout_ms,
	std::function<void(int, QByteArray, QByteArray)> done)
{
	auto* process = new QProcess(this);
	process->setEnvironment(QProcess::systemEnvironment() + env);
	connect(process, &QProcess::finished, this, [=](int code, QProcess::ExitStatus status) {
		process->deleteLater();
		done(status == QProcess::NormalExit ? code : -1, process->readAllStandardOutput(), process->readAllStandardError());
		});
	connect(process, &QProcess::errorOccurred, this, [=](QProcess::ProcessError error) {
		if (error != QProcess::FailedToStart)
			return;
		process->deleteLater();
		done(-1, "", ("Could not start " + program).toUtf8());
		});
	if (timeout_ms)
		QTimer::singleShot(timeout_ms, process, [process] { process->kill(); });
	process->start(program, args);
	process->write(input);
	process->closeWriteChannel();
}
void MainWindow::save()
{
	const QString error = validate();
	if (!error.isEmpty())
		return message(error, true);
	saving_ = true;
	updateState();
	form_->setEnabled(false);
	general_form_->setEnabled(false);
	message("Saving...");
	const bool test = qEnvironmentVariableIsSet("LGTV_COMPANION_DATA");
	const QString daemon = test ? bin_path_ + "lgtv-companiond" : INSTALLED_DAEMON; // root cannot run it from a mounted AppImage
	run(test ? daemon : "pkexec", test ? QStringList{ "--write-config" } : QStringList{ daemon, "--write-config" },
		QJsonDocument(compose(true)).toJson(), {}, 0, [this](int code, QByteArray, QByteArray err) {
			saving_ = false;
			general_form_->setEnabled(true);
			if (code == 0)
			{
				reload();
				bool waiting = false;
				for (auto& tv : tvs_)
					waiting |= tv.json.value("SessionKey").toString().isEmpty();
				message(waiting ? "Saved. Accept the request on the TV with its remote." : "Saved, and the service was restarted.");
			}
			else
			{
				showTv();
				message(code == 126 || code == 127 ? "Not saved, permission was not given." : "Not saved. " + QString::fromUtf8(err).trimmed(), true);
			}
			QTimer::singleShot(1000, this, [this] { refreshStatus(); }); // the service needs a moment to start
		});
}
void MainWindow::control(const QStringList& command, const QString& description)
{
	const QString error = validate();
	if (!error.isEmpty())
		return message(error, true);
	const QString name = tvs_[current_].json.value("Name").toString();
	if (tvs_[current_].json.value("SessionKey").toString().isEmpty())
		return message(name + " is not paired yet. Save, and accept the request on the TV.", true);

	// use what the window shows, also when it is not saved yet
	auto folder = std::make_shared<QTemporaryDir>(); // only accessible to this user
	QFile file(folder->filePath("config.json"));
	if (!file.open(QIODevice::WriteOnly))
		return message("Could not write a temporary file.", true);
	file.write(QJsonDocument(compose(true)).toJson());
	file.close();
	QStringList args = command;
	const QString id = QString("Device%1").arg(current_ + 1);
	args << id;
	for (auto* button : controls_ + QVector<QPushButton*>{ test_ })
		button->setEnabled(false);
	message("Contacting " + name + "...");
	run(bin_path_ + "lgtvcli", args, "", { "LGTV_COMPANION_DATA=" + folder->path() }, 110000, [=, this](int, QByteArray out, QByteArray) {
		(void)folder; // keeps the file until now
		for (auto* button : controls_ + QVector<QPushButton*>{ test_ })
			button->setEnabled(true);
		const QJsonObject reply = QJsonDocument::fromJson(out).object()[id].toObject();
		const QString state = reply["payload"].toObject()["state"].toString();
		if (reply.contains("payload"))
			message(name + ": " + (description.isEmpty() ? "connection works (" + (state == "Active" ? QString("on") : state.toLower()) + ")." : description + "."));
		else if (reply["error"].toString().contains("pairing key"))
			message(name + " answers, but does not accept the pairing. Use \"Pair again\".", true);
		else
			message(name + " does not answer. Is it on, and is the IP address right?", true);
		});
}
void MainWindow::testConnection()
{
	control({ "-request", "com.webos.service.tvpower/power/getPowerState" }, "");
}
void MainWindow::checkSetup()
{
	// in an AppImage, compare the service with the one that is included
	auto content = [](const QString& path) {
		QFile file(path);
		return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
	};
	const QByteArray installed = content(INSTALLED_DAEMON);
	setup_->setVisible(!setup_script_.isEmpty() && installed != content(bin_path_ + "lgtv-companiond"));
	setup_text_->setText(installed.isEmpty()
		? "The background service is not installed yet. It turns the TV on and off, and is needed to save settings."
		: "The installed background service is a different version than this one.");
	setup_button_->setText(installed.isEmpty() ? "Install service" : "Update service");
}
void MainWindow::installService()
{
	if (isDirty() && !confirm("Changes that are not saved will be discarded. Continue?"))
		return;
	setup_button_->setEnabled(false);
	message("Installing...");
	run("/bin/sh", { setup_script_ }, "", {}, 0, [this](int code, QByteArray, QByteArray err) {
		setup_button_->setEnabled(true);
		reload();
		checkSetup();
		if (code == 0)
			message(tvs_.isEmpty() ? "Installed. Now add your TV." : "Installed. You can also open it from the application menu now.");
		else
			message(code == 126 || code == 127 ? "Not installed, permission was not given." : "Not installed. " + QString::fromUtf8(err).trimmed().right(300), true);
		QTimer::singleShot(1000, this, [this] { refreshStatus(); });
		});
}
void MainWindow::refreshStatus()
{
	run(bin_path_ + "lgtvcli", { "-status" }, "", {}, 5000, [this](int, QByteArray out, QByteArray) {
		const QJsonObject reply = QJsonDocument::fromJson(out).object();
		status_->setText(reply.contains("displays")
			? QString("<b>Service is running.</b> Displays of this PC: %1").arg(reply["displays"].toString().toHtmlEscaped())
			: tvs_.isEmpty() ? QString("<b>Add your TV to get started.</b>") : QString("<b>Service is not running.</b>"));
		});
}
QString MainWindow::redact(QString log)
{
	static const QRegularExpression key("(\"(?:client-key|SessionKey)\"\\s*:\\s*\")[^\"]*|(Pairing key received: )\\S+");
	return log.replace(key, "\\1\\2(hidden)");
}
void MainWindow::refreshLog()
{
	QFile file(data_path_ + "log.txt");
	QString text = "The log is empty.";
	if (file.open(QIODevice::ReadOnly))
	{
		file.seek(qMax<qint64>(0, file.size() - 200000));
		QByteArray data = file.readAll();
		if (file.size() > 200000)
			data = data.mid(data.indexOf('\n') + 1);
		text = redact(QString::fromUtf8(data));
	}
	log_->setPlainText(text);
	log_->verticalScrollBar()->setValue(log_->verticalScrollBar()->maximum());
}
void MainWindow::scan()
{
	scan_->setEnabled(false);
	message("Searching... The TV must be on.");
	auto* parent = new QObject(this);
	auto found = std::make_shared<QHash<QString, QString>>(); // IP -> address of the description
	const QByteArray request = "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\n"
		"ST: urn:lge-com:service:webos-second-screen:1\r\n\r\n";
	for (auto& interface : QNetworkInterface::allInterfaces())
		for (auto& entry : interface.addressEntries())
		{
			if (entry.ip().protocol() != QAbstractSocket::IPv4Protocol || entry.ip().isLoopback())
				continue;
			auto* socket = new QUdpSocket(parent);
			if (!socket->bind(entry.ip(), 0))
				continue;
			socket->setMulticastInterface(interface);
			connect(socket, &QUdpSocket::readyRead, parent, [=] {
				while (socket->hasPendingDatagrams())
				{
					const QNetworkDatagram datagram = socket->receiveDatagram();
					static const QRegularExpression location("^location:\\s*(\\S+)", QRegularExpression::CaseInsensitiveOption | QRegularExpression::MultilineOption);
					(*found)[QHostAddress(datagram.senderAddress().toIPv4Address()).toString()] = location.match(QString::fromUtf8(datagram.data())).captured(1);
				}
				});
			socket->writeDatagram(request, QHostAddress("239.255.255.250"), 1900);
		}
	QTimer::singleShot(3500, this, [=, this] {
		parent->deleteLater();
		scan_->setEnabled(true);
		QStringList choices;
		QHash<QString, QString> mac_of;
		QFile arp("/proc/net/arp");
		if (arp.open(QIODevice::ReadOnly))
			for (auto& line : QString::fromUtf8(arp.readAll()).split('\n'))
			{
				const QStringList columns = line.simplified().split(' ');
				if (columns.size() >= 4 && columns[3] != "00:00:00:00:00:00")
					mac_of[columns[0]] = columns[3].toUpper();
			}
		for (auto it = found->begin(); it != found->end(); ++it)
		{
			bool known = false;
			for (auto& tv : tvs_)
				known |= tv.json.value("IP").toString() == it.key();
			if (!known)
				choices << it.key();
		}
		if (choices.isEmpty())
			return message(found->isEmpty() ? "No TV found. Is it on, and in the same network?" : "No other TVs found.", found->isEmpty());
		QString ip = choices.first();
		if (choices.size() > 1)
		{
			bool ok = false;
			ip = QInputDialog::getItem(this, "LGTV Companion", "Which TV do you want to add?", choices, 0, false, &ok);
			if (!ok)
				return message("");
		}
		// ask the TV itself for its name, and never another host
		auto* network = new QNetworkAccessManager(this);
		QUrl url((*found)[ip]);
		if (url.scheme() != "http" || url.host() != ip)
			url = QUrl("http://" + ip + ":1");
		QNetworkRequest name_request(url);
		name_request.setTransferTimeout(3000);
		name_request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
		auto* reply = network->get(name_request);
		connect(reply, &QNetworkReply::finished, this, [=, this] {
			static const QRegularExpression friendly("<friendlyName>([^<\"]{1,60})</friendlyName>");
			QString name = friendly.match(QString::fromUtf8(reply->read(100000))).captured(1).trimmed();
			network->deleteLater();
			addTv(name.isEmpty() ? "LG TV" : name, ip, mac_of[ip]);
			message("Found " + tvs_.last().json.value("Name").toString() + ". Check the HDMI input, then save.");
			});
		});
}
void MainWindow::closeEvent(QCloseEvent* event)
{
	if (saving_ || (isDirty() && !confirm("Discard the changes that are not saved?")))
		event->ignore();
}
