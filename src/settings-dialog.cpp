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

#include "settings-dialog.h"
#include "censor-buffer.h"
#include "settings.h"
#include "video-buffer.h"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <util/bmem.h>

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>

static QString T(const char *lookup)
{
	return QString::fromUtf8(obs_module_text(lookup));
}

/* Colours are stored as 0xAABBGGRR, like OBS's colour properties. */
static QColor to_qcolor(uint32_t c)
{
	return QColor(c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF);
}

static uint32_t from_qcolor(const QColor &c)
{
	return 0xFF000000u | ((uint32_t)c.blue() << 16) | ((uint32_t)c.green() << 8) | (uint32_t)c.red();
}

/* A button showing a colour swatch that opens a colour picker. */
class ColourButton : public QPushButton {
public:
	explicit ColourButton(uint32_t colour, QWidget *parent = nullptr) : QPushButton(parent), colour_(colour)
	{
		connect(this, &QPushButton::clicked, this, [this]() {
			QColor picked = QColorDialog::getColor(to_qcolor(colour_), this);
			if (picked.isValid()) {
				colour_ = from_qcolor(picked);
				refresh();
			}
		});
		refresh();
	}

	uint32_t colour() const { return colour_; }

private:
	void refresh()
	{
		QColor c = to_qcolor(colour_);
		setText(c.name(QColor::HexRgb).toUpper());
		QColor text = c.lightness() > 128 ? Qt::black : Qt::white;
		setStyleSheet(QString("background-color: %1; color: %2;").arg(c.name(), text.name()));
	}

	uint32_t colour_;
};

/* A path box with a Browse button. */
class ImagePicker : public QWidget {
public:
	explicit ImagePicker(const char *path, QWidget *parent = nullptr) : QWidget(parent)
	{
		auto *layout = new QHBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		edit_ = new QLineEdit(QString::fromUtf8(path ? path : ""));
		auto *browse = new QPushButton(T("CensorBuffer.Settings.Browse"));
		layout->addWidget(edit_, 1);
		layout->addWidget(browse);
		connect(browse, &QPushButton::clicked, this, [this]() {
			QString file = QFileDialog::getOpenFileName(this, T("CensorBuffer.Settings.ChooseImage"),
								    edit_->text(),
								    T("CensorBuffer.Settings.ImageFilter"));
			if (!file.isEmpty())
				edit_->setText(file);
		});
	}

	QString path() const { return edit_->text().trimmed(); }

private:
	QLineEdit *edit_;
};

class SettingsDialog : public QDialog {
public:
	explicit SettingsDialog(QWidget *parent) : QDialog(parent)
	{
		setWindowTitle(T("CensorBuffer.Settings.Title"));
		setAttribute(Qt::WA_DeleteOnClose);

		struct cb_settings s;
		cb_settings_load(&s);

		auto *layout = new QVBoxLayout(this);

		/* Delay */
		auto *delay_group = new QGroupBox(T("CensorBuffer.Settings.Delay"));
		auto *delay_form = new QFormLayout(delay_group);
		delay_ = new QDoubleSpinBox;
		delay_->setRange(CB_DELAY_MIN_MS / 1000.0, CB_DELAY_MAX_MS / 1000.0);
		delay_->setDecimals(1);
		delay_->setSingleStep(0.5);
		delay_->setSuffix(T("CensorBuffer.Settings.SecondsSuffix"));
		delay_->setValue(s.delay_ms / 1000.0);
		delay_form->addRow(T("CensorBuffer.Settings.DelayLength"), delay_);
		memory_ = new QLabel;
		memory_->setWordWrap(true);
		delay_form->addRow(memory_);
		if (cb_is_armed()) {
			delay_->setEnabled(false);
			auto *locked = new QLabel(T("CensorBuffer.Settings.DelayLocked"));
			locked->setWordWrap(true);
			delay_form->addRow(locked);
		}
		connect(delay_, &QDoubleSpinBox::valueChanged, this, [this]() { update_memory(); });
		layout->addWidget(delay_group);

		/* While the buffer fills */
		auto *fill_group = new QGroupBox(T("CensorBuffer.Settings.Fill"));
		auto *fill_form = new QFormLayout(fill_group);
		fill_mode_ = new QComboBox;
		fill_mode_->addItem(T("CensorBuffer.Settings.Mode.Colour"), CB_FILL_COLOUR);
		fill_mode_->addItem(T("CensorBuffer.Settings.Mode.Image"), CB_FILL_IMAGE);
		fill_mode_->addItem(T("CensorBuffer.Settings.Mode.FirstFrame"), CB_FILL_FIRST_FRAME);
		fill_mode_->addItem(T("CensorBuffer.Settings.Mode.FirstFrameBlur"), CB_FILL_FIRST_FRAME_BLUR);
		fill_mode_->setCurrentIndex(fill_mode_->findData(s.fill_mode));
		fill_colour_ = new ColourButton(s.fill_colour);
		fill_image_ = new ImagePicker(s.fill_image);
		fill_note_ = new QLabel(T("CensorBuffer.Settings.FirstFrameNote"));
		fill_note_->setWordWrap(true);
		fill_form->addRow(T("CensorBuffer.Settings.Show"), fill_mode_);
		fill_form->addRow(T("CensorBuffer.Settings.Colour"), fill_colour_);
		fill_form->addRow(T("CensorBuffer.Settings.Image"), fill_image_);
		fill_form->addRow(fill_note_);
		fill_form_ = fill_form;
		connect(fill_mode_, &QComboBox::currentIndexChanged, this, [this]() { update_visibility(); });
		layout->addWidget(fill_group);

		/* Censoring */
		auto *censor_group = new QGroupBox(T("CensorBuffer.Settings.Censor"));
		auto *censor_form = new QFormLayout(censor_group);
		censor_mode_ = new QComboBox;
		censor_mode_->addItem(T("CensorBuffer.Settings.Mode.Colour"), CB_CENSOR_COLOUR);
		censor_mode_->addItem(T("CensorBuffer.Settings.Mode.Image"), CB_CENSOR_IMAGE);
		censor_mode_->addItem(T("CensorBuffer.Settings.Mode.Blur"), CB_CENSOR_BLUR);
		censor_mode_->setCurrentIndex(censor_mode_->findData(s.censor_mode));
		censor_colour_ = new ColourButton(s.censor_colour);
		censor_image_ = new ImagePicker(s.censor_image);
		blur_note_ = new QLabel(T("CensorBuffer.Settings.BlurNote"));
		blur_note_->setWordWrap(true);
		mute_ = new QCheckBox(T("CensorBuffer.Settings.MuteAudio"));
		mute_->setChecked(s.mute_audio);
		censor_form->addRow(T("CensorBuffer.Settings.Show"), censor_mode_);
		censor_form->addRow(T("CensorBuffer.Settings.Colour"), censor_colour_);
		censor_form->addRow(T("CensorBuffer.Settings.Image"), censor_image_);
		censor_form->addRow(blur_note_);
		censor_form->addRow(mute_);
		censor_form_ = censor_form;
		connect(censor_mode_, &QComboBox::currentIndexChanged, this, [this]() { update_visibility(); });
		layout->addWidget(censor_group);

		if (cb_is_armed()) {
			auto *live = new QLabel(T("CensorBuffer.Settings.AppliesNextTime"));
			live->setWordWrap(true);
			layout->addWidget(live);
		}

		auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
		connect(buttons, &QDialogButtonBox::accepted, this, [this]() {
			save();
			accept();
		});
		connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
		layout->addWidget(buttons);

		cb_settings_free(&s);
		free_gpu_bytes_ = cb_video_free_gpu_bytes();
		update_memory();
		update_visibility();
	}

private:
	uint64_t free_gpu_bytes_ = UINT64_MAX; /* measured when the window opens */

