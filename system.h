#pragma once
// Filesystems, physical disks and network interfaces.
#include "widgets.h"

class System : public Page {
	struct Space {
		QLabel *name, *text;
		Meter* bar;
	};
	struct Flow {
		QLabel *name, *key;
	};
	Card *spaceCard, *diskCard, *netCard;
	QGridLayout* spaceGrid;
	QVBoxLayout *diskBox, *netBox;
	std::vector<Space> spaces;
	std::vector<Flow> disks, nets;

	static void empty(QLayout* layout) {
		while (auto item = layout->takeAt(0)) {
			if (item->widget())
				delete item->widget();
			else if (item->layout())
				empty(item->layout());
			delete item;
		}
	}
	static QLabel* rich() {
		auto l = label();
		l->setTextFormat(Qt::RichText);
		return l;
	}
	// One block per device: a heading, a legend with present values and a two-series plot.
	Flow flow(QVBoxLayout* box, std::array<Ring, 2>& rings, const char* in, const char* out) {
		Flow f{rich(), rich()};
		box->addWidget(f.name);
		box->addWidget(f.key);
		auto plot = Plot::rates(store, 70);
		plot->setMaximumHeight(230);
		box->addWidget(plot->add(rings[0], ui::blue, in)->add(rings[1], ui::orange, out), 1);
		box->addSpacing(6);
		return f;
	}
	void build() {
		const Pulse& s = data;
		if (int(spaces.size()) != s.nmount) {
			empty(spaceGrid);
			spaces.clear();
			for (int i = 0; i < s.nmount; i++) {
				Space row{rich(), value(), new Meter(8)};
				row.text->setMinimumWidth(330);
				spaceGrid->addWidget(row.name, i, 0);
				spaceGrid->addWidget(row.bar, i, 1);
				spaceGrid->addWidget(row.text, i, 2);
				spaces.push_back(row);
			}
			spaceGrid->setColumnStretch(0, 2);
			spaceGrid->setColumnStretch(1, 3);
		}
		if (int(disks.size()) != s.ndisk && int(store.disk.size()) >= s.ndisk) {
			empty(diskBox);
			disks.clear();
			for (int i = 0; i < s.ndisk; i++)
				disks.push_back(flow(diskBox, store.disk[i], "Read", "Write"));
			if (!s.ndisk)
				diskBox->addWidget(label("No physical disk found", "dim"));
			diskBox->addStretch();
		}
		if (int(nets.size()) != s.nnet && int(store.net.size()) >= s.nnet) {
			empty(netBox);
			nets.clear();
			for (int i = 0; i < s.nnet; i++)
				nets.push_back(flow(netBox, store.net[i], "Down", "Up"));
			if (!s.nnet)
				netBox->addWidget(label("No network interface found", "dim"));
			netBox->addStretch();
		}
	}
	static QString pair(const char* a, double x, const char* b, double y) {
		return QString("%1 %2 <b>%3</b> &nbsp; %4 %5 <b>%6</b>")
		    .arg(ui::swatch(ui::blue), ui::dim(a), ui::rate(x), ui::swatch(ui::orange), ui::dim(b), ui::rate(y));
	}

public:
	explicit System(Machine& pc) : Page(pc) {
		setObjectName("page");
		auto grid = new QGridLayout(this);
		grid->setContentsMargins(0, 0, 0, 0);
		grid->setSpacing(12);
		spaceCard = new Card("Filesystems");
		spaceGrid = new QGridLayout;
		spaceGrid->setHorizontalSpacing(18);
		spaceGrid->setVerticalSpacing(10);
		spaceCard->body->addLayout(spaceGrid);
		grid->addWidget(spaceCard, 0, 0, 1, 2);
		diskCard = new Card("Disks");
		diskCard->body->addLayout(diskBox = new QVBoxLayout, 1);
		grid->addWidget(diskCard, 1, 0);
		netCard = new Card("Network interfaces");
		netCard->body->addLayout(netBox = new QVBoxLayout, 1);
		grid->addWidget(netCard, 1, 1);
		grid->setRowStretch(1, 1);
		grid->setColumnStretch(0, 1);
		grid->setColumnStretch(1, 1);
	}
	void refresh() {
		build();
		const Pulse& s = data;
		for (int i = 0; i < s.nmount && i < int(spaces.size()); i++) {
			const PulseMount& m = s.mounts[i];
			double used = m.total - m.free, share = m.total > 0 ? 100 * used / m.total : 0;
			spaces[i].name->setText(QString("<b>%1</b> &nbsp;%2").arg(QString::fromUtf8(m.path).toHtmlEscaped(), ui::dim(QString("%1, %2").arg(QString(m.dev), QString(m.fs)))));
			spaces[i].bar->set(used, m.total, ui::blue);
			spaces[i].text->setText(QString("%1%2 of %3 used &nbsp;·&nbsp; <b>%4</b> free")
			                            .arg(share >= 90 ? ui::badge(share >= 97 ? ui::Hot : ui::Warn) + "&nbsp; " : QString(), ui::num(used),
			                                 ui::gib(m.total), ui::gib(m.free)));
		}
		spaceCard->aside->setText(QString("%1 mounted").arg(s.nmount));
		for (int i = 0; i < s.ndisk && i < int(disks.size()); i++) {
			const PulseDisk& d = s.disks[i];
			disks[i].name->setText(QString("<b>%1</b> &nbsp;%2").arg(QString(d.name), ui::dim(QString("%1%2").arg(d.model[0] ? QString(d.model) + ", " : QString(), ui::gib(d.size, 0)))));
			disks[i].key->setText(pair("Read", d.rd, "Write", d.wr) + ui::dim(QString(" &nbsp;·&nbsp; busy %1 % of the time").arg(d.busy, 0, 'f', 0)));
		}
		for (int i = 0; i < s.nnet && i < int(nets.size()); i++) {
			const PulseNet& n = s.nets[i];
			QStringList about;
			about << (n.up ? "connected" : "down");
			if (n.addr[0])
				about << n.addr;
			if (n.speed > 0)
				about << QString("%1 Mb/s link").arg(n.speed);
			nets[i].name->setText(QString("<b>%1</b> &nbsp;%2").arg(QString(n.name), ui::dim(about.join(", "))));
			nets[i].key->setText(pair("Down", n.rx, "Up", n.tx) +
			                     ui::dim(QString(" &nbsp;·&nbsp; since boot %1 down, %2 up").arg(ui::bytes(n.rx_total), ui::bytes(n.tx_total))));
		}
	}
};
