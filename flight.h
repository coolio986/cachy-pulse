#pragma once
// Flight recorder: controls the background recording service and reviews what earlier recordings
// captured, in particular the final moments before the system went down.
#include "widgets.h"

class Flight : public Page {
	struct Recording {
		QString path, boot, end;
		qint64 size = 0;
		double first = 0, last = 0;
	};
	static constexpr const char* Unit = "cachy-pulse-recorder.service";
	std::vector<Recording> files;
	QTableWidget* table = new QTableWidget(0, 4);
	QLabel *state = label(), *kernel = label("", "dim"), *summary = label(), *problem = label("", "dim");
	QPushButton *toggle = new QPushButton("Start recording"), *folder = new QPushButton("Open folder");
	QCheckBox* login = new QCheckBox("Record whenever I am logged in");
	Card* review;
	Ring when, cpuTemp, dimmTemp, gpuTemp, cpuBusy, loadAverage, gpuPower, memoryUsed, cpuPower;
	std::vector<Plot*> plots;
	QString shown;
	bool running = false, enabled = false, available = true;
	int polls = 0;

	static QString run(const QStringList& args, int* code = nullptr) {
		QProcess p;
		p.start("systemctl", QStringList{"--user"} + args);
		bool done = p.waitForFinished(4000);
		if (code)
			*code = done && p.exitStatus() == QProcess::NormalExit ? p.exitCode() : -1;
		return QString::fromUtf8(p.readAllStandardOutput() + p.readAllStandardError()).trimmed();
	}
	// The unit starts the terminal monitor that sits beside this program in headless recording mode.
	bool install() {
		// An AppImage is mounted at a new place each time, so the unit names the file itself. It passes --record on.
		const QString image = qEnvironmentVariable("APPIMAGE");
		QString binary = image.isEmpty() ? QCoreApplication::applicationDirPath() + "/cachy-pulse" : image;
		if (!QFileInfo(binary).isExecutable()) {
			problem->setText("The recorder needs the cachy-pulse program beside this one. Run make install.");
			return false;
		}
		QString dir = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) + "/systemd/user";
		QString text = QString("[Unit]\nDescription=Cachy Pulse flight recorder\n\n[Service]\nExecStart=\"%1\" --record\n"
		                       "Restart=on-failure\nRestartSec=5\nNice=5\n\n[Install]\nWantedBy=default.target\n")
		                   .arg(binary);
		QFile file(dir + "/" + Unit);
		if (file.open(QIODevice::ReadOnly) && file.readAll() == text.toUtf8())
			return true;
		file.close();
		if (!QDir().mkpath(dir) || !file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
			problem->setText("Could not write " + file.fileName());
			return false;
		}
		file.write(text.toUtf8());
		file.close();
		run({"daemon-reload"});
		return true;
	}
	void apply(const QStringList& args) {
		int code = 0;
		QString out = run(args, &code);
		problem->setText(code ? QString("systemctl %1 failed: %2").arg(args.join(' '), out.left(300)) : QString());
		poll(true);
		scan();
	}
	static QString tail(const QString& path, qint64 bytes) {
		QFile f(path);
		if (!f.open(QIODevice::ReadOnly))
			return {};
		if (f.size() > bytes)
			f.seek(f.size() - bytes);
		return QString::fromUtf8(f.readAll());
	}
	void scan() {
		QDir dir(QString::fromUtf8(pulse_rec_dir()));
		std::vector<Recording> found;
		for (const QFileInfo& info : dir.entryInfoList({"pulse-*.csv"}, QDir::Files, QDir::Name | QDir::Reversed)) {
			Recording r;
			r.path = info.absoluteFilePath();
			r.size = info.size();
			QFile f(r.path);
			if (!f.open(QIODevice::ReadOnly))
				continue;
			for (const QString& line : QString::fromUtf8(f.read(4096)).split('\n')) {
				if (line.startsWith("# boot_id="))
					r.boot = line.mid(10).trimmed();
				else if (!line.startsWith('#') && !line.startsWith("time") && r.first == 0)
					r.first = line.section(',', 1, 1).toDouble();
			}
			const QStringList lines = tail(r.path, 4096).split('\n', Qt::SkipEmptyParts);
			for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
				if (it->startsWith("# end"))
					r.end = it->mid(6).trimmed();
				else if (!it->startsWith('#') && it->count(',') > 5) {
					r.last = it->section(',', 1, 1).toDouble();
					break;
				}
			}
			found.push_back(r);
		}
		files = std::move(found);
		QString keep = shown;
		table->setRowCount(int(files.size()));
		int select = files.empty() ? -1 : 0;
		for (int i = 0; i < int(files.size()); i++) {
			const Recording& r = files[i];
			QString ended = verdict(r, i == 0);
			const QString cells[] = {r.first > 0 ? QDateTime::fromSecsSinceEpoch(qint64(r.first)).toString("ddd d MMM, HH:mm:ss") : "–",
			                         r.last > r.first ? ui::span(r.last - r.first) : "–", ended, ui::bytes(double(r.size))};
			for (int c = 0; c < 4; c++) {
				auto item = table->item(i, c);
				if (!item)
					table->setItem(i, c, item = new QTableWidgetItem);
				item->setText(cells[c]);
				item->setForeground(c == 2 && cutOff(r) ? ui::warning : c == 0 || c == 2 ? ui::ink : ui::ink2);
			}
			if (r.path == keep)
				select = i;
		}
		if (select >= 0) {
			table->selectRow(select);
			load(select);
		} else {
			review->title->setText("No recordings yet");
			summary->setText(ui::dim("Start the recorder and its files appear here."));
		}
	}
	// No end marker and a different boot: the machine went down while this file was being written.
	bool cutOff(const Recording& r) const {
		return r.end.isEmpty() && !r.boot.isEmpty() && r.boot != data.boot_id;
	}
	QString verdict(const Recording& r, bool newest) const {
		if (r.end == "rotate")
			return "Continued in the next file";
		if (!r.end.isEmpty())
			return "Stopped normally";
		if (cutOff(r))
			return "▲ Cut off, no clean shutdown";
		return newest && running ? "● Recording now" : "Recorder was killed";
	}
	void load(int index) {
		if (index < 0 || index >= int(files.size()))
			return;
		const Recording& r = files[index];
		shown = r.path;
		for (Ring* ring : {&when, &cpuTemp, &dimmTemp, &gpuTemp, &cpuBusy, &loadAverage, &gpuPower, &memoryUsed, &cpuPower})
			ring->clear();
		QFile head(r.path);
		QStringList columns;
		if (head.open(QIODevice::ReadOnly))
			for (const QString& line : QString::fromUtf8(head.read(4096)).split('\n'))
				if (line.startsWith("time,"))
					columns = line.trimmed().split(',');
		// The last quarter of an hour is what matters after a failure.
		QStringList lines = tail(r.path, 400 * 1024).split('\n', Qt::SkipEmptyParts);
		if (!lines.isEmpty() && r.size > 400 * 1024)
			lines.removeFirst();
		auto column = [&](const char* name) { return int(columns.indexOf(QLatin1String(name))); };
		const int at[] = {column("epoch"),  column("cpu_c"),  column("dimm_c"),       column("gpu0_c"),
		                  column("cpu_pct"), column("load1"), column("gpu0_w"),       column("mem_used_gib"),
		                  column("top_cpu"), column("top_cpu_pct"), column("gpu0_vram_mib"), column("time"), column("cpu_w")};
		Ring* rings[] = {&when, &cpuTemp, &dimmTemp, &gpuTemp, &cpuBusy, &loadAverage, &gpuPower, &memoryUsed};
		const double nan = std::numeric_limits<double>::quiet_NaN();
		QStringList lastRow;
		for (const QString& line : lines) {
			if (line.startsWith('#') || line.startsWith("time,"))
				continue;
			const QStringList cells = line.split(',');
			if (at[0] < 0 || cells.size() < columns.size() || r.last - cells[at[0]].toDouble() > 900)
				continue;
			for (int k = 0; k < 8; k++)
				rings[k]->push(at[k] >= 0 && !cells[at[k]].isEmpty() ? cells[at[k]].toDouble() : nan);
			cpuPower.push(at[12] >= 0 && !cells[at[12]].isEmpty() ? cells[at[12]].toDouble() : nan);
			lastRow = cells;
		}
		double length = when.size() > 1 ? when.last() - when.at(0) : 60;
		for (Plot* p : plots) {
			p->span = std::max(30., length);
			p->update();
		}
		review->title->setText(QString("Final %1 of the recording started %2")
		                           .arg(ui::span(length), QDateTime::fromSecsSinceEpoch(qint64(r.first)).toString("d MMM HH:mm:ss")));
		review->aside->setText(cutOff(r) ? QString("<span style='color:%1'>▲ Cut off without a clean shutdown</span>").arg(ui::hex(ui::warning))
		                                 : verdict(r, index == 0).toHtmlEscaped());
		if (lastRow.isEmpty())
			return summary->setText(ui::dim("This recording holds no samples."));
		auto cell = [&](int k, const QString& unit) {
			return at[k] >= 0 && at[k] < lastRow.size() && !lastRow[at[k]].isEmpty() ? lastRow[at[k]] + unit : QString("–");
		};
		auto peak = [&](const Ring& ring) {
			double high = nan;
			for (int i = 0; i < ring.size(); i++)
				if (when.last() - when.at(i) <= 60 && !std::isnan(ring.at(i)) && !(ring.at(i) <= high))
					high = ring.at(i);
			return high;
		};
		auto pair = [](const QString& k, const QString& v) { return QString("%1 <b>%2</b>").arg(ui::dim(k), v); };
		QStringList last = {pair("CPU", cell(1, " °C")),      pair("memory modules", cell(2, " °C")), pair("CPU busy", cell(4, " %")),
		                    pair("load", cell(5, "")),        pair("processor package", cell(12, " W")),
		                    pair("GPU", cell(6, " W") + ", " + cell(3, " °C")),
		                    pair("video memory", cell(10, " MiB")), pair("memory in use", cell(7, " GiB")),
		                    pair("busiest program", cell(8, "") + " at " + cell(9, " %"))};
		QStringList peaks = {pair("CPU", ui::fmt(peak(cpuTemp), " °C")), pair("memory modules", ui::fmt(peak(dimmTemp), " °C")),
		                     pair("processor package", ui::fmt(peak(cpuPower), " W", 0)), pair("GPU", ui::fmt(peak(gpuPower), " W", 0)),
		                     pair("load", ui::fmt(peak(loadAverage), "", 2))};
		summary->setText(QString("Last sample at <b>%1</b>: &nbsp;%2<br>Highest in the final minute: &nbsp;%3")
		                     .arg(cell(11, "").section(' ', 1), last.join(" &nbsp;·&nbsp; "), peaks.join(" &nbsp;·&nbsp; ")));
	}

