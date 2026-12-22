#include "main_window.h"
#include <QApplication>
#include <QIcon>

int main(int argc, char* argv[])
{
	QApplication app(argc, argv);
	app.setApplicationName("LGTV Companion");
	app.setDesktopFileName("lgtv-companion");
	app.setWindowIcon(QIcon::fromTheme("lgtv-companion"));
	MainWindow window;
	window.show();
	return app.exec();
}
