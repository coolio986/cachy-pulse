#pragma once
// What ran during a chosen period. Every load graph opens this page when part of it is selected.
#include "widgets.h"

class Past : public Page {
	enum By { Cpu, Gpu, Memory, Video };
	enum Column { Name, Pid, CpuMean, CpuPeak, GpuMean, GpuPeak, MemoryPeak, VideoPeak, Seen, Command, Count };
	struct Metric {
		QString name;
		std::vector<Plot::Series> series;
		By by;
		int gpu = -1; // Adapter, or -1 for all
		Plot::Scale scale;
		double top;
		Plot::Format format, tick;
		int pressure = -1;
		bool fans = false; // Headers without a fan are left out
	};
	struct Total {
		std::shared_ptr<const Program> program;
		QString name;
		int members = 1;
		double cpu = 0, cpuPeak = 0, gpu = 0, gpuPeak = 0, mib = 0, video = 0; // Averages are sums over time until finished
		double first = 0, last = 0;
	};
	std::vector<Metric> metrics;
	QComboBox *metric = new QComboBox, *group = new QComboBox;
	QPushButton *back = new QPushButton("Back"), *latest = new QPushButton("Follow live");
	QLabel *period = label("", "dim"), *facts = value(nullptr, Qt::AlignLeft), *note = label("", "dim");
	Card* listing;
	Plot* plot;
	QTableWidget* table = new QTableWidget(0, Count);
	std::vector<Total> rows;
	Ring own;           // Selected program on the scale of the graph
	QString chosen;     // Row key of that program
	QString summary;    // Averages and peaks of the period
	int wantedPid = 0;
	bool filling = false;