public:
	std::function<void()> changed;

	explicit Flight(Machine& pc) : Page(pc) {
		setObjectName("page");
		auto grid = new QGridLayout(this);
		grid->setContentsMargins(0, 0, 0, 0);
		grid->setSpacing(12);

		auto control = new Card("Flight recorder");
		auto what = label("Writes one line of readings to disk every second and forces it through to the drive, so the last "
		                  "moments before a freeze or hard reset survive. It runs as a background service of your login "
		                  "session and keeps recording while this window is closed.",
		                  "dim");
		what->setWordWrap(true);
		control->body->addWidget(what);
		state->setTextFormat(Qt::RichText);
		control->body->addWidget(state);
		auto buttons = new QHBoxLayout;
		buttons->addWidget(toggle);
		buttons->addWidget(folder);
		buttons->addStretch();
		control->body->addLayout(buttons);
		control->body->addWidget(login);
		problem->setWordWrap(true);
		control->body->addWidget(problem);
		kernel->setWordWrap(true);
		kernel->setTextFormat(Qt::RichText);
		control->body->addWidget(kernel);
		control->body->addStretch();
		grid->addWidget(control, 0, 0);

		auto list = new Card("Recordings");
		list->aside->setText("newest first, the 30 most recent are kept");
		table->setHorizontalHeaderLabels({"Started", "Length", "How it ended", "Size"});
		table->verticalHeader()->hide();
		table->setShowGrid(false);
		table->setAlternatingRowColors(true);
		table->setEditTriggers(QAbstractItemView::NoEditTriggers);
		table->setSelectionBehavior(QAbstractItemView::SelectRows);
		table->setSelectionMode(QAbstractItemView::SingleSelection);
		table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
		table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
		table->setColumnWidth(0, 190);
		table->setColumnWidth(1, 120);
		table->setColumnWidth(3, 90);
		list->body->addWidget(table, 1);
		grid->addWidget(list, 0, 1);

		review = new Card("No recordings yet");
		summary->setTextFormat(Qt::RichText);
		summary->setWordWrap(true);
		review->body->addWidget(summary);
		auto row = new QHBoxLayout;
		row->setSpacing(18);
		struct Chart {
			const char* caption;
			Plot* plot;
		};
		auto watts = new Plot(store, Plot::Auto, 50, [](double v) { return ui::num(v, 0) + " W"; }, 110);
		auto loads = new Plot(store, Plot::Auto, 4, [](double v) { return ui::num(v, 1); }, 110);
		auto used = new Plot(store, Plot::Auto, 8, [](double v) { return ui::gib(v); }, 110);
		const Chart charts[] = {
		    {"Temperature", Plot::celsius(store, 110)->add(cpuTemp, ui::blue, "CPU")->add(dimmTemp, ui::orange, "Memory modules")->add(gpuTemp, ui::aqua, "GPU")},
		    {"CPU busy", Plot::percent(store, 110)->add(cpuBusy, ui::blue, "CPU busy")},
		    {"Load average", loads->add(loadAverage, ui::blue, "Load")},
		    {"Power", watts->add(cpuPower, ui::blue, "Processor package")->add(gpuPower, ui::orange, "GPU")},
		    {"Memory in use", used->add(memoryUsed, ui::violet, "In use")}};
		for (const Chart& c : charts) {
			c.plot->time = &when;
			c.plot->replay = true;
			plots.push_back(c.plot);
			auto box = new QVBoxLayout;
			box->setSpacing(4);
			auto caption = label(c.caption, "dim");
			if (c.plot->series.size() > 1) {
				QString key = QString(c.caption) + " &nbsp;";
				for (const auto& s : c.plot->series)
					key += QString(" %1 %2").arg(ui::swatch(s.color), s.name);
				caption->setTextFormat(Qt::RichText);
				caption->setText(key);
			}
			box->addWidget(caption);
			box->addWidget(c.plot, 1);
			row->addLayout(box, c.plot->series.size() > 1 ? 3 : 2);
		}
		review->body->addLayout(row, 1);
		grid->addWidget(review, 1, 0, 1, 2);
		grid->setColumnStretch(0, 2);
		grid->setColumnStretch(1, 3);
		grid->setRowStretch(0, 2);
		grid->setRowStretch(1, 3);

		connect(toggle, &QPushButton::clicked, this, [this] {
			if (running)
				return apply({"stop", Unit});
			if (install())
				apply({"start", Unit});
		});
		connect(login, &QCheckBox::clicked, this, [this](bool on) {
			if (!on)
				return apply({"disable", Unit});
			if (install())
				apply({"enable", Unit});
			else
				login->setChecked(false);
		});
		connect(folder, &QPushButton::clicked, this, [] {
			QDir().mkpath(QString::fromUtf8(pulse_rec_dir()));
			QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromUtf8(pulse_rec_dir())));
		});
		connect(table, &QTableWidget::cellClicked, this, [this](int row) { load(row); });

		// The kernel names the cause of the previous reset on some platforms.
		auto journal = new QProcess(this);
		connect(journal, &QProcess::finished, this, [this, journal] {
			const QStringList lines = QString::fromUtf8(journal->readAllStandardOutput()).split('\n', Qt::SkipEmptyParts);
			for (const QString& line : lines) {
				int from = line.indexOf("reset reason");
				if (from >= 0)
					kernel->setText("Kernel log for this boot: previous system " + line.mid(from).toHtmlEscaped());
			}
			journal->deleteLater();
		});
		connect(journal, &QProcess::errorOccurred, journal, &QObject::deleteLater);
		journal->start("journalctl", {"-k", "-b", "0", "--no-pager", "-o", "cat", "-g", "reset reason"});
#ifdef PULSE_TEST
		available = false;
#endif
		poll(true);
		scan();
	}
	bool recording() const {
		return running;
	}
	// Ask systemd for the service state. Cheap, yet not worth doing on every sample.
	void poll(bool force = false) {
		if (!available || (!force && polls++ % 5))
			return;
		int code = 0;
		bool was = running;
		running = run({"is-active", Unit}, &code) == "active";
		if (code < 0) {
			available = false;
			problem->setText("systemctl is not available, so the background recorder cannot be controlled from here.");
		}
		enabled = run({"is-enabled", Unit}) == "enabled";
		if (was != running && changed)
			changed();
	}
	void refresh() {
		bool was = running;
		poll();
		if (was != running || (running && polls % 5 == 1))
			scan();
		toggle->setText(running ? "Stop recording" : "Start recording");
		toggle->setEnabled(available);
		login->setEnabled(available);
		login->setChecked(enabled);
		state->setText(running ? QString("<span style='color:%1'>● Recording</span> &nbsp;to %2").arg(ui::hex(ui::good), QString::fromUtf8(pulse_rec_dir()))
		                       : QString("○ Not recording &nbsp;") + ui::dim(QString("Files go to ") + pulse_rec_dir()));
	}
};
