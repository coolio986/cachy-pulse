#pragma once
// Per-core history and detail for the processor.
#include "widgets.h"

// Load of every logical CPU over time. One row per CPU, newest sample at the right.
class CoreHeat : public QWidget {
	Store& store;
	static constexpr int Gutter = 30, Key = 18;
	QRectF area() const {
		return QRectF(Gutter, 0, width() - Gutter - 2, height() - Key);
	}

public:
	explicit CoreHeat(Store& store) : store(store) {
		setMinimumHeight(200);
		setMouseTracking(true);
		setCursor(Qt::CrossCursor);
	}

protected:
	bool dragging = false;
	double anchor = 0, reach = 0;
	double moment(double x) const {
		const QRectF a = area();
		return store.t.last() - std::clamp((a.right() - x) / a.width(), 0., 1.) * store.window;
	}
	void mousePressEvent(QMouseEvent* e) override {
		if (e->button() != Qt::LeftButton || !store.t.size() || !area().contains(e->position()))
			return;
		dragging = true;
		anchor = reach = moment(e->position().x());
	}
	void mouseReleaseEvent(QMouseEvent* e) override {
		if (!dragging || e->button() != Qt::LeftButton)
			return;
		dragging = false;
		double from = std::min(anchor, reach), to = std::max(anchor, reach);
		int n = store.t.size(), best = n - 1;
		for (int i = n - 1; i >= 0; i--)
			if (std::abs(store.t.at(i) - from) < std::abs(store.t.at(best) - from))
				best = i;
		from = std::min(from, store.t.at(best));
		to = std::max(to, store.t.at(best));
		store.from = from - 0.001;
		store.to = to + 0.001;
		update();
		if (store.inspect)
			QTimer::singleShot(0, this, [this] { store.inspect(&store.cpu, 0); });
	}
	void paintEvent(QPaintEvent*) override {
		QPainter p(this);
		QFont f = font();
		f.setPixelSize(11);
		p.setFont(f);
		int rows = int(store.core.size()), n = store.t.size();
		if (!rows || !n)
			return;
		const QRectF a = area();
		double rh = a.height() / rows, now = store.t.last(), window = store.window;
		p.fillRect(a, ui::track);
		int step = rows > 48 ? 8 : rows > 16 ? 4 : rows > 8 ? 2 : 1;
		p.setPen(ui::ink3);
		for (int r = 0; r < rows; r += step)
			p.drawText(QRectF(0, a.top() + r * rh, Gutter - 6, std::max(rh, 12.)), Qt::AlignRight | Qt::AlignVCenter,
			           QString::number(r));
		// Each sample covers the span back to the one before it.
		for (int r = 0; r < rows; r++) {
			const Ring& ring = store.core[r];
			int offset = n - ring.size();
			double right = a.right();
			for (int i = n - 1; i >= 0 && i >= offset; i--) {
				double age = now - store.t.at(i);
				if (age > window)
					break;
				double before = i > 0 ? std::min(window, now - store.t.at(i - 1)) : age + 1;
				double left = std::max(a.left(), a.right() - before / window * a.width());
				if (before - age > 25)
					left = std::max(a.left(), right - a.width() / window);
				double v = ring.at(i - offset);
				if (!std::isnan(v) && right > left)
					p.fillRect(QRectF(left, a.top() + r * rh, right - left, std::max(1., rh - (rh > 5 ? 1 : 0))),
					           ui::ramp(v / 100));
				right = left;
			}
		}
		double lo = dragging ? std::min(anchor, reach) : store.from, hi = dragging ? std::max(anchor, reach) : store.to;
		if (hi > 0 && hi >= now - window && lo <= now) {
			double x0 = std::max(a.left(), a.right() - (now - lo) / window * a.width());
			double x1 = std::max(x0 + 2, std::min(a.right(), a.right() - (now - hi) / window * a.width()));
			p.setPen(QPen(ui::accent, 1));
			p.setBrush(Qt::NoBrush);
			p.drawRect(QRectF(x0, a.top(), x1 - x0, a.height() - 1));
		}
		// Key: the same ramp from idle to fully busy.
		const double kw = 120, ky = height() - 11;
		for (int i = 0; i < kw; i++)
			p.fillRect(QRectF(a.right() - kw - 42 + i, ky, 1, 8), ui::ramp(i / kw));
		p.setPen(ui::ink3);
		p.drawText(QRectF(a.right() - kw - 42 - 60, ky - 4, 54, 16), Qt::AlignRight | Qt::AlignVCenter, "idle");
		p.drawText(QRectF(a.right() - 38, ky - 4, 40, 16), Qt::AlignLeft | Qt::AlignVCenter, "100 %");
		p.drawText(QRectF(a.left(), ky - 4, 200, 16), Qt::AlignLeft | Qt::AlignVCenter,
		           window >= 60 ? QString("%1 min ago").arg(int(window / 60)) : QString("%1 s ago").arg(int(window)));
	}
	void mouseMoveEvent(QMouseEvent* e) override {
		if (dragging) {
			reach = moment(e->position().x());
			update();
		}
		const QRectF a = area();
		int rows = int(store.core.size()), n = store.t.size();
		if (!rows || !n || !a.contains(e->position()))
			return QToolTip::hideText();
		int r = std::min(rows - 1, int((e->position().y() - a.top()) / (a.height() / rows)));
		double want = store.t.last() - (a.right() - e->position().x()) / a.width() * store.window;
		int best = n - 1;
		for (int i = n - 1; i >= 0 && store.t.at(i) >= want; i--)
			best = i;
		const Ring& ring = store.core[r];
		int j = best - (n - ring.size());
		if (j < 0)
			return QToolTip::hideText();
		QToolTip::showText(e->globalPosition().toPoint() + QPoint(12, 10),
		                   QString("<b>CPU %1</b> &nbsp;%2<br>%3 % busy")
		                       .arg(r)
		                       .arg(QDateTime::fromMSecsSinceEpoch(qint64(store.t.at(best) * 1000)).toString("HH:mm:ss"))
		                       .arg(ring.at(j), 0, 'f', 0),
		                   this);
	}
};

