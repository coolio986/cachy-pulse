#pragma once
// Threshold rules that raise a desktop notification, with a log of what fired and when it cleared.
#include "widgets.h"

class Alerts : public Page {
	struct Rule {
		QString key, title, unit;
		double fallback, low, high;
		bool above;                   // Fires at or above the limit, otherwise at or below it.
		std::function<double()> read; // Negative when the reading is unavailable.
		QCheckBox* on = nullptr;
		QDoubleSpinBox* limit = nullptr;
		QLabel* state = nullptr;
		int streak = 0;
		bool active = false;
	};
	enum { Confirm = 3 }; // Consecutive samples needed to fire or to clear, so one spike stays quiet.
	std::vector<Rule> rules;
	QTableWidget* log = new QTableWidget(0, 2);
	QSettings settings;
	const QString prefix = pc.local() ? QString("alerts/") : "remote/" + pc.id + "/alerts/"; // Each PC has its own limits.

	void record(const QString& text, bool raised) {
		log->insertRow(0);
		auto when = new QTableWidgetItem(QDateTime::currentDateTime().toString("ddd HH:mm:ss"));
		when->setForeground(ui::ink2);
		auto what = new QTableWidgetItem((raised ? "▲ " : "● ") + text);
		what->setForeground(raised ? ui::warning : ui::ink);
		log->setItem(0, 0, when);
		log->setItem(0, 1, what);
		if (log->rowCount() > 300)
			log->removeRow(log->rowCount() - 1);
	}
	QString show(const Rule& r, double v) const {
		return ui::fmt(v, r.unit, r.unit == " GiB" || r.unit == " °C" ? 1 : 0);
	}

public:
	QCheckBox *notify = new QCheckBox("Show a desktop notification when a rule fires"),
	          *tray = new QCheckBox("Show the CPU temperature in the system tray"),
	          *background = new QCheckBox("Keep running in the tray when the window is closed");
	std::function<void(const QString&, const QString&)> announce;
	std::function<void()> optionsChanged;

