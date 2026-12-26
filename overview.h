#pragma once
// Whole-system summary: temperature, load, memory, graphics, traffic, stalls and the busiest programs.
#include "widgets.h"

class Overview : public Page {
	struct GpuCard {
		Card* card;
		QLabel *hero, *memory, *detail;
		Meter* bar;
	};
	QLabel *tempHero, *tempFoot, *cpuHero, *cpuFoot, *memHero, *memKey, *swapText, *netKey, *diskKey, *coreFoot,
	    *top;
	Card *tempCard, *cpuCard, *memCard, *diskCard;
	Meter *memBar, *swapBar, *stallBar[3];
	QLabel *stallText[3], *stallWhy;
	std::vector<GpuCard> gpus;
	const QColor cacheTone{"#4d5b70"};

	static QLabel* heroLabel() {
		auto l = label("", "hero");
		l->setTextFormat(Qt::RichText);
		return l;
	}
	static QLabel* foot() {
		auto l = label("", "dim");
		l->setTextFormat(Qt::RichText);
		return l;
	}

public:
	std::function<void()> showProcesses, showPressure;

	explicit Overview(Machine& pc) : Page(pc) {
		setObjectName("page");
		auto grid = new QGridLayout(this);
		grid->setContentsMargins(0, 0, 0, 0);
		grid->setSpacing(12);
		for (int c = 0; c < 12; c++)
			grid->setColumnStretch(c, 1);
		grid->setRowStretch(0, 5);
		grid->setRowStretch(1, 5);
		grid->setRowStretch(2, 4);

		tempCard = new Card("CPU temperature");
		tempCard->body->addWidget(tempHero = heroLabel());
		tempCard->body->addWidget(Plot::celsius(store)->select()->add(store.cpuTemp, ui::orange, "CPU"), 1);
		tempCard->body->addWidget(tempFoot = foot());
		grid->addWidget(tempCard, 0, 0, 1, 4);

		cpuCard = new Card("CPU utilization");
		cpuCard->body->addWidget(cpuHero = heroLabel());
		cpuCard->body->addWidget(Plot::percent(store)->select()->add(store.cpu, ui::blue, "All CPUs"), 1);
		cpuCard->body->addWidget(cpuFoot = foot());
		grid->addWidget(cpuCard, 0, 4, 1, 4);

		memCard = new Card("Memory");
		memCard->body->addWidget(memHero = heroLabel());
		auto memPlot = new Plot(store, Plot::Fixed, std::max(1., data.ram), [](double v) { return ui::gib(v); });
		memPlot->select();
		memCard->body->addWidget(memPlot->add(store.memory, ui::violet, "In use"), 1);
		memCard->body->addWidget(memBar = new Meter);
		memCard->body->addWidget(memKey = foot());
		memCard->body->addWidget(swapBar = new Meter(6));
		memCard->body->addWidget(swapText = foot());
		grid->addWidget(memCard, 0, 8, 1, 4);

		auto cores = new Card("Logical CPUs");
		cores->aside->setText(QString("%1 threads, percent busy").arg(data.threads));
		cores->body->addWidget(new CoreGrid(data), 1);
		cores->body->addWidget(coreFoot = foot());
		int count = std::min(2, data.ngpu), coreSpan = count == 2 ? 4 : count ? 6 : 12;
		grid->addWidget(cores, 1, 0, 1, coreSpan);
		for (int i = 0; i < count; i++) {
			GpuCard g;
			g.card = new Card(QString("GPU · %1").arg(data.gpus[i].name));
			g.card->body->addWidget(g.hero = heroLabel());
			g.card->body->addWidget(Plot::percent(store, 56)->select()->add(store.gpu[i].busy, ui::aqua, "Utilization"), 1);
			g.card->body->addWidget(g.bar = new Meter);
			g.card->body->addWidget(g.memory = foot());
			g.card->body->addWidget(g.detail = foot());
			gpus.push_back(g);
			int span = (12 - coreSpan) / count;
			grid->addWidget(g.card, 1, coreSpan + i * span, 1, span);
		}

		auto net = new Card("Network");
		net->body->addWidget(netKey = foot());
		auto netPlot = Plot::rates(store, 56);
		net->body->addWidget(netPlot->add(store.rx, ui::blue, "Down")->add(store.tx, ui::orange, "Up"), 1);
		grid->addWidget(net, 2, 0, 1, 3);

		diskCard = new Card("Disk");
		diskCard->body->addWidget(diskKey = foot());
		auto diskPlot = Plot::rates(store, 56);
		diskCard->body->addWidget(diskPlot->add(store.rd, ui::blue, "Read")->add(store.wr, ui::orange, "Write"), 1);
		grid->addWidget(diskCard, 2, 3, 1, 3);

		auto stalls = new Card("Pressure");
		stalls->aside->setText("time stalled, 10 s");
		auto rows = new QGridLayout;
		rows->setVerticalSpacing(12);
		rows->setHorizontalSpacing(10);
		for (int i = 0; i < 3; i++) {
			rows->addWidget(label(QStringList{"CPU", "Memory", "I/O"}[i]), i, 0);
			rows->addWidget(stallBar[i] = new Meter, i, 1);
			rows->addWidget(stallText[i] = value(), i, 2);
			stallText[i]->setMinimumWidth(96);
		}
		rows->setColumnStretch(1, 1);
		stalls->body->addStretch();
		stalls->body->addLayout(rows);
		stalls->body->addWidget(stallWhy = label("", "dim"));
		stallWhy->setWordWrap(true);
		stalls->body->addStretch();
		auto why = new QPushButton("What is waiting");
		why->setCursor(Qt::PointingHandCursor);
		why->setStyleSheet("padding:2px 10px;font-size:12px;");
		QObject::connect(why, &QPushButton::clicked, [this] {
			if (showPressure)
				showPressure();
		});
		stalls->body->addWidget(why, 0, Qt::AlignRight);
		grid->addWidget(stalls, 2, 6, 1, 3);

		auto busy = new Card("Busiest programs");
		auto more = new QPushButton("All processes");
		more->setCursor(Qt::PointingHandCursor);
		more->setStyleSheet("padding:2px 10px;font-size:12px;");
		QObject::connect(more, &QPushButton::clicked, [this] {
			if (showProcesses)
				showProcesses();
		});
		static_cast<QHBoxLayout*>(busy->body->itemAt(0)->layout())->addWidget(more);
		busy->body->addWidget(top = label());
		top->setTextFormat(Qt::RichText);
		top->setAlignment(Qt::AlignTop);
		busy->body->addStretch();
		grid->addWidget(busy, 2, 9, 1, 3);
	}

