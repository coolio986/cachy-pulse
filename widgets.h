#pragma once
// Building blocks: card frame, time plot, meter bar and the per-core views.
#include "history.h"
#include "theme.h"
#include <QtWidgets>
#include <functional>

inline QLabel* label(const QString& text = "", const char* name = nullptr) {
	auto l = new QLabel(text);
	if (name)
		l->setObjectName(name);
	return l;
}

// One page of one PC.
class Page : public QWidget {
protected:
	Machine& pc;
	const Pulse& data;
	Store& store;

public:
	explicit Page(Machine& pc) : pc(pc), data(pc.data), store(pc.store) {}
};

class Card : public QFrame {
public:
	QVBoxLayout* body;
	QLabel *title, *aside;
	explicit Card(const QString& heading) {
		setObjectName("card");
		body = new QVBoxLayout(this);
		body->setContentsMargins(16, 12, 16, 14);
		body->setSpacing(8);
		auto row = new QHBoxLayout;
		title = label(heading, "cardTitle");
		aside = label("", "dim");
		aside->setTextFormat(Qt::RichText);
		row->addWidget(title);
		row->addStretch();
		row->addWidget(aside);
		body->addLayout(row);
	}
};

// Line plot over the shared time window. Hover shows the values at that moment.
class Plot : public QWidget {
public:
	enum Scale { Fixed, Auto, Bytes };
	struct Series {
		const Ring* ring;
		QColor color;
		QString name;
	};
	using Format = std::function<QString(double)>;
	Store& store;
	std::vector<Series> series;
	const Ring* time = &store.t;
	Scale scale;
	double top;        // Axis maximum for Fixed, smallest maximum otherwise.
	Format format;
	Format tick;       // Axis labels. Falls back to format.
	bool fill = true;  // Shade below a lone series.
	bool axes = true;  // Tick labels.
	double hover = -1; // Pointer x, negative when away.
	double span = 0;   // Seconds shown. Zero follows the shared time window.
	bool replay = false; // The right edge is the end of a recording, not the present.
	double until = 0;    // Fixed right edge in wall clock seconds. Zero follows the present.
	bool selectable = false; // Dragging selects a period and shows what ran during it.
	const Ring* source = nullptr; // Series reported for a selection. The first one by default.
	std::function<int()> pid;     // Process this plot belongs to, if any.