	explicit Alerts(Machine& pc) : Page(pc) {
		setObjectName("page");
		auto grid = new QGridLayout(this);
		grid->setContentsMargins(0, 0, 0, 0);
		grid->setSpacing(12);
		auto gpuTemp = [this] {
			double high = -1;
			for (int i = 0; i < data.ngpu; i++)
				high = std::max(high, data.gpus[i].temp);
			return high;
		};
		auto videoMemory = [this] {
			double high = -1;
			for (int i = 0; i < data.ngpu; i++)
				if (data.gpus[i].mem_total >= 1024)
					high = std::max(high, 100 * data.gpus[i].mem_used / data.gpus[i].mem_total);
			return high;
		};
		auto overLimit = [this] {
			double count = 0;
			for (int i = 0; i < data.nsensor; i++) {
				const PulseSensor& s = data.sensors[i];
				count += s.kind == 't' && s.warn > 0 && s.value >= s.warn;
			}
			return count;
		};
		rules = {
		    {"cpu", "CPU temperature at or above", " °C", 90, 40, 110, true, [this] { return data.temps[0]; }},
		    {"gpu", "GPU temperature at or above", " °C", 85, 40, 110, true, gpuTemp},
		    {"dimm", "Memory module temperature at or above", " °C", 52, 30, 95, true, [this] { return data.dimm; }},
		    {"ram", "Memory in use at or above", " %", 90, 10, 100, true,
		     [this] { return data.ram > 0 ? 100 * data.used / data.ram : -1; }},
		    {"vram", "Video memory in use at or above", " %", 95, 10, 100, true, videoMemory},
		    {"root", "Free space on the system disk at or below", " GiB", 10, 1, 500, false, [this] { return data.rootfree; }},
		    {"sensor", "Sensors at their driver's high limit, at least", "", 1, 1, 20, true, overLimit},
		};

		auto card = new Card(pc.local() ? QString("Rules") : "Rules for " + pc.name);
		card->aside->setText(QString("a rule fires after %1 samples in a row").arg(int(Confirm)));
		auto rows = new QGridLayout;
		rows->setVerticalSpacing(10);
		rows->setHorizontalSpacing(14);
		for (int i = 0; i < int(rules.size()); i++) {
			Rule& r = rules[i];
			r.on = new QCheckBox(r.title);
			r.on->setChecked(settings.value(prefix + r.key + "/on", true).toBool());
			r.limit = new QDoubleSpinBox;
			r.limit->setRange(r.low, r.high);
			r.limit->setDecimals(0);
			r.limit->setSuffix(r.unit);
			r.limit->setValue(settings.value(prefix + r.key + "/limit", r.fallback).toDouble());
			r.limit->setFixedWidth(110);
			r.state = value(nullptr, Qt::AlignLeft);
			r.state->setMinimumWidth(170);
			rows->addWidget(r.on, i, 0);
			rows->addWidget(r.limit, i, 1);
			rows->addWidget(r.state, i, 2);
			const QString key = r.key;
			connect(r.on, &QCheckBox::toggled, this, [this, key](bool on) { settings.setValue(prefix + key + "/on", on); });
			connect(r.limit, &QDoubleSpinBox::valueChanged, this, [this, key](double v) { settings.setValue(prefix + key + "/limit", v); });
		}
		rows->setColumnStretch(0, 1);
		card->body->addLayout(rows);
		card->body->addStretch();
		grid->addWidget(card, 0, 0);

		auto options = new Card("Notifications and tray");
		const std::pair<QCheckBox*, const char*> boxes[] = {{notify, "alerts/notify"}, {tray, "tray/show"}, {background, "tray/background"}};
		for (const auto& [box, key] : boxes) {
			box->setChecked(settings.value(key, box != background).toBool());
			options->body->addWidget(box);
			const QString name = key;
			connect(box, &QCheckBox::toggled, this, [this, name](bool on) {
				settings.setValue(name, on);
				if (optionsChanged)
					optionsChanged();
			});
		}
		options->body->addStretch();
		grid->addWidget(options, 1, 0);
		options->setVisible(pc.local()); // These belong to the window, not to a PC.

		auto events = new Card("Events this session");
		log->setHorizontalHeaderLabels({"When", "What happened"});
		log->verticalHeader()->hide();
		log->setShowGrid(false);
		log->setEditTriggers(QAbstractItemView::NoEditTriggers);
		log->setSelectionMode(QAbstractItemView::NoSelection);
		log->setFocusPolicy(Qt::NoFocus);
		log->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
		log->horizontalHeader()->setStretchLastSection(true);
		log->setColumnWidth(0, 130);
		events->body->addWidget(log, 1);
		grid->addWidget(events, 0, 1, 2, 1);
		grid->setColumnStretch(0, 5);
		grid->setColumnStretch(1, 4);
		grid->setRowStretch(0, 3);
		grid->setRowStretch(1, 1);
	}
	int active() const {
		int n = 0;
		for (const auto& r : rules)
			n += r.active;
		return n;
	}
	QString firing() const {
		QStringList names;
		for (const auto& r : rules)
			if (r.active)
				names << r.title.section(" at ", 0, 0);
		return names.join(", ");
	}
	// Run on every sample, whether or not the page is visible.
	void evaluate() {
		for (auto& r : rules) {
			double v = r.read(), limit = r.limit->value();
			bool breach = r.on->isChecked() && v >= 0 && (r.above ? v >= limit : v <= limit);
			if (breach == r.active) {
				r.streak = 0;
				continue;
			}
			if (++r.streak < Confirm && r.on->isChecked())
				continue;
			r.streak = 0;
			r.active = breach;
			QString subject = r.title.section(" at ", 0, 0);
			if (breach) {
				QString text = QString("%1 is %2, limit %3").arg(subject, show(r, v), show(r, limit));
				record(text, true);
				if (announce) // The window decides whether to show it.
					announce((pc.local() ? QString("Cachy Pulse") : pc.name) + ": " + subject, text);
			} else
				record(QString("%1 back within its limit at %2").arg(subject, show(r, v)), false);
		}
	}
	void refresh() {
		for (auto& r : rules) {
			double v = r.read();
			if (v < 0)
				r.state->setText(ui::dim("no reading"));
			else if (!r.on->isChecked())
				r.state->setText(ui::dim("off &nbsp;now " + show(r, v)));
			else if (r.active)
				r.state->setText(QString("<span style='color:%1'>▲ Firing</span> &nbsp;now %2").arg(ui::hex(ui::warning), show(r, v)));
			else
				r.state->setText(QString("<span style='color:%1'>● OK</span> &nbsp;%2").arg(ui::hex(ui::good), ui::dim("now " + show(r, v))));
		}
	}
};
