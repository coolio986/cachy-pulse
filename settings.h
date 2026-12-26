#pragma once
// The program's own options and its plugins, opened from the bottom left. The pages beside it show the PC instead.
#include "plugins.h"

class Settings : public QDialog {
	QTabWidget* tabs = new QTabWidget;
	QSettings settings;
	QTimer timer;

public:
	QCheckBox *notify = new QCheckBox("Show a desktop notification when an alert rule fires"),
	          *tray = new QCheckBox("Show the CPU temperature in the system tray"),
	          *background = new QCheckBox("Keep running in the tray when the window is closed");
	Plugins* plugins;
	std::function<void()> changed;

	Settings(QWidget* parent, const std::vector<const PulsePlugin*>& list) : QDialog(parent), plugins(new Plugins(list)) {
		setWindowTitle("Settings");
		resize(720, 500);
		auto outer = new QVBoxLayout(this);
		outer->setContentsMargins(14, 12, 14, 14);
		auto general = new QWidget;
		auto box = new QVBoxLayout(general);
		box->setContentsMargins(4, 14, 4, 4);
		box->setSpacing(12);
		const std::pair<QCheckBox*, const char*> boxes[] = {{notify, "alerts/notify"}, {tray, "tray/show"}, {background, "tray/background"}};
		for (const auto& [option, key] : boxes) {
			option->setChecked(settings.value(key, option != background).toBool());
			box->addWidget(option);
			const QString name = key;
			connect(option, &QCheckBox::toggled, this, [this, name](bool on) {
				settings.setValue(name, on);
				if (changed)
					changed();
			});
		}
		box->addStretch();
		tabs->addTab(general, "General");
		tabs->addTab(plugins, "Plugins");
		outer->addWidget(tabs);
		connect(tabs, &QTabWidget::currentChanged, this, [this](int i) {
			if (i == 1)
				plugins->look();
		});
		auto buttons = new QDialogButtonBox(QDialogButtonBox::Close);
		connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
		outer->addWidget(buttons);
		connect(&timer, &QTimer::timeout, this, [this] {
			if (isVisible())
				plugins->refresh();
		});
		timer.start(1000);
	}
	void openAt(int tab) {
		tabs->setCurrentIndex(tab);
		plugins->refresh();
		if (tab == 1)
			plugins->look();
		show();
		raise();
		activateWindow();
	}
};
