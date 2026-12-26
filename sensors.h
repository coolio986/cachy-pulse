#pragma once
// Every hardware sensor with its session range, driver limits and a trend.
#include "widgets.h"

class Sensors : public Page {
	enum Column { Name, Now, Low, High, Limit, Trend, Count };

	// Trend of one sensor across the shared time window, scaled to its own range.
	class Spark final : public QStyledItemDelegate {
		const Store& store;

	public:
		Spark(const Store& store, QObject* parent) : QStyledItemDelegate(parent), store(store) {}
		void paint(QPainter* p, const QStyleOptionViewItem& o, const QModelIndex& idx) const override {
			QStyledItemDelegate::paint(p, o, idx);
			bool ok = false;
			int sensor = idx.data(Qt::UserRole).toInt(&ok);
			if (!ok || sensor < 0 || sensor >= int(store.sensor.size()))
				return;
			const Ring& ring = store.sensor[sensor];
			int n = store.t.size(), offset = n - ring.size();
			if (n < 2)
				return;
			double now = store.t.last(), low = 1e300, high = -1e300;
			int first = n;
			while (first > 0 && now - store.t.at(first - 1) <= store.window)
				first--;
			for (int i = std::max(first, offset); i < n; i++) {
				double v = ring.at(i - offset);
				if (std::isnan(v))
					continue;
				low = std::min(low, v);
				high = std::max(high, v);
			}
			if (high < low)
				return;
			double pad = std::max((high - low) * 0.15, std::abs(high) * 0.01 + 1e-9);
			low -= pad;
			high += pad;
			QRectF a = QRectF(o.rect).adjusted(8, 6, -12, -6);
			QPolygonF line;
			for (int i = std::max(first, offset); i < n; i++) {
				double v = ring.at(i - offset);
				if (std::isnan(v))
					continue;
				QPointF pt(a.right() - (now - store.t.at(i)) / store.window * a.width(),
				           a.bottom() - (v - low) / (high - low) * a.height());
				if (!line.isEmpty() && std::floor(line.last().x()) == std::floor(pt.x()))
					line.last() = pt;
				else
					line << pt;
			}
			p->save();
			p->setRenderHint(QPainter::Antialiasing);
			p->setClipRect(o.rect);
			p->setPen(QPen(ui::blue, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
			p->drawPolyline(line);
			p->restore();
		}
	};

	QTableWidget* table = new QTableWidget(0, Count);
	Card* chart;
	Plot* plot;
	std::vector<int> rowOf; // Table row of each sensor.
	int selected = -1;

	static QString unit(char kind) {
		switch (kind) {
		case 't': return " °C";
		case 'f': return " RPM";
		case 'v': return " V";
		case 'p': return " W";
		case 'c': return " A";
		case 'q': return " MHz";
		default: return " %";
		}
	}
	static int digits(char kind) {
		return kind == 'v' ? 3 : kind == 'c' ? 2 : kind == 't' || kind == 'p' ? 1 : 0;
	}
	static QString text(const PulseSensor& s, double v) {
		return ui::fmt(v, unit(s.kind), digits(s.kind));
	}
	static ui::Level level(const PulseSensor& s) {
		if (s.kind != 't' || s.value < 0)
			return ui::Fine;
		return s.crit > 0 && s.value >= s.crit ? ui::Hot : s.warn > 0 && s.value >= s.warn ? ui::Warn : ui::Fine;
	}
	void choose(int sensor) {
		if (sensor < 0 || sensor >= data.nsensor || sensor >= int(store.sensor.size()))
			return;
		selected = sensor;
		const PulseSensor& s = data.sensors[sensor];
		const char kind = s.kind;
		plot->clear();
		plot->scale = kind == 't' || kind == '%' ? Plot::Fixed : Plot::Auto;
		plot->top = kind == 't' || kind == '%' ? 100 : kind == 'v' ? 0.5 : 1;
		plot->format = [kind](double v) { return ui::num(v, digits(kind)) + unit(kind); };
		plot->add(store.sensor[sensor], ui::blue, s.label);
		chart->title->setText(QString("%1 · %2").arg(QString(s.chip), QString(s.label)));
		refresh();
	}

public:
	explicit Sensors(Machine& pc) : Page(pc) {
		setObjectName("page");
		auto layout = new QVBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(12);
		chart = new Card("Select a sensor");
		plot = Plot::celsius(store, 150);
		chart->body->addWidget(plot, 1);
		layout->addWidget(chart, 2);

		auto frame = new QFrame;
		frame->setObjectName("card");
		auto inner = new QVBoxLayout(frame);
		inner->setContentsMargins(6, 6, 6, 6);
		inner->addWidget(table);
		layout->addWidget(frame, 5);
		table->setHorizontalHeaderLabels({"Sensor", "Now", "Lowest", "Highest", "Driver limit", "Trend"});
		table->verticalHeader()->hide();
		table->verticalHeader()->setDefaultSectionSize(30);
		table->setShowGrid(false);
		table->setEditTriggers(QAbstractItemView::NoEditTriggers);
		table->setSelectionBehavior(QAbstractItemView::SelectRows);
		table->setSelectionMode(QAbstractItemView::SingleSelection);
		table->setItemDelegateForColumn(Trend, new Spark(store, table));
		auto header = table->horizontalHeader();
		header->setSectionResizeMode(Name, QHeaderView::Stretch);
		header->setSectionResizeMode(Trend, QHeaderView::Stretch);
		header->setDefaultAlignment(Qt::AlignRight | Qt::AlignVCenter);
		for (int c = Now; c <= Limit; c++)
			table->setColumnWidth(c, c == Limit ? 170 : 120);
		table->horizontalHeaderItem(Name)->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
		table->horizontalHeaderItem(Trend)->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);

		const Pulse& s = data;
		rowOf.assign(s.nsensor, -1);
		QString chip;
		for (int i = 0; i < s.nsensor; i++) {
			if (chip != s.sensors[i].chip) {
				chip = s.sensors[i].chip;
				int row = table->rowCount();
				table->insertRow(row);
				auto head = new QTableWidgetItem(chip);
				QFont f = font();
				f.setWeight(QFont::DemiBold);
				head->setFont(f);
				head->setForeground(ui::ink);
				head->setFlags(Qt::ItemIsEnabled);
				table->setItem(row, 0, head);
				table->setSpan(row, 0, 1, Count);
				table->setRowHeight(row, 34);
			}
			int row = table->rowCount();
			table->insertRow(row);
			rowOf[i] = row;
			for (int c = 0; c < Count; c++) {
				auto item = new QTableWidgetItem(c ? QString() : QString("    ") + s.sensors[i].label);
				item->setTextAlignment(Qt::AlignVCenter | (c ? Qt::AlignRight : Qt::AlignLeft));
				item->setData(Qt::UserRole, i);
				if (c == Low || c == High || c == Limit)
					item->setForeground(ui::ink2);
				table->setItem(row, c, item);
			}
		}
		connect(table, &QTableWidget::currentCellChanged, this, [this](int row) {
			auto item = table->item(row, Now);
			if (item && rowOf.size() && table->columnSpan(row, 0) == 1)
				choose(item->data(Qt::UserRole).toInt());
		});
		if (s.nsensor)
			table->setCurrentCell(rowOf[0], 0);
		else
			chart->title->setText("No hardware sensors were found");
	}
	void refresh() {
		const Pulse& s = data;
		for (int i = 0; i < s.nsensor && i < int(rowOf.size()); i++) {
			const PulseSensor& x = s.sensors[i];
			int row = rowOf[i];
			ui::Level state = level(x);
			auto now = table->item(row, Now);
			now->setText((state ? QString("▲ ") : QString()) + text(x, x.value));
			now->setForeground(state == ui::Hot ? ui::critical : state == ui::Warn ? ui::warning : ui::ink);
			now->setToolTip(state == ui::Hot ? "At or above the critical limit" : state == ui::Warn ? "At or above the driver's high limit" : "");
			table->item(row, Low)->setText(text(x, x.low));
			table->item(row, High)->setText(text(x, x.high));
			QStringList limits;
			if (x.warn > 0)
				limits << "high " + ui::num(x.warn, 0);
			if (x.crit > 0)
				limits << "critical " + ui::num(x.crit, 0);
			table->item(row, Limit)->setText(limits.isEmpty() ? QString() : limits.join(", ") + " °C");
		}
		if (selected >= 0 && selected < s.nsensor) {
			const PulseSensor& x = s.sensors[selected];
			chart->aside->setText(QString("%1&nbsp;&nbsp;now <b style='color:%5'>%2</b> &nbsp;·&nbsp; lowest %3 &nbsp;·&nbsp; highest %4")
			                          .arg(ui::badge(level(x)), text(x, x.value), text(x, x.low), text(x, x.high), ui::hex(ui::ink)));
		}
		table->viewport()->update();
		plot->update();
	}
};