	static QString key(const Total& t) {
		return t.program ? QString("%1/%2").arg(t.program->pid).arg(t.program->start) : t.name;
	}
	const Metric& current() const {
		return metrics[std::max(0, metric->currentIndex())];
	}
	// Period under review: the selection, or everything the graph shows.
	std::pair<double, double> bounds() const {
		if (store.selected())
			return {store.from, store.to};
		double end = plot->until > 0 ? plot->until : store.t.last();
		return {end - store.window, end};
	}
	static double amount(const Total& t, const Metric& m) {
		return m.by == Cpu ? t.cpu : m.by == Gpu ? t.gpu : m.by == Memory ? t.mib : t.video;
	}
	double mean(const Ring& r, double from, double to, double* peak = nullptr, double* when = nullptr) const {
		double sum = 0, time = 0, high = std::numeric_limits<double>::quiet_NaN();
		int offset = store.t.size() - r.size();
		for (int i = std::max(0, offset); i < store.t.size(); i++) {
			double at = store.t.at(i), v = r.at(i - offset);
			if (at < from || at > to || std::isnan(v))
				continue;
			double w = store.length(i);
			sum += v * w;
			time += w;
			if (!(high >= v)) {
				high = v;
				if (when)
					*when = at;
			}
		}
		if (peak)
			*peak = high;
		return time > 0 ? sum / time : std::numeric_limits<double>::quiet_NaN();
	}
	// Whether a fan turned at any time that is still remembered
	bool turned(const Ring& r) const {
		for (int i = 0; i < r.size(); i++)
			if (r.at(i) > 0)
				return true;
		return false;
	}
	static QString fanName(const PulseSensor& s) {
		return QString::fromUtf8(s.label).replace("System Fan #", "System fan ").replace("Pump Fan", "Pump");
	}
	static QString clock(double t) {
		return QDateTime::fromMSecsSinceEpoch(qint64(t * 1000)).toString("HH:mm:ss");
	}
	void collect() {
		const auto [from, to] = bounds();
		const Metric& m = current();
		const bool grouped = group->currentIndex() == 1;
		QHash<QString, int> index;
		QHash<QString, QSet<int>> members;
		rows.clear();
		double time = 0;
		for (int i = 0; i < store.t.size(); i++) {
			double at = store.t.at(i), w = store.length(i);
			if (at < from || at > to)
				continue;
			time += w;
			// Peaks of a group are the peaks of its sum, so add up one moment first.
			struct Now {
				double cpu = 0, gpu = 0, mib = 0, video = 0;
			};
			QHash<int, Now> moment;
			auto row = [&](const std::shared_ptr<const Program>& p) {
				const QString k = grouped ? p->name : QString("%1/%2").arg(p->pid).arg(p->start);
				auto found = index.find(k);
				if (found == index.end()) {
					found = index.insert(k, int(rows.size()));
					Total t;
					t.name = p->name;
					t.program = grouped ? nullptr : p;
					t.first = at;
					rows.push_back(t);
				}
				if (grouped)
					members[k].insert(p->pid);
				rows[*found].last = at;
				return *found;
			};
			const Moment& past = store.moment(i);
			for (const auto& u : past.cpu) {
				Now& n = moment[row(u.program)];
				n.cpu += u.pct;
				n.mib += u.mib;
			}
			for (const auto& u : past.gpu) {
				if (m.gpu >= 0 && u.gpu != m.gpu)
					continue;
				Now& n = moment[row(u.program)];
				n.gpu += u.busy;
				n.video += u.mib;
			}
			for (auto it = moment.cbegin(); it != moment.cend(); ++it) {
				Total& t = rows[it.key()];
				t.cpu += it->cpu * w;
				t.gpu += it->gpu * w;
				t.cpuPeak = std::max(t.cpuPeak, it->cpu);
				t.gpuPeak = std::max(t.gpuPeak, it->gpu);
				t.mib = std::max(t.mib, it->mib);
				t.video = std::max(t.video, it->video);
			}
		}
		for (Total& t : rows) {
			t.cpu = time > 0 ? t.cpu / time : 0;
			t.gpu = time > 0 ? t.gpu / time : 0;
			if (grouped)
				t.members = int(members[t.name].size());
		}
		std::sort(rows.begin(), rows.end(), [&](const Total& a, const Total& b) {
			double x = amount(a, m), y = amount(b, m);
			return x != y ? x > y : a.cpu != b.cpu ? a.cpu > b.cpu : a.mib > b.mib;
		});
		describe(from, to, time);
		if (rows.size() > 100)
			rows.resize(100);
	}
	void describe(double from, double to, double time) {
		const Metric& m = current();
		period->setText(QString("%1 to %2 &nbsp;·&nbsp; %3%4").arg(clock(from), clock(to), ui::span(std::max(1., std::round(to - from))),
		                                                            store.selected() ? " selected" : " shown, drag on the graph to narrow it down"));
		QStringList parts;
		for (const auto& s : m.series) {
			double high, when = 0, average = mean(*s.ring, from, to, &high, &when);
			if (std::isnan(average) || (m.fans && !turned(*s.ring)))
				continue;
			parts << QString("%1 %2 average <b>%3</b>, peak <b>%4</b> %5")
			             .arg(ui::swatch(s.color), s.name, m.format(average), m.format(high), ui::dim("at " + clock(when)));
		}
		QStringList more;
		auto add = [&](const QString& name, const Ring& r, const QString& unit, bool peak) {
			for (const auto& s : m.series)
				if (s.ring == &r)
					return;
			double high, average = mean(r, from, to, &high);
			if (!std::isnan(average))
				more << ui::dim(name) + " " + ui::fmt(peak ? high : average, unit, 0);
		};
		add("CPU", store.cpu, " %", false);
		for (int i = 0; i < data.ngpu; i++)
			add(QString::fromUtf8(data.gpus[i].name), store.gpu[i].busy, " %", false);
		add("CPU pressure", store.pressure[0], " %", false);
		add("package", store.watts, " W", false);
		// How warm it got and how fast the fans ran, whatever the graph shows.
		QStringList cooling;
		auto both = [&](const QString& name, const Ring& r, const QString& unit) {
			for (const auto& s : m.series)
				if (s.ring == &r) // Described already
					return;
			double high, average = mean(r, from, to, &high);
			if (!std::isnan(average))
				cooling << ui::dim(name.toHtmlEscaped()) + QString(" %1, peak <b>%2</b>").arg(ui::num(average, 0), ui::fmt(high, unit, 0));
		};
		both("CPU", store.cpuTemp, " °C");
		for (int i = 0; i < data.ngpu; i++)
			both(data.ngpu > 1 ? QString::fromUtf8(data.gpus[i].name) : QString("GPU"), store.gpu[i].temp, " °C");
		for (int i = 0; i < data.nsensor && i < int(store.sensor.size()); i++)
			if (data.sensors[i].kind == 'f' && turned(store.sensor[i]))
				both(fanName(data.sensors[i]), store.sensor[i], " RPM");
		summary = parts.join(" &nbsp; ") + "%1<br>" + more.join(" &nbsp;·&nbsp; ") + (cooling.isEmpty() ? QString() : "<br>" + cooling.join(" &nbsp;·&nbsp; "));

		QString text;
		if (m.pressure >= 0) { // Who waited, by share of the period.
			QHash<QString, double> share;
			for (int i = 0; i < store.t.size(); i++)
				if (store.t.at(i) >= from && store.t.at(i) <= to && !store.moment(i).stalled[m.pressure].isEmpty())
					share[store.moment(i).stalled[m.pressure]] += store.length(i);
			QString worst;
			for (auto it = share.cbegin(); it != share.cend(); ++it)
				if (worst.isEmpty() || it.value() > share[worst])
					worst = it.key();
			text = worst.isEmpty() || time <= 0 ? "No service or application stood out as waiting."
			                                    : QString("Waiting longest: %1, for %2 % of this period. The programs below were running at the time.")
			                                          .arg(worst).arg(qMin(100., 100 * share[worst] / time), 0, 'f', 0);
		} else if (m.by == Cpu || m.by == Gpu) {
			const Ring* total = m.by == Cpu ? &store.cpu : m.gpu >= 0 ? &store.gpu[m.gpu].busy : nullptr;
			double load = total ? mean(*total, from, to) * (m.by == Cpu ? data.threads : 1) : 0, listed = 0;
			for (const Total& t : rows)
				listed += amount(t, m);
			if (load > (m.by == Cpu ? 20 : 3))
				text = QString("Programs found account for about %1 % of this load.").arg(qMin(100., 100 * listed / load), 0, 'f', 0) +
				       (listed < load * 0.8 ? m.by == Cpu ? " The rest is mostly programs too short-lived to be seen between two readings."
				                                          : " The rest belongs to programs the driver does not report."
				                            : "");
		}
		note->setText(text);
		note->setVisible(!text.isEmpty());
	}
	// The selected program over time, on the same scale as the graph.
	void trace() {
		own.clear();
		QString legend;
		plot->series = current().series;
		const Metric& m = current();
		if (m.fans)
			plot->series.erase(std::remove_if(plot->series.begin(), plot->series.end(), [this](const Plot::Series& s) { return !turned(*s.ring); }), plot->series.end());
		const Total* t = nullptr;
		for (const Total& r : rows)
			if (!chosen.isEmpty() && key(r) == chosen)
				t = &r;
		if (t && m.pressure < 0 && (m.by == Cpu || m.by == Gpu || m.by == Memory || m.by == Video) && m.format(1) != "" && scaled(m)) {
			for (int i = 0; i < store.t.size(); i++) {
				double v = 0;
				auto mine = [&](const std::shared_ptr<const Program>& p) { return t->program ? p == t->program : p->name == t->name; };
				if (m.by == Cpu || m.by == Memory) {
					for (const auto& u : store.moment(i).cpu)
						if (mine(u.program))
							v += m.by == Cpu ? u.pct / std::max(1, data.threads) : u.mib / 1024;
				} else
					for (const auto& u : store.moment(i).gpu)
						if (u.gpu == m.gpu && mine(u.program))
							v += m.by == Gpu ? u.busy : u.mib;
				own.push(v);
			}
			plot->add(own, ui::orange, t->name);
			legend = QString(" &nbsp; %1 %2").arg(ui::swatch(ui::orange), t->name.toHtmlEscaped()) +
			         (m.by == Cpu ? ui::dim(" as a share of all CPUs") : QString());
		}
		facts->setText(QString(summary).replace("%1", legend));
		plot->update();
	}
	// Temperature, power and split graphs have no per-program equivalent.
	bool scaled(const Metric& m) const {
		return m.series.size() == 1 && (m.series[0].ring == &store.cpu || m.series[0].ring == &store.memory ||
		                                (m.gpu >= 0 && (m.series[0].ring == &store.gpu[m.gpu].busy || m.series[0].ring == &store.gpu[m.gpu].vram)));
	}
	void fill() {
		filling = true;
		const Metric& m = current();
		const bool grouped = group->currentIndex() == 1;
		table->horizontalHeaderItem(Pid)->setText(grouped ? "Processes" : "PID");
		table->setColumnHidden(Command, grouped);
		table->setRowCount(int(rows.size()));
		int select = -1;
		const double newest = store.t.last();
		for (int r = 0; r < int(rows.size()); r++) {
			const Total& t = rows[r];
			if (wantedPid && t.program && t.program->pid == wantedPid) {
				chosen = key(t);
				wantedPid = 0;
			}
			if (key(t) == chosen)
				select = r;
			bool gone = t.program && t.program->seen < newest - 0.001;
			const QString cells[] = {t.name, t.program ? QString::number(t.program->pid) : QString("× %1").arg(t.members),
			                         ui::fmt(t.cpu, " %"), ui::fmt(t.cpuPeak, " %", 0), ui::fmt(t.gpu, " %"), ui::fmt(t.gpuPeak, " %", 0),
			                         t.mib > 0 ? ui::mib(t.mib) : QString("–"), t.video > 0 ? ui::mib(t.video) : QString("–"),
			                         gone ? "ended " + clock(t.program->seen) : grouped ? QString("–") : QString("still running"),
			                         t.program ? t.program->command : QString()};
			for (int c = 0; c < Count; c++) {
				auto item = table->item(r, c);
				if (!item)
					table->setItem(r, c, item = new QTableWidgetItem);
				item->setText(cells[c]);
				bool key = c == Name || (m.by == Cpu && c == CpuMean) || (m.by == Gpu && c == GpuMean) || (m.by == Memory && c == MemoryPeak) ||
				           (m.by == Video && c == VideoPeak);
				item->setForeground(key ? ui::ink : ui::ink2);
				item->setToolTip(c == Command || c == Name ? cells[Command].left(600) : QString());
			}
		}
		if (select >= 0)
			table->selectRow(select);
		else
			table->clearSelection();
		filling = false;
		listing->aside->setText(rows.empty() ? "nothing recorded in this period" : "CPU: 100 % is one logical CPU &nbsp;·&nbsp; click a program to draw it on the graph");
	}
	void show() {
		collect();
		fill();
		trace();
		latest->setEnabled(plot->until > 0 || store.selected());
	}
	void adopt(int i) {
		const Metric& m = metrics[i];
		plot->scale = m.scale;
		plot->top = m.top;
		plot->format = m.format;
		plot->tick = m.tick;
	}

public:
	std::function<void()> leave;

