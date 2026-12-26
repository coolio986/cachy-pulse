#pragma once
// Each graphics adapter in detail, plus the programs using it.
#include "widgets.h"

class Graphics : public Page {
	struct Unit {
		Card* card;
		QLabel* tiles[6];
	};
	std::vector<Unit> units;
	QTableWidget* table = nullptr;
	QLabel* none = nullptr;

	static QWidget* captioned(const QString& caption, QWidget* w) {
		auto box = new QWidget;
		auto v = new QVBoxLayout(box);
		v->setContentsMargins(0, 0, 0, 0);
		v->setSpacing(4);
		v->addWidget(label(caption, "dim"));
		v->addWidget(w, 1);
		return box;
	}

public:
	explicit Graphics(Machine& pc) : Page(pc) {
		setObjectName("page");
		auto column = new QVBoxLayout(this);
		column->setContentsMargins(0, 0, 0, 0);
		column->setSpacing(12);
		const char* captions[] = {"Utilization", "Video memory", "Power", "Temperature", "Fan", "Core clock"};
		for (int i = 0; i < data.ngpu; i++) {
			const PulseGpu& g = data.gpus[i];
			Unit u;
			u.card = new Card(QString("GPU %1 · %2").arg(i).arg(g.name));
			auto tiles = new QHBoxLayout;
			tiles->setSpacing(28);
			for (int k = 0; k < 6; k++) {
				auto v = new QVBoxLayout;
				v->setSpacing(1);
				v->addWidget(label(captions[k], "dim"));
				v->addWidget(u.tiles[k] = value("tile", Qt::AlignLeft));
				tiles->addLayout(v);
			}
			tiles->addStretch();
			u.card->body->addLayout(tiles);
			auto plots = new QHBoxLayout;
			plots->setSpacing(18);
			plots->addWidget(captioned("Utilization", Plot::percent(store, 84)->select()->add(store.gpu[i].busy, ui::aqua, "Utilization")), 1);
			double total = g.mem_total > 0 ? g.mem_total : 1024;
			auto memory = new Plot(store, Plot::Fixed, total, [](double v) { return ui::mib(v); }, 84);
			plots->addWidget(captioned("Video memory", memory->select()->add(store.gpu[i].vram, ui::violet, "In use")), 1);
			auto power = new Plot(store, Plot::Auto, g.power_limit > 0 ? g.power_limit : 10, [](double v) { return ui::num(v, 0) + " W"; }, 84);
			plots->addWidget(captioned("Power", power->select()->add(store.gpu[i].power, ui::yellow, "Power")), 1);
			plots->addWidget(captioned("Temperature", Plot::celsius(store, 84)->select()->add(store.gpu[i].temp, ui::orange, "Temperature")), 1);
			u.card->body->addLayout(plots, 1);
			column->addWidget(u.card, 3);
			units.push_back(u);
		}
		auto users = new Card("Programs using the GPU");
		users->aside->setText("GPU % is a 5 s average");
		table = new QTableWidget(0, 5);
		table->setHorizontalHeaderLabels({"Program", "PID", "Adapter", "GPU %", "Video memory"});
		table->horizontalHeaderItem(3)->setToolTip("Share of time the adapter spent on this program");
		table->verticalHeader()->hide();
		table->setShowGrid(false);
		table->setAlternatingRowColors(true);
		table->setEditTriggers(QAbstractItemView::NoEditTriggers);
		table->setSelectionBehavior(QAbstractItemView::SelectRows);
		table->setSelectionMode(QAbstractItemView::SingleSelection);
		table->setFocusPolicy(Qt::NoFocus);
		table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
		table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
		for (int c = 1; c < 5; c++)
			table->setColumnWidth(c, c == 2 ? 240 : 130);
		users->body->addWidget(table, 1);
		users->body->addWidget(none = label("", "dim"));
		none->setWordWrap(true);
		column->addWidget(users, data.ngpu > 1 ? 3 : 4);
		if (!data.ngpu)
			users->title->setText("No graphics adapter detected");
	}

	void refresh() {
		const Pulse& s = data;
		for (size_t i = 0; i < units.size(); i++) {
			const PulseGpu& g = s.gpus[i];
			QLabel** t = units[i].tiles;
			t[0]->setText(ui::fmt(g.busy, " %", 0));
			t[1]->setText(g.mem_total > 0 ? ui::mib(g.mem_used) + ui::dim(" of " + ui::mib(g.mem_total)) : QString("–"));
			t[2]->setText(g.power < 0 ? QString("–")
			                          : ui::fmt(g.power, " W", 0) + (g.power_limit > 0 ? ui::dim(QString(" of %1 W").arg(g.power_limit, 0, 'f', 0)) : QString()));
			t[3]->setText(ui::fmt(g.temp, " °C", 0));
			t[4]->setText(ui::fmt(g.fan, " %", 0));
			t[5]->setText(ui::fmt(g.clock, " MHz", 0));
			units[i].card->aside->setText(ui::badge(ui::heat(g.temp, 80, 88), "Normal"));
		}
		std::vector<PulseGpuProc> list(s.gpuprocs, s.gpuprocs + s.ngpuproc);
		std::sort(list.begin(), list.end(), [](const PulseGpuProc& a, const PulseGpuProc& b) {
			double x = std::round(a.busy), y = std::round(b.busy); // Whole percent keeps rows from swapping constantly.
			if (x != y)
				return x > y;
			return a.mib != b.mib ? a.mib > b.mib : a.pid < b.pid;
		});
		table->setRowCount(int(list.size()));
		for (int r = 0; r < int(list.size()); r++) {
			QString name;
			for (int i = 0; i < s.np; i++)
				if (s.procs[i].pid == list[r].pid)
					name = QString::fromUtf8(s.procs[i].name);
			if (name.isEmpty())
				name = "Not visible to this user";
			const QString cells[] = {name, QString::number(list[r].pid), QString::fromUtf8(s.gpus[list[r].gpu].name),
			                         ui::fmt(list[r].busy, " %", 0), list[r].mib < 0 ? QString("–") : ui::mib(list[r].mib)};
			for (int c = 0; c < 5; c++) {
				auto item = table->item(r, c);
				if (!item)
					table->setItem(r, c, item = new QTableWidgetItem);
				item->setText(cells[c]);
			}
		}
		bool any = !list.empty();
		table->setVisible(any);
		none->setVisible(!any);
		if (!any)
			none->setText(s.ngpu ? "No program is reported as using an adapter. Without the NVIDIA driver library, only your own "
			                       "programs can be read."
			                     : "");
	}
};