	void update_memory()
	{
		uint32_t ms = (uint32_t)(delay_->value() * 1000.0 + 0.5);
		double gb = (double)cb_video_buffer_bytes(ms) / 1e9;
		QString text = T("CensorBuffer.Settings.Memory").arg(QString::number(gb, 'f', 2));
		if (free_gpu_bytes_ != UINT64_MAX)
			text += " " + T("CensorBuffer.Settings.MemoryFree")
					      .arg(QString::number((double)free_gpu_bytes_ / 1e9, 'f', 2));
		memory_->setText(text);
	}

	void update_visibility()
	{
		int fill = fill_mode_->currentData().toInt();
		fill_form_->setRowVisible(fill_colour_, fill == CB_FILL_COLOUR || fill == CB_FILL_IMAGE);
		fill_form_->setRowVisible(fill_image_, fill == CB_FILL_IMAGE);
		fill_note_->setVisible(fill == CB_FILL_FIRST_FRAME || fill == CB_FILL_FIRST_FRAME_BLUR);

		int censor = censor_mode_->currentData().toInt();
		censor_form_->setRowVisible(censor_colour_, censor == CB_CENSOR_COLOUR || censor == CB_CENSOR_IMAGE);
		censor_form_->setRowVisible(censor_image_, censor == CB_CENSOR_IMAGE);
		blur_note_->setVisible(censor == CB_CENSOR_BLUR);
	}

	void save()
	{
		struct cb_settings s;
		cb_settings_load(&s);

		if (!cb_is_armed())
			s.delay_ms = (uint32_t)(delay_->value() * 1000.0 + 0.5);
		s.fill_mode = (enum cb_fill_mode)fill_mode_->currentData().toInt();
		s.fill_colour = fill_colour_->colour();
		bfree(s.fill_image);
		s.fill_image = bstrdup(fill_image_->path().toUtf8().constData());
		s.censor_mode = (enum cb_censor_mode)censor_mode_->currentData().toInt();
		s.censor_colour = censor_colour_->colour();
		bfree(s.censor_image);
		s.censor_image = bstrdup(censor_image_->path().toUtf8().constData());
		s.mute_audio = mute_->isChecked();

		cb_settings_save(&s);
		cb_settings_free(&s);
	}

	QDoubleSpinBox *delay_;
	QLabel *memory_;
	QFormLayout *fill_form_;
	QComboBox *fill_mode_;
	ColourButton *fill_colour_;
	ImagePicker *fill_image_;
	QLabel *fill_note_;
	QFormLayout *censor_form_;
	QComboBox *censor_mode_;
	ColourButton *censor_colour_;
	ImagePicker *censor_image_;
	QLabel *blur_note_;
	QCheckBox *mute_;
};

static QPointer<SettingsDialog> dialog;

static void open_settings(void *data)
{
	(void)data;
	if (dialog) {
		dialog->raise();
		dialog->activateWindow();
		return;
	}
	dialog = new SettingsDialog(static_cast<QWidget *>(obs_frontend_get_main_window()));
	dialog->show();
}

extern "C" void cb_settings_dialog_register(void)
{
	obs_frontend_add_tools_menu_item(obs_module_text("CensorBuffer.Settings.MenuItem"), open_settings, nullptr);
}