	explicit Past(Machine& pc) : Page(pc) {
		setObjectName("page");
		auto percent = [](double v) { return ui::num(v, 0) + " %"; };
		auto celsius = [](double v) { return ui::num(v, 0) + " °C"; };
		auto watts = [](double v) { return ui::num(v, 0) + " W"; };
		metrics.push_back({"CPU utilization", {{&store.cpu, ui::blue, "All CPUs"}}, Cpu, -1, Plot::Fixed, 100, percent, {}});
		for (int i = 0; i < data.ngpu; i++)
			metrics.push_back({QString("%1 utilization").arg(data.gpus[i].name), {{&store.gpu[i].busy, ui::aqua, "GPU"}}, Gpu, i, Plot::Fixed, 100, percent, {}});
		metrics.push_back({"CPU time split",
		                   {{&store.user, ui::blue, "Programs"}, {&store.system, ui::orange, "Kernel"}, {&store.iowait, ui::aqua, "Waiting for I/O"}},
		                   Cpu, -1, Plot::Fixed, 100, percent, {}});
		const char* kinds[] = {"CPU pressure", "Memory pressure", "I/O pressure"};
		for (int k = 0; k < 3; k++)
			metrics.push_back({kinds[k], {{&store.pressure[k], ui::blue, "Time stalled"}}, k == 1 ? Memory : Cpu, -1, Plot::Fixed, 100, percent, {}, k});
		metrics.push_back({"CPU temperature", {{&store.cpuTemp, ui::blue, "CPU"}}, Cpu, -1, Plot::Fixed, 100, celsius, {}});
		metrics.push_back({"Memory in use", {{&store.memory, ui::blue, "All programs"}}, Memory, -1, Plot::Fixed, std::max(1., data.ram),
		                   [](double v) { return ui::gib(v); }, {}});
		for (int i = 0; i < data.ngpu; i++) {
			const PulseGpu& g = data.gpus[i];
			metrics.push_back({QString("%1 video memory").arg(g.name), {{&store.gpu[i].vram, ui::blue, "In use"}}, Video, i, Plot::Fixed,
			                   g.mem_total > 0 ? g.mem_total : 1024, [](double v) { return ui::mib(v); }, {}});
			metrics.push_back({QString("%1 temperature").arg(g.name), {{&store.gpu[i].temp, ui::blue, "GPU"}}, Gpu, i, Plot::Fixed, 100, celsius, {}});
			if (g.power >= 0)
				metrics.push_back({QString("%1 power").arg(g.name), {{&store.gpu[i].power, ui::blue, "GPU"}}, Gpu, i, Plot::Auto,
				                   g.power_limit > 0 ? g.power_limit : 10, watts, {}});
		}
		const QColor colors[] = {ui::blue, ui::orange, ui::aqua, ui::yellow, ui::magenta, ui::green, ui::violet, ui::red};
		Metric warm{"CPU and GPU temperature", {{&store.cpuTemp, ui::blue, "CPU"}}, Cpu, -1, Plot::Fixed, 100, celsius, {}};
		for (int i = 0; i < data.ngpu; i++)
			warm.series.push_back({&store.gpu[i].temp, colors[(i + 1) % 8], data.ngpu > 1 ? QString::fromUtf8(data.gpus[i].name) : QString("GPU")});
		if (data.ngpu)
			metrics.push_back(warm);
		Metric fans{"Fan speeds", {}, Cpu, -1, Plot::Auto, 500, [](double v) { return ui::num(v, 0) + " RPM"; }, {}};
		fans.fans = true;
		for (int i = 0; i < data.nsensor && i < int(store.sensor.size()); i++)
			if (data.sensors[i].kind == 'f')
				fans.series.push_back({&store.sensor[i], colors[fans.series.size() % 8], fanName(data.sensors[i])});
		if (!fans.series.empty())
			metrics.push_back(fans);
		for (const Metric& m : metrics)
			metric->addItem(m.name);
		metric->setMinimumWidth(230);
		metric->setMaxVisibleItems(20);
		group->addItems({"Each process", "Grouped by name"});

		auto column = new QVBoxLayout(this);
		column->setContentsMargins(0, 0, 0, 0);
		column->setSpacing(12);
		auto tools = new QHBoxLayout;
		tools->setSpacing(12);
		tools->addWidget(back);
		tools->addWidget(metric);
		period->setTextFormat(Qt::RichText);
		tools->addWidget(period);
		tools->addStretch();
		tools->addWidget(latest);
		tools->addWidget(group);
		column->addLayout(tools);
		back->setToolTip("Esc");
		latest->setToolTip("Clear the selection and show current readings");

		auto graph = new QFrame;
		graph->setObjectName("card");
		auto body = new QVBoxLayout(graph);
		body->setContentsMargins(16, 12, 16, 14);
		plot = new Plot(store, Plot::Fixed, 100, percent, 150);
		plot->selectable = true;
		plot->series = metrics[0].series;
		body->addWidget(plot, 1);
		facts->setWordWrap(true);
		body->addWidget(facts);
		column->addWidget(graph, 4);

		listing = new Card("Programs in this period");
		table->setHorizontalHeaderLabels({"Program", "PID", "CPU avg", "CPU peak", "GPU avg", "GPU peak", "Memory", "Video memory", "State", "Command line"});
		table->horizontalHeaderItem(MemoryPeak)->setToolTip("Highest in this period");
		table->horizontalHeaderItem(VideoPeak)->setToolTip("Highest in this period");
		table->verticalHeader()->hide();
		table->setShowGrid(false);
		table->setWordWrap(false);
		table->setAlternatingRowColors(true);
		table->setEditTriggers(QAbstractItemView::NoEditTriggers);
		table->setSelectionBehavior(QAbstractItemView::SelectRows);
		table->setSelectionMode(QAbstractItemView::SingleSelection);
		table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
		table->horizontalHeader()->setStretchLastSection(true);
		const int widths[] = {170, 84, 84, 84, 84, 84, 96, 110, 124};
		for (int c = 0; c < Command; c++)
			table->setColumnWidth(c, widths[c]);
		listing->body->addWidget(table, 1);
		note->setWordWrap(true);
		listing->body->addWidget(note);
		column->addWidget(listing, 7);

		connect(back, &QPushButton::clicked, this, [this] {
			if (leave)
				leave();
		});
		connect(latest, &QPushButton::clicked, this, [this] { live(); });
		connect(metric, &QComboBox::currentIndexChanged, this, [this](int i) {
			adopt(i);
			show();
		});
		connect(group, &QComboBox::currentIndexChanged, this, [this] {
			chosen.clear();
			show();
		});
		connect(table, &QTableWidget::itemSelectionChanged, this, [this] {
			if (filling)
				return;
			int r = table->selectedItems().isEmpty() ? -1 : table->selectedItems().first()->row();
			chosen = r >= 0 && r < int(rows.size()) ? key(rows[r]) : QString();
			trace();
		});
	}
	bool owns(const Plot* p) const {
		return p == plot;
	}
	// Show the selection made on a graph. The view stands still while time moves on.
	void inspect(const Ring* source, int pid) {
		if (source)
			for (size_t i = 0; i < metrics.size(); i++)
				for (const auto& s : metrics[i].series)
					if (s.ring == source) {
						QSignalBlocker quiet(metric);
						metric->setCurrentIndex(int(i));
						adopt(int(i));
						source = nullptr;
						goto found;
					}
	found:
		if (pid) {
			chosen.clear();
			wantedPid = pid;
			QSignalBlocker quiet(group);
			group->setCurrentIndex(0);
		}
		if (plot->until <= 0)
			plot->until = store.t.last();
		show();
	}
	void live() {
		plot->until = 0;
		store.from = store.to = 0;
		show();
	}
	void refresh() {
		if (plot->until <= 0)
			show();
		else
			trace(); // New samples moved the series along.
	}
	// Test hook.
	void selectRow(int r) {
		table->selectRow(r);
	}
	void choose(const QString& name) {
		metric->setCurrentText(name);
	}
	Plot* graph() {
		return plot;
	}
};