// Present load and clock of every logical CPU as labelled bars.
class CoreBars : public QWidget {
	const Pulse& data;

public:
	explicit CoreBars(const Pulse& data) : data(data) {
		setMinimumWidth(300);
	}
	QSize sizeHint() const override {
		return QSize(340, 22 * ((data.threads + 1) / 2));
	}

protected:
	void paintEvent(QPaintEvent*) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		QFont f = font();
		f.setPixelSize(11);
		p.setFont(f);
		int n = data.threads, columns = n > 40 || width() >= 520 ? 2 : 1, half = (n + columns - 1) / columns;
		if (!n)
			return;
		double rh = std::min(26., height() / double(half)), cw = width() / double(columns);
		for (int i = 0; i < n; i++) {
			double x = (i / half) * cw, y = (i % half) * rh, u = data.busy[i + 1];
			QRectF bar(x + 26, y + rh / 2 - 4, cw - 26 - 118, 8);
			p.setPen(ui::ink3);
			p.drawText(QRectF(x, y, 20, rh), Qt::AlignRight | Qt::AlignVCenter, QString::number(i));
			p.setPen(Qt::NoPen);
			p.setBrush(ui::track);
			p.drawRoundedRect(bar, 4, 4);
			if (u > 0.5) {
				p.setBrush(ui::blue);
				p.drawRoundedRect(QRectF(bar.left(), bar.top(), std::max(8., bar.width() * u / 100), 8), 4, 4);
			}
			p.setPen(ui::ink);
			p.drawText(QRectF(bar.right() + 6, y, 38, rh), Qt::AlignRight | Qt::AlignVCenter,
			           QString::number(qRound(u)) + " %");
			p.setPen(ui::ink2);
			p.drawText(QRectF(bar.right() + 46, y, 62, rh), Qt::AlignRight | Qt::AlignVCenter,
			           QString::number(data.mhz[i + 1] / 1000, 'f', 2) + " GHz");
		}
	}
};