	Plot(Store& store, Scale scale, double top, Format format, int height = 72)
	    : store(store), scale(scale), top(top), format(std::move(format)) {
		setMinimumHeight(height);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
		setMouseTracking(true);
	}
	Plot* add(const Ring& ring, const QColor& color, const QString& name = "") {
		series.push_back({&ring, color, name});
		return this;
	}
	Plot* select() {
		selectable = true;
		setCursor(Qt::CrossCursor);
		return this;
	}
	void clear() {
		series.clear();
	}
	static Plot* percent(Store& store, int height = 72) {
		return new Plot(store, Fixed, 100, [](double v) { return ui::num(v, 0) + " %"; }, height);
	}
	static Plot* celsius(Store& store, int height = 72) {
		auto p = new Plot(store, Fixed, 100, [](double v) { return ui::num(v, 1) + " °C"; }, height);
		p->tick = [](double v) { return ui::num(v, 0) + " °C"; };
		return p;
	}
	static Plot* rates(Store& store, int height = 72) {
		return new Plot(store, Bytes, 1024, [](double v) { return ui::rate(v); }, height);
	}

protected:
	double value(const Series& s, int i) const {
		int j = i - (time->size() - s.ring->size());
		return j < 0 || j >= s.ring->size() ? std::numeric_limits<double>::quiet_NaN() : s.ring->at(j);
	}
	static double nice(double v, bool binary) {
		const double steps[] = {1, 1.5, 2, 2.5, 3, 4, 5, 6, 8, 10}, base = binary ? 1024 : 10;
		double unit = std::pow(base, std::floor(std::log(v) / std::log(base)));
		if (binary) {
			for (double m = 1; m <= 1024; m *= 2)
				if (unit * m >= v)
					return unit * m;
			return unit * 1024;
		}
		for (double s : steps)
			if (unit * s >= v * 0.999)
				return unit * s;
		return unit * 10;
	}
	struct Frame {
		QRectF area;
		int first, count;
		double now, window, top;
	};
	Frame frame(const QFontMetrics& fm) const {
		Frame f;
		f.count = time->size();
		f.now = f.count ? time->last() : 0;
		if (until > 0) {
			while (f.count > 0 && time->at(f.count - 1) > until)
				f.count--;
			f.now = until;
		}
		f.window = span > 0 ? span : store.window;
		f.first = f.count;
		while (f.first > 0 && f.now - time->at(f.first - 1) <= f.window)
			f.first--;
		f.top = top;
		if (scale != Fixed) {
			double high = 0;
			for (const auto& s : series)
				for (int i = f.first; i < f.count; i++) {
					double v = value(s, i);
					if (v > high)
						high = v;
				}
			f.top = nice(std::max(high, top), scale == Bytes);
		}
		const Format& mark = tick ? tick : format;
		int left = axes ? std::max(fm.horizontalAdvance(mark(f.top)), fm.horizontalAdvance(mark(f.top / 2))) + 8 : 0;
		int bottom = axes && height() >= 96 ? fm.height() + 3 : 2;
		f.area = QRectF(left, 6, width() - left - 7, height() - 6 - bottom);
		return f;
	}
	QFont small() const {
		QFont f = font();
		f.setPixelSize(11);
		return f;
	}
	void paintEvent(QPaintEvent*) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		p.setFont(small());
		const Frame f = frame(p.fontMetrics());
		const QRectF a = f.area;
		if (a.width() < 10 || a.height() < 10)
			return;
		for (int j = 0; j <= 2; j++) {
			double y = std::round(a.bottom() - a.height() * j / 2) + 0.5;
			p.setPen(QPen(j ? ui::grid : ui::axis, 1));
			p.drawLine(QPointF(a.left(), y), QPointF(a.right(), y));
			if (axes && (j || a.height() > 60)) {
				p.setPen(ui::ink3);
				p.drawText(QRectF(0, y - 8, a.left() - 6, 16), Qt::AlignRight | Qt::AlignVCenter,
				           j ? (tick ? tick : format)(f.top * j / 2) : "0");
			}
		}
		if (axes && height() >= 96) {
			p.setPen(ui::ink3);
			QString from = (f.window >= 3600 ? QString("%1 h").arg(f.window / 3600, 0, 'f', f.window == 3600 ? 0 : 1)
			                : f.window >= 60 ? QString("%1 min").arg(int(f.window / 60)) : QString("%1 s").arg(int(f.window))) +
			               (replay ? " before the end" : " ago");
			QString end = replay ? "end" : "now";
			if (until > 0) {
				from = clock(f.now - f.window);
				end = clock(f.now);
			}
			if (a.width() > p.fontMetrics().horizontalAdvance(from) + 44)
				p.drawText(QRectF(a.left(), a.bottom() + 2, a.width() - 40, 15), Qt::AlignLeft | Qt::AlignVCenter, from);
			p.drawText(QRectF(a.right() - 120, a.bottom() + 2, 120, 15), Qt::AlignRight | Qt::AlignVCenter, end);
		}
		auto place = [&](int i, double v) {
			return QPointF(a.right() - (f.now - time->at(i)) / f.window * a.width(),
			               a.bottom() - std::clamp(v / f.top, 0., 1.) * a.height());
		};
		p.setClipRect(a.adjusted(-1, -6, 7, 1));
		double lo = dragging ? std::min(anchor, reach) : store.from, hi = dragging ? std::max(anchor, reach) : store.to;
		if (selectable && hi > 0 && hi >= f.now - f.window && lo <= f.now) {
			double x0 = std::max(a.left(), a.right() - (f.now - lo) / f.window * a.width());
			double x1 = std::min(a.right(), a.right() - (f.now - hi) / f.window * a.width());
			QColor tint = ui::accent;
			tint.setAlpha(38);
			p.fillRect(QRectF(x0, a.top(), std::max(2., x1 - x0), a.height()), tint);
			p.setPen(QPen(ui::accent, 1));
			p.drawLine(QPointF(x0, a.top()), QPointF(x0, a.bottom()));
			p.drawLine(QPointF(std::max(x0 + 2, x1), a.top()), QPointF(std::max(x0 + 2, x1), a.bottom()));
		}
		for (const auto& s : series) {
			// One vertex per pixel column keeps an hour of samples cheap and preserves peaks.
			std::vector<QPolygonF> runs;
			double before = 0;
			bool open = false;
			for (int i = f.first; i < f.count; i++) {
				double v = value(s, i), at = time->at(i);
				if (std::isnan(v)) {
					open = false;
					continue;
				}
				if (!open || at - before > 25)
					runs.emplace_back();
				open = true;
				before = at;
				QPointF pt = place(i, v);
				QPolygonF& run = runs.back();
				if (!run.isEmpty() && std::floor(run.last().x()) == std::floor(pt.x()) && i < f.count - 1)
					run.last().setY(std::min(run.last().y(), pt.y()));
				else
					run << pt;
			}
			for (const auto& run : runs) {
				if (fill && series.size() == 1 && run.size() > 1) {
					QPolygonF shade = run;
					shade << QPointF(run.last().x(), a.bottom()) << QPointF(run.first().x(), a.bottom());
					QLinearGradient g(0, a.top(), 0, a.bottom());
					QColor tint = s.color;
					tint.setAlpha(70);
					g.setColorAt(0, tint);
					tint.setAlpha(4);
					g.setColorAt(1, tint);
					p.setPen(Qt::NoPen);
					p.setBrush(g);
					p.drawPolygon(shade);
				}
				p.setPen(QPen(s.color, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
				p.setBrush(Qt::NoBrush);
				p.drawPolyline(run);
			}
			if (!runs.empty() && !std::isnan(value(s, f.count - 1))) {
				p.setPen(QPen(ui::surface, 2));
				p.setBrush(s.color);
				p.drawEllipse(runs.back().last(), 4.5, 4.5);
			}
		}
		int at = nearest(f);
		if (at >= 0) {
			double x = place(at, 0).x();
			p.setPen(QPen(ui::ink3, 1));
			p.drawLine(QPointF(x, a.top()), QPointF(x, a.bottom()));
			for (const auto& s : series) {
				double v = value(s, at);
				if (std::isnan(v))
					continue;
				p.setPen(QPen(ui::surface, 2));
				p.setBrush(s.color);
				p.drawEllipse(place(at, v), 4.5, 4.5);
			}
		}
	}
	bool dragging = false;
	double anchor = 0, reach = 0, pressed = 0; // Selection in progress: times and the pointer x at the start
	static QString clock(double t) {
		return QDateTime::fromMSecsSinceEpoch(qint64(t * 1000)).toString("HH:mm:ss");
	}
	double moment(const Frame& f, double x) const {
		return f.now - std::clamp((f.area.right() - x) / f.area.width(), 0., 1.) * f.window;
	}
	void mousePressEvent(QMouseEvent* e) override {
		const Frame f = frame(QFontMetrics(small()));
		if (!selectable || e->button() != Qt::LeftButton || f.first >= f.count)
			return QWidget::mousePressEvent(e);
		dragging = true;
		pressed = e->position().x();
		anchor = reach = moment(f, pressed);
		update();
	}
	void mouseReleaseEvent(QMouseEvent* e) override {
		if (!dragging || e->button() != Qt::LeftButton)
			return QWidget::mouseReleaseEvent(e);
		dragging = false;
		QToolTip::hideText();
		const Frame f = frame(QFontMetrics(small()));
		double from = std::min(anchor, reach), to = std::max(anchor, reach);
		if (std::abs(e->position().x() - pressed) < 4) { // A click picks the sample under the pointer.
			hover = pressed;
			int at = nearest(f);
			if (at < 0)
				return update();
			from = to = time->at(at);
		}
		bool any = false;
		for (int i = f.first; i < f.count; i++)
			any |= time->at(i) >= from - 0.001 && time->at(i) <= to + 0.001;
		if (!any)
			return update();
		store.from = from - 0.001;
		store.to = to + 0.001;
		update();
		if (store.inspect) {
			// The page may change underneath, so finish this event first.
			const Ring* ring = source ? source : series.empty() ? nullptr : series[0].ring;
			int process = pid ? pid() : 0;
			QTimer::singleShot(0, this, [this, ring, process] { store.inspect(ring, process); });
		}
	}
	// Index of the sample closest to the pointer, or -1.
	int nearest(const Frame& f) const {
		if (hover < 0 || f.first >= f.count || hover < f.area.left() - 4 || hover > f.area.right() + 6)
			return -1;
		double want = f.now - (f.area.right() - hover) / f.area.width() * f.window;
		int best = f.first;
		for (int i = f.first; i < f.count; i++)
			if (std::abs(time->at(i) - want) < std::abs(time->at(best) - want))
				best = i;
		return best;
	}
	void mouseMoveEvent(QMouseEvent* e) override {
		hover = e->position().x();
		const Frame f = frame(QFontMetrics(small()));
		int at = nearest(f);
		if (dragging) {
			reach = moment(f, hover);
			double lo = std::min(anchor, reach), hi = std::max(anchor, reach);
			QToolTip::showText(e->globalPosition().toPoint() + QPoint(14, 10),
			                   QString("<b>%1 to %2</b><br>%3").arg(clock(lo), clock(hi), ui::dim(ui::span(hi - lo))), this);
		} else if (at < 0) {
			QToolTip::hideText();
		} else {
			double age = f.now - time->at(at);
			QString text = QString("<b>%1</b> &nbsp;%2")
			                   .arg(QDateTime::fromMSecsSinceEpoch(qint64(time->at(at) * 1000)).toString("HH:mm:ss"),
			                        ui::dim(age < 1 ? (replay ? "last sample" : "latest") : ui::span(age) + (replay ? " before the end" : " earlier")));
			for (const auto& s : series) {
				double v = value(s, at);
				text += QString("<br>%1 %2 <b>%3</b>")
				            .arg(ui::swatch(s.color), s.name.toHtmlEscaped(), std::isnan(v) ? "–" : format(v));
			}
			if (selectable)
				text += "<br>" + ui::dim("Drag or click to see what was running");
			QToolTip::showText(e->globalPosition().toPoint() + QPoint(14, 10), text, this);
		}
		update();
	}
	void leaveEvent(QEvent*) override {
		hover = -1;
		QToolTip::hideText();
		update();
	}
};

// Horizontal bar. Several parts stack with a gap of surface colour between them.
class Meter : public QWidget {
public:
	struct Part {
		double value;
		QColor color;
	};
	std::vector<Part> parts;
	double total = 100;
	explicit Meter(int height = 8) {
		setFixedHeight(height);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
		setMinimumWidth(40);
	}
	void set(double value, double of, const QColor& color) {
		set({{value, color}}, of);
	}
	void set(std::vector<Part> list, double of) {
		parts = std::move(list);
		total = of;
		update();
	}

protected:
	void paintEvent(QPaintEvent*) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		p.setPen(Qt::NoPen);
		double r = height() / 2.;
		p.setBrush(ui::track);
		p.drawRoundedRect(QRectF(rect()), r, r);
		if (total <= 0)
			return;
		double x = 0;
		for (const auto& part : parts) {
			double w = std::clamp(part.value / total, 0., 1.) * width();
			if (w < 0.5)
				continue;
			if (w < 2 * r && x + w < width())
				w = std::min(2 * r, width() - x);
			p.setBrush(part.color);
			p.drawRoundedRect(QRectF(x, 0, std::min(w, width() - x), height()), r, r);
			x += w + 2;
		}
	}
};

