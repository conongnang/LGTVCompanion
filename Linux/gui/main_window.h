#pragma once
#include <QHash>
#include <QJsonObject>
#include <QMainWindow>
#include <QStringList>
#include <QVector>
#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTabWidget;
class QUdpSocket;

// Settings window. Reads config.json directly and saves it through "pkexec lgtv-companiond --write-config".
// Settings that it does not know are kept.
class MainWindow : public QMainWindow
{
public:
	MainWindow();

	struct Tv {
		QString id;				// key in the saved file, empty if new
		QJsonObject json;
		bool forget_key = false;	// pair again
	};
	void reload();
	void save();
	void addTv(const QString& name, const QString& ip, const QString& mac);
	void testConnection();
	bool isDirty() const;
	QString validate() const;		// error text, empty if all is well
	static QString redact(QString log);

	bool ask_ = true;				// false in tests: no dialogs

protected:
	void closeEvent(QCloseEvent*) override;

private:
	QWidget* createTvPage();
	QWidget* createSettingsPage();
	QWidget* createLogPage();
	QJsonObject compose(bool with_fresh_keys) const;
	void showTv();
	void updateList();
	void updateState();
	void refreshStatus();
	void checkSetup();
	void installService();
	void refreshLog();
	void scan();
	void removeTv();
	void control(const QStringList& command, const QString& description);
	void run(const QString& program, const QStringList& args, const QByteArray& input, const QStringList& env, int timeout_ms, std::function<void(int, QByteArray, QByteArray)> done);
	void message(const QString& text, bool error = false);
	bool confirm(const QString& text);
	void edit(const QString& key, const QJsonValue& value);
	void editGeneral(const QString& key, const QJsonValue& value);

	QString data_path_;
	QString bin_path_;
	QString setup_script_;
	QVector<Tv> tvs_;
	QJsonObject general_;
	QJsonObject saved_;			// what the file contains
	int current_ = -1;
	bool loading_ = false;
	bool saving_ = false;

	QTabWidget* tabs_;
	QWidget* setup_;
	QLabel* setup_text_;
	QPushButton* setup_button_;
	QLabel *status_, *message_, *pairing_;
	QListWidget* list_;
	QWidget *form_, *general_form_;
	QLineEdit *name_, *ip_, *mac_, *subnet_;
	QCheckBox *enabled_, *set_input_, *check_input_, *ssl_;
	QComboBox *input_, *wol_, *persistent_;
	QSpinBox* input_delay_;
	QPushButton *test_, *pair_, *remove_, *scan_, *save_, *revert_;
	QVector<QPushButton*> controls_;
	QSpinBox* timeout_;
	QComboBox *log_level_, *stream_mode_;
	QCheckBox *stream_, *mute_, *api_;
	QPlainTextEdit* log_;
};
