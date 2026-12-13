/*
Censor Buffer
Copyright (C) 2026 micsthepick <micsthepick@gmail.com>

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

#include "controls.h"
#include "censor-buffer.h"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <plugin-support.h>

#include <QFrame>
#include <QHBoxLayout>
#include <QMainWindow>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

/*
 * OBS has no API for adding to its Controls dock, so this finds the dock's widgets by the object names in
 * OBS 33's OBSBasicControls.ui. If a future OBS renames them, the buttons are left out and a warning is logged.
 */

static QPointer<QWidget> row;

static QPushButton *make_button(const char *text_lookup, const char *tooltip_lookup, QPushButton *style_from)
{
	auto *button = new QPushButton(QString::fromUtf8(obs_module_text(text_lookup)));
	button->setToolTip(QString::fromUtf8(obs_module_text(tooltip_lookup)));
	if (style_from) {
		button->setSizePolicy(style_from->sizePolicy());
		button->setMinimumSize(style_from->minimumSize());
	}
	button->setEnabled(false);
	return button;
}

static void update_buttons(QPushButton *censor, QPushButton *stop)
{
	bool armed = cb_is_armed();
	int64_t remaining = cb_stop_remaining_ms();

	censor->setEnabled(armed);

	if (remaining >= 0) {
		qint64 seconds = (remaining + 999) / 1000;
		stop->setText(QString::fromUtf8(obs_module_text("CensorBuffer.Button.Stopping"))
				      .arg(QString::number(seconds)));
		stop->setEnabled(false);
	} else {
		stop->setText(QString::fromUtf8(obs_module_text("CensorBuffer.Button.StopAfterDelay")));
		stop->setEnabled(armed);
	}
}

extern "C" void cb_controls_add(void)
{
	if (row)
		return;

	auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	auto *frame = main ? main->findChild<QFrame *>("controlsFrame") : nullptr;
	auto *layout = frame ? qobject_cast<QVBoxLayout *>(frame->layout()) : nullptr;
	if (!layout) {
		obs_log(LOG_WARNING, "Couldn't find OBS's Controls dock; buttons not added (use the hotkeys)");
		return;
	}

	auto *record = frame->findChild<QPushButton *>("recordButton");
	auto *censor = make_button("CensorBuffer.Button.Censor", "CensorBuffer.Button.Censor.Tooltip", record);
	auto *stop =
		make_button("CensorBuffer.Button.StopAfterDelay", "CensorBuffer.Button.StopAfterDelay.Tooltip", record);

	QObject::connect(censor, &QPushButton::clicked, []() { cb_censor_press(); });
	QObject::connect(stop, &QPushButton::clicked, []() { cb_request_stop_after_delay(); });

	row = new QWidget(frame);
	row->setObjectName("censorBufferControls");
	auto *row_layout = new QHBoxLayout(row);
	row_layout->setContentsMargins(0, 0, 0, 0);
	row_layout->setSpacing(layout->spacing());
	row_layout->addWidget(censor);
	row_layout->addWidget(stop);

	/* Place it above Studio Mode, after the output buttons; otherwise at the end. */
	int index = layout->count();
	if (auto *mode_switch = frame->findChild<QPushButton *>("modeSwitch")) {
		int i = layout->indexOf(mode_switch);
		if (i >= 0)
			index = i;
	}
	layout->insertWidget(index, row);

	/* Polling keeps this simple: armed state and the countdown change on other threads and timers. */
	auto *timer = new QTimer(row);
	QObject::connect(timer, &QTimer::timeout, row, [censor, stop]() { update_buttons(censor, stop); });
	timer->start(200);
	update_buttons(censor, stop);
}

extern "C" void cb_controls_remove(void)
{
	delete row.data();
}