// Present load of every logical CPU as a grid of shaded cells.
class CoreGrid : public QWidget {
	const Pulse& data;

public:
	explicit CoreGrid(const Pulse& data) : data(data) {
		setMinimumSize(220, 110);
		setMouseTracking(true);
	}

protected:
	int columns() const {
		int n = std::max(1, data.threads);
		return n <= 8 ? n : n <= 16 ? 4 : n <= 64 ? 8 : 16;
	}
	void paintEvent(QPaintEvent*) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		QFont f = font();
		f.setPixelSize(11);
		p.setFont(f);
		int n = data.threads, cols = columns(), rows = (n + cols - 1) / cols;
		if (!n)
			return;
		double cw = width() / double(cols), ch = std::min(60., height() / double(rows));
		for (int i = 0; i < n; i++) {
			double u = data.busy[i + 1];
			QRectF cell(i % cols * cw, i / cols * ch, cw - 3, ch - 3);
			QColor c = ui::ramp(u / 100);
			p.setPen(Qt::NoPen);
			p.setBrush(c);
			p.drawRoundedRect(cell, 4, 4);
			if (cell.width() > 26 && cell.height() > 15) {
				p.setPen(c.lightnessF() > 0.62 ? ui::page : ui::ink);
				p.drawText(cell, Qt::AlignCenter, QString::number(qRound(u)));
			}
		}
	}
	void mouseMoveEvent(QMouseEvent* e) override {
		int n = data.threads, cols = columns(), rows = (n + cols - 1) / cols;
		double cw = width() / double(cols), ch = std::min(60., height() / double(std::max(1, rows)));
		int i = int(e->position().y() / ch) * cols + int(e->position().x() / cw);
		if (i < 0 || i >= n || e->position().x() < 0)
			return QToolTip::hideText();
		QToolTip::showText(e->globalPosition().toPoint() + QPoint(12, 10),
		                   QString("<b>CPU %1</b><br>%2 % busy<br>%3 GHz")
		                       .arg(i)
		                       .arg(data.busy[i + 1], 0, 'f', 0)
		                       .arg(data.mhz[i + 1] / 1000, 0, 'f', 2),
		                   this);
	}
};

// Text line that keeps a fixed share of a row, for value columns that should not jitter.
inline QLabel* value(const char* name = nullptr, Qt::Alignment align = Qt::AlignRight) {
	auto l = label("", name);
	l->setAlignment(align | Qt::AlignVCenter);
	l->setTextFormat(Qt::RichText);
	return l;
}
