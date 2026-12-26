#pragma once
// Pressure: how long work was stalled, which service or application waited, and why.
#include "widgets.h"

class Stalls : public Page {
	enum Column { Name, Cpu, Memory, Io, Used, Limit, Held, Since, Count };
	struct Episode {
		int kind;
		double start, end, peak; // end is zero while it lasts
		QString cause;
	};
	static constexpr double Begin = 10, Over = 5; // Percent, ten second average.
	Card* cards[3];
	QLabel *heroes[3], *causes[3];
	QTableWidget *table = new QTableWidget(0, Count), *log = new QTableWidget(0, 5);
	std::vector<Episode> episodes; // Oldest first.
	int open[3] = {-1, -1, -1};
	bool logged = false;

	static QString kindName(int k) {
		return QStringList{"CPU", "Memory", "I/O"}[k];
	}
	QString file() const {
		return QString::fromUtf8(pulse_rec_dir()) + "/pressure-events" + (pc.local() ? QString() : "-" + QString(pc.id).replace(':', '_')) + ".tsv";
	}
	static void setup(QTableWidget* t, const QStringList& heads) {
		t->setHorizontalHeaderLabels(heads);
		t->verticalHeader()->hide();
		t->setShowGrid(false);
		t->setAlternatingRowColors(true);
		t->setEditTriggers(QAbstractItemView::NoEditTriggers);
		t->setSelectionBehavior(QAbstractItemView::SelectRows);
		t->setSelectionMode(QAbstractItemView::SingleSelection);
		t->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
	}
	static QTableWidgetItem* cell(QTableWidget* t, int r, int c) {
		auto item = t->item(r, c);
		if (!item)
			t->setItem(r, c, item = new QTableWidgetItem);
		return item;
	}
	void load() {
		QFile f(file());
		if (!f.open(QIODevice::ReadOnly))
			return;
		QStringList lines = QString::fromUtf8(f.readAll()).split('\n', Qt::SkipEmptyParts);
		for (const QString& line : lines.mid(std::max(0, int(lines.size()) - 200))) {
			const QStringList c = line.split('\t');
			if (c.size() == 5 && c[0].toInt() >= 0 && c[0].toInt() < 3)
				episodes.push_back({c[0].toInt(), c[1].toDouble(), c[2].toDouble(), c[3].toDouble(), c[4]});
		}
	}
	void save(const Episode& e) const {
		QDir().mkpath(QString::fromUtf8(pulse_rec_dir()));
		QFile f(file());
		if (f.open(QIODevice::Append))
			f.write(QString("%1\t%2\t%3\t%4\t%5\n").arg(e.kind).arg(e.start, 0, 'f', 0).arg(e.end, 0, 'f', 0).arg(e.peak, 0, 'f', 1).arg(e.cause).toUtf8());
	}

public:
	QString cause(int kind) const {
		char b[900];
		pulse_cause(&data, kind, b, sizeof b);
		return QString::fromUtf8(b);
	}
	explicit Stalls(Machine& pc) : Page(pc) {
		setObjectName("page");
		auto grid = new QGridLayout(this);
		grid->setContentsMargins(0, 0, 0, 0);
		grid->setSpacing(12);
		for (int k = 0; k < 3; k++) {
			cards[k] = new Card(kindName(k) + " pressure");
			heroes[k] = label("", "hero");
			heroes[k]->setTextFormat(Qt::RichText);
			causes[k] = label("", "dim");
			causes[k]->setWordWrap(true);
			causes[k]->setAlignment(Qt::AlignTop | Qt::AlignLeft);
			causes[k]->setMinimumHeight(64);
			cards[k]->body->addWidget(heroes[k]);
			cards[k]->body->addWidget(Plot::percent(store, 96)->select()->add(store.pressure[k], ui::blue, "Time stalled"), 1);
			cards[k]->body->addWidget(causes[k]);
			grid->addWidget(cards[k], 0, k);
			grid->setColumnStretch(k, 1);
		}
		auto who = new Card("Who is waiting");
		who->aside->setText("share of time with work stalled, 10 s average. Rows overlap and do not add up.");
		setup(table, {"Service or application", "CPU wait", "Memory wait", "I/O wait", "CPU used", "Limits", "Held at limit", "CPU wait in total"});
		table->horizontalHeader()->setSectionResizeMode(Name, QHeaderView::Stretch);
		for (int c = Cpu; c < Count; c++)
			table->setColumnWidth(c, c == Limit ? 170 : c == Since ? 140 : 105);
		table->horizontalHeaderItem(Held)->setToolTip("Scheduling periods in which the group used up its CPU limit and was paused");
		table->horizontalHeaderItem(Since)->setToolTip("Stalled time since the service or application started");
		who->body->addWidget(table, 1);
		grid->addWidget(who, 1, 0, 1, 3);
		auto past = new Card("Pressure events");
		past->aside->setText("logged from 10 % while Cachy Pulse is running");
		setup(log, {"Started", "Type", "Peak", "Lasted", "Cause at the peak"});
		log->horizontalHeader()->setStretchLastSection(true);
		const int widths[] = {150, 80, 80, 110};
		for (int c = 0; c < 4; c++)
			log->setColumnWidth(c, widths[c]);
		past->body->addWidget(log, 1);
		grid->addWidget(past, 2, 0, 1, 3);
		grid->setRowStretch(0, 5);
		grid->setRowStretch(1, 5);
		grid->setRowStretch(2, 3);
		load();
	}
	// Run on every sample so an event is explained even when nobody was looking.
	void evaluate() {
		double now = QDateTime::currentMSecsSinceEpoch() / 1000.;
		for (int k = 0; k < 3; k++) {
			double v = data.pressure[k];
			if (open[k] < 0) {
				if (v < Begin)
					continue;
				open[k] = int(episodes.size());
				episodes.push_back({k, now, 0, 0, ""});
			}
			Episode& e = episodes[open[k]];
			if (v > e.peak || e.cause.isEmpty()) {
				e.peak = std::max(e.peak, v);
				QString text = cause(k);
				if (!text.isEmpty())
					e.cause = text;
			}
			if (v < Over) {
				e.end = now;
				save(e);
				open[k] = -1;
			}
			logged = false;
		}
	}
	// Keep an event that is still running when the program quits.
	void finish() {
		for (int k = 0; k < 3; k++)
			if (open[k] >= 0) {
				episodes[open[k]].end = QDateTime::currentMSecsSinceEpoch() / 1000.;
				save(episodes[open[k]]);
				open[k] = -1;
			}
	}
	void refresh() {
		const Pulse& s = data;
		for (int k = 0; k < 3; k++) {
			double v = s.pressure[k];
			heroes[k]->setText(ui::hero(ui::num(v), "%"));
			cards[k]->aside->setText(ui::badge(ui::heat(v, 10, 40)) + QString(" &nbsp;1 min %1 &nbsp;·&nbsp; 5 min %2")
			                                                              .arg(ui::fmt(s.pressure_long[k][0], " %"), ui::fmt(s.pressure_long[k][1], " %")));
			QString why = v >= 1 ? cause(k) : QString();
			causes[k]->setText(!why.isEmpty() ? why : v >= 1 ? "Spread over many short waits, no single source." : "Nothing is being held up.");
		}
		std::vector<const PulseGroup*> rows;
		for (int i = 0; i < s.ngroup; i++) {
			const PulseGroup& g = s.groups[i];
			if (g.leaf || g.quota > 0 || g.memory_limit > 0)
				rows.push_back(&g);
		}
		auto worst = [](const PulseGroup* g) { return std::max({g->stall[0], g->stall[1], g->stall[2]}); };
		std::sort(rows.begin(), rows.end(), [&](const PulseGroup* a, const PulseGroup* b) {
			double x = std::floor(worst(a) * 10), y = std::floor(worst(b) * 10);
			return x != y ? x > y : a->total[0] > b->total[0];
		});
		if (rows.size() > 40)
			rows.resize(40);
		table->setRowCount(int(rows.size()));
		for (int r = 0; r < int(rows.size()); r++) {
			const PulseGroup& g = *rows[r];
			char who[256];
			pulse_busiest(&data, int(&g - s.groups), who, sizeof who);
			QStringList limits;
			if (g.quota > 0)
				limits << QString("%1 CPUs").arg(g.quota);
			if (g.memory_limit > 0)
				limits << ui::gib(g.memory_limit, 0);
			const QString cells[] = {QString::fromUtf8(g.name) + (*who ? "   " + QString::fromUtf8(who) : QString()),
			                         ui::fmt(g.stall[0], " %"), ui::fmt(g.stall[1], " %"), ui::fmt(g.stall[2], " %"),
			                         ui::num(g.cpu / 100, 2) + " CPUs", limits.isEmpty() ? QString("–") : limits.join(", "),
			                         g.quota > 0 ? ui::fmt(g.throttled, " %", 0) : QString("–"), ui::span(g.total[0])};
			for (int c = 0; c < Count; c++) {
				auto item = cell(table, r, c);
				item->setText(cells[c]);
				bool high = (c >= Cpu && c <= Io && g.stall[c - Cpu] >= 10) || (c == Held && g.throttled > 5);
				item->setForeground(high ? ui::warning : c == Name ? ui::ink : ui::ink2);
				item->setToolTip(c == Name ? QString::fromUtf8(g.path) : table->horizontalHeaderItem(c)->toolTip());
			}
		}
		if (logged)
			return;
		logged = true;
		int n = std::min(200, int(episodes.size()));
		log->setRowCount(n);
		for (int r = 0; r < n; r++) {
			const Episode& e = episodes[episodes.size() - 1 - r];
			const QString cells[] = {QDateTime::fromSecsSinceEpoch(qint64(e.start)).toString("d MMM HH:mm:ss"), kindName(e.kind),
			                         ui::fmt(e.peak, " %", 0), e.end ? ui::span(e.end - e.start) : QString("ongoing"),
			                         e.cause.isEmpty() ? QString("No single source found") : e.cause};
			for (int c = 0; c < 5; c++) {
				auto item = cell(log, r, c);
				item->setText(cells[c]);
				item->setToolTip(c == 4 ? e.cause : QString());
				item->setForeground(c == 4 ? ui::ink : ui::ink2);
			}
		}
	}
};