class Processor : public Page {
	QLabel *splitKey, *clockKey, *tempKey;
	Card* heat;

public:
	explicit Processor(Machine& pc) : Page(pc) {
		setObjectName("page");
		auto grid = new QGridLayout(this);
		grid->setContentsMargins(0, 0, 0, 0);
		grid->setSpacing(12);
		heat = new Card("Core activity");
		heat->body->addWidget(new CoreHeat(store), 1);
		grid->addWidget(heat, 0, 0, 1, 3);
		auto now = new Card("Each logical CPU now");
		now->aside->setText("busy and clock");
		now->body->addWidget(new CoreBars(data), 1);
		grid->addWidget(now, 0, 3, 2, 2);

		auto split = new Card("Where the time goes");
		split->body->addWidget(splitKey = value(nullptr, Qt::AlignLeft));
		splitKey->setWordWrap(true);
		auto splitPlot = Plot::percent(store, 90)->select();
		split->body->addWidget(
		    splitPlot->add(store.user, ui::blue, "Programs")->add(store.system, ui::orange, "Kernel")->add(store.iowait, ui::aqua, "Waiting for I/O"), 1);
		grid->addWidget(split, 1, 0);

		auto clock = new Card("Clock speed");
		clock->body->addWidget(clockKey = value(nullptr, Qt::AlignLeft));
		clockKey->setWordWrap(true);
		auto clockPlot = new Plot(store, Plot::Auto, 1, [](double v) { return ui::num(v, 2) + " GHz"; }, 90);
		clockPlot->tick = [](double v) { return ui::num(v, 1) + " GHz"; };
		clock->body->addWidget(clockPlot->add(store.ghz, ui::blue, "Average")->add(store.ghzMax, ui::orange, "Fastest CPU"), 1);
		grid->addWidget(clock, 1, 1);

		auto temp = new Card("Temperature");
		temp->body->addWidget(tempKey = value(nullptr, Qt::AlignLeft));
		tempKey->setWordWrap(true);
		auto tempPlot = Plot::celsius(store, 90);
		tempPlot->select()->add(store.cpuTemp, ui::blue, "Control");
		if (data.temps[1] >= 0)
			tempPlot->add(store.ccd1, ui::orange, "CCD 1");
		if (data.temps[2] >= 0)
			tempPlot->add(store.ccd2, ui::aqua, "CCD 2");
		temp->body->addWidget(tempPlot, 1);
		grid->addWidget(temp, 1, 2);

		for (int c = 0; c < 3; c++)
			grid->setColumnStretch(c, 4);
		grid->setColumnStretch(3, 3);
		grid->setColumnStretch(4, 3);
		grid->setRowStretch(0, 3);
		grid->setRowStretch(1, 2);
	}
	static QString key(const QColor& c, const QString& name, const QString& v) {
		auto joined = [](QString text) { return text.replace(' ', "&nbsp;"); }; // Keep a name and its value on one line.
		return QString("%1&nbsp;%2&nbsp;<b>%3</b> &nbsp; ").arg(ui::swatch(c), ui::dim(joined(name)), joined(v));
	}
	void refresh() {
		const Pulse& s = data;
		heat->aside->setText((s.cpu_watts >= 0 ? QString("package %1 W &nbsp;·&nbsp; ").arg(s.cpu_watts, 0, 'f', 0) : QString()) +
		                     QString("load %1 &nbsp;·&nbsp; %2 runnable").arg(s.load).arg(s.running));
		splitKey->setText(key(ui::blue, "Programs", ui::fmt(s.split[0], " %")) + key(ui::orange, "Kernel", ui::fmt(s.split[1], " %")) +
		                  key(ui::aqua, "Waiting for I/O", ui::fmt(s.split[2], " %")));
		clockKey->setText(key(ui::blue, "Average", ui::fmt(s.ghz, " GHz", 2)) + key(ui::orange, "Fastest CPU", ui::fmt(s.ghz_max, " GHz", 2)));
		QString temps = key(ui::blue, "Control", ui::fmt(s.temps[0], " °C"));
		if (s.temps[1] >= 0)
			temps += key(ui::orange, "CCD 1", ui::fmt(s.temps[1], " °C"));
		if (s.temps[2] >= 0)
			temps += key(ui::aqua, "CCD 2", ui::fmt(s.temps[2], " °C"));
		tempKey->setText(temps);
	}
};
