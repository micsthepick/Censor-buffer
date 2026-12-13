#include "ui-helpers.h"

#include <obs-frontend-api.h>

#include <QMainWindow>
#include <QMessageBox>
#include <QString>
#include <QTimer>

static QWidget *main_window()
{
	return static_cast<QWidget *>(obs_frontend_get_main_window());
}

extern "C" void cb_ui_warning(const char *title, const char *text)
{
	auto *box = new QMessageBox(QMessageBox::Warning, QString::fromUtf8(title), QString::fromUtf8(text),
				    QMessageBox::Ok, main_window());
	box->setAttribute(Qt::WA_DeleteOnClose);
	// open() is window-modal and returns straight away, so OBS keeps running.
	box->open();
}

extern "C" void *cb_ui_timer_start(int interval_ms, cb_ui_func func, void *data)
{
	auto *timer = new QTimer(main_window());
	QObject::connect(timer, &QTimer::timeout, [func, data]() { func(data); });
	timer->start(interval_ms);
	return timer;
}

extern "C" void cb_ui_timer_stop(void *timer)
{
	if (!timer)
		return;
	auto *t = static_cast<QTimer *>(timer);
	t->stop();
	t->deleteLater();
}

extern "C" void cb_ui_call_later(int delay_ms, cb_ui_func func, void *data)
{
	QTimer::singleShot(delay_ms, main_window(), [func, data]() { func(data); });
}