	void refresh() {
		const Pulse& s = data;
		tempHero->setText(ui::hero(ui::num(s.temps[0]), "°C"));
		tempCard->aside->setText(ui::badge(ui::heat(s.temps[0], 85, 93)) + "&nbsp;&nbsp;Peak " + ui::fmt(s.peak, " °C"));
		QString chiplets;
		if (s.temps[1] >= 0)
			chiplets = "CCD 1 &nbsp;" + ui::fmt(s.temps[1], " °C");
		if (s.temps[2] >= 0)
			chiplets += " &nbsp;·&nbsp; CCD 2 &nbsp;" + ui::fmt(s.temps[2], " °C");
		if (s.dimm >= 0)
			chiplets += QString(chiplets.isEmpty() ? "" : " &nbsp;·&nbsp; ") + "Memory modules &nbsp;" +
			            ui::fmt(s.dimm, " °C");
		tempFoot->setText(chiplets);

		cpuHero->setText(ui::hero(ui::num(s.busy[0]), "%"));
		cpuCard->aside->setText((s.cpu_watts >= 0 ? ui::fmt(s.cpu_watts, " W", 0) + " &nbsp;·&nbsp; " : QString()) +
		                        QString("%1 GHz average, %2 peak").arg(s.ghz, 0, 'f', 2).arg(s.ghz_max, 0, 'f', 2));
		cpuFoot->setText(QString("Load &nbsp;%1 &nbsp;·&nbsp; %2 runnable of %3 tasks").arg(s.load).arg(s.running).arg(s.tasks));

		memHero->setText(ui::hero(ui::num(s.used), QString("of %1 GiB").arg(s.ram, 0, 'f', 1)));
		memCard->aside->setText(s.ram > 0 ? QString("%1 % in use").arg(100 * s.used / s.ram, 0, 'f', 0) : "");
		double cache = std::max(0., s.ram - s.used - s.memfree);
		memBar->set({{s.used, ui::violet}, {cache, cacheTone}}, s.ram);
		memKey->setText(QString("%1 In use %2 &nbsp; %3 Cache %4 &nbsp; %5 Free %6")
		                    .arg(ui::swatch(ui::violet), ui::gib(s.used), ui::swatch(cacheTone), ui::gib(cache),
		                         ui::swatch(ui::track), ui::gib(s.memfree)));
		swapBar->set(s.swused, s.swap, ui::yellow);
		QString swap = s.swap > 0 ? QString("%1 Swap %2 of %3").arg(ui::swatch(ui::yellow), ui::num(s.swused), ui::gib(s.swap))
		                          : QString("No swap");
		if (s.zram_used > 0.01)
			swap += QString(" &nbsp;·&nbsp; compressed %1× in RAM").arg(s.zram_data / s.zram_used, 0, 'f', 1);
		swapText->setText(swap);

		int hot = 1;
		for (int i = 2; i <= s.threads; i++)
			if (s.busy[i] > s.busy[hot])
				hot = i;
		if (s.threads)
			coreFoot->setText(QString("Busiest: CPU %1 at %2 %, %3 GHz")
			                      .arg(hot - 1)
			                      .arg(s.busy[hot], 0, 'f', 0)
			                      .arg(s.mhz[hot] / 1000, 0, 'f', 2));

		for (size_t i = 0; i < gpus.size(); i++) {
			const PulseGpu& g = s.gpus[i];
			GpuCard& c = gpus[i];
			c.hero->setText(ui::hero(ui::num(g.busy, 0), "%"));
			c.card->aside->setText(ui::badge(ui::heat(g.temp, 80, 88)) + "&nbsp;&nbsp;" + ui::fmt(g.temp, " °C", 0));
			c.bar->set(g.mem_used, g.mem_total, ui::violet);
			c.bar->setVisible(g.mem_total > 0);
			c.memory->setText(g.mem_total > 0 ? QString("%1 Video memory %2 of %3")
			                                        .arg(ui::swatch(ui::violet), ui::mib(g.mem_used), ui::mib(g.mem_total))
			                                  : QString("Video memory not reported"));
			QStringList parts;
			if (g.power >= 0)
				parts << (g.power_limit > 0 ? QString("%1 of %2 W").arg(g.power, 0, 'f', 0).arg(g.power_limit, 0, 'f', 0)
				                            : ui::fmt(g.power, " W", 0));
			if (g.fan >= 0)
				parts << "Fan " + ui::fmt(g.fan, " %", 0);
			if (g.clock >= 0)
				parts << ui::fmt(g.clock, " MHz", 0);
			c.detail->setText(parts.join(" &nbsp;·&nbsp; "));
		}

		netKey->setText(QString("%1 Down <span style='color:%5'><b>%2</b></span> &nbsp; %3 Up <span style='color:%5'><b>%4</b></span>")
		                    .arg(ui::swatch(ui::blue), ui::rate(s.rates[0]), ui::swatch(ui::orange), ui::rate(s.rates[1]),
		                         ui::hex(ui::ink)));
		diskKey->setText(QString("%1 Read <span style='color:%5'><b>%2</b></span> &nbsp; %3 Write <span style='color:%5'><b>%4</b></span>")
		                     .arg(ui::swatch(ui::blue), ui::rate(s.rates[2]), ui::swatch(ui::orange), ui::rate(s.rates[3]),
		                          ui::hex(ui::ink)));
		double busiest = 0;
		for (int i = 0; i < s.ndisk; i++)
			busiest = std::max(busiest, s.disks[i].busy);
		diskCard->aside->setText(s.ndisk ? QString("%1 % busy").arg(busiest, 0, 'f', 0) : "");

		int worst = std::max_element(s.pressure, s.pressure + 3) - s.pressure;
		char cause[900] = "";
		if (s.pressure[worst] >= 10)
			pulse_cause(&data, worst, cause, sizeof cause);
		QString text = QString::fromUtf8(cause);
		stallWhy->setToolTip(text);
		stallWhy->setText(text.section(" Running:", 0, 0).section(" Other programs", 0, 0));
		stallWhy->setVisible(!text.isEmpty());
		for (int i = 0; i < 3; i++) {
			double v = s.pressure[i];
			ui::Level level = ui::heat(v, 10, 40);
			stallBar[i]->set(v, 100, ui::blue);
			stallText[i]->setText(ui::badge(level) + (level ? "&nbsp; " : "") + ui::fmt(v, " %"));
		}

		std::vector<const PulseProc*> order;
		for (int i = 0; i < s.np; i++)
			order.push_back(&s.procs[i]);
		size_t keep = std::min<size_t>(5, order.size());
		std::partial_sort(order.begin(), order.begin() + keep, order.end(), [](const PulseProc* a, const PulseProc* b) {
			return a->pct != b->pct ? a->pct > b->pct : a->mib > b->mib;
		});
		QString table = "<table width='100%' cellspacing='0' cellpadding='3'>";
		for (size_t i = 0; i < keep; i++)
			table += QString("<tr><td>%1</td><td align='right'><b>%2 %</b></td><td align='right' style='color:%4'>%3</td></tr>")
			             .arg(QString::fromUtf8(order[i]->name).toHtmlEscaped())
			             .arg(order[i]->pct, 0, 'f', 0)
			             .arg(ui::mib(order[i]->mib), ui::hex(ui::ink2));
		top->setText(table + "</table>");
	}
};
