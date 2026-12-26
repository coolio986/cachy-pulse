#pragma once
// The list of pages on the left. Drag a page to move it, or right-click it.
#include "widgets.h"

class Nav : public QScrollArea {
	struct Entry {
		QString key; // Stays the same between starts, unlike the number of a plugin's page
		QPushButton* button;
	};
	std::vector<Entry> entries; // By page
	std::vector<int> order;     // Pages from top to bottom
	QVBoxLayout* column;
	QSettings settings;
	QPushButton* held = nullptr;
	QPoint grip;
	bool dragging = false;

	int pageOf(const QObject* b) const {
		for (size_t i = 0; i < entries.size(); i++)
			if (entries[i].button == b)
				return int(i);
		return -1;
	}
	std::vector<int> shown() const {
		std::vector<int> list;
		for (int page : order)
			if (!entries[page].button->isHidden())
				list.push_back(page);
		return list;
	}
	void arrange() {
		for (size_t i = 0; i < order.size(); i++) {
			QPushButton* b = entries[order[i]].button;
			if (column->indexOf(b) != int(i)) {
				column->removeWidget(b);
				column->insertWidget(int(i), b);
			}
		}
		QWidget* before = nullptr;
		for (int page : order) { // Tab goes from top to bottom too.
			if (before)
				setTabOrder(before, entries[page].button);
			before = entries[page].button;
		}
	}
	void save() {
		QStringList keys;
		for (int page : order)
			keys << entries[page].key;
		settings.setValue("nav/order", keys);
	}
	// Puts a page in the place of another one, which makes room.
	void place(int page, int target) {
		const auto from = std::find(order.begin(), order.end(), page), to = std::find(order.begin(), order.end(), target);
		if (from == order.end() || to == order.end() || from == to)
			return;
		if (from < to)
			std::rotate(from, from + 1, to + 1);
		else
			std::rotate(to, from, from + 1);
		arrange();
	}
	void menu(int page, const QPoint& at) {
		const auto list = shown();
		const int i = int(std::find(list.begin(), list.end(), page) - list.begin()), last = int(list.size()) - 1;
		QMenu m(this);
		auto up = m.addAction("Move up"), down = m.addAction("Move down"), top = m.addAction("Move to the top"), bottom = m.addAction("Move to the bottom");
		m.addSeparator();
		auto reset = m.addAction("Restore the original order");
		up->setEnabled(i > 0);
		top->setEnabled(i > 0);
		down->setEnabled(i < last);
		bottom->setEnabled(i < last);
		const QAction* chosen = m.exec(at);
		if (!chosen)
			return;
		if (chosen == reset)
			return restore();
		move(page, chosen == up ? i - 1 : chosen == down ? i + 1 : chosen == top ? 0 : last);
	}

protected:
	bool eventFilter(QObject* o, QEvent* e) override {
		auto b = qobject_cast<QPushButton*>(o);
		if (!b || pageOf(b) < 0)
			return QScrollArea::eventFilter(o, e);
		if (e->type() == QEvent::ContextMenu) {
			if (!dragging)
				menu(pageOf(b), static_cast<QContextMenuEvent*>(e)->globalPos());
			return true;
		}
		if (e->type() == QEvent::MouseButtonPress && static_cast<QMouseEvent*>(e)->button() == Qt::LeftButton) {
			held = b;
			grip = static_cast<QMouseEvent*>(e)->globalPosition().toPoint();
		} else if (e->type() == QEvent::MouseMove && held == b) {
			const QPoint now = static_cast<QMouseEvent*>(e)->globalPosition().toPoint();
			if (!dragging && std::abs(now.y() - grip.y()) >= QApplication::startDragDistance()) {
				dragging = true;
				b->setDown(false);
				b->setCursor(Qt::ClosedHandCursor);
			}
			if (dragging) {
				const int y = widget()->mapFromGlobal(now).y();
				ensureVisible(0, y, 0, 30);
				for (int page : shown()) {
					const QRect r = entries[page].button->geometry();
					if (y < r.top() || y > r.bottom())
						continue;
					place(pageOf(b), page);
					column->activate(); // The next event needs the new positions.
					break;
				}
				return true;
			}
		} else if (e->type() == QEvent::MouseButtonRelease && held == b) {
			held = nullptr;
			if (dragging) { // A drag does not open the page.
				dragging = false;
				b->setDown(false);
				b->setCursor(Qt::PointingHandCursor);
				save();
				return true;
			}
		}
		return QScrollArea::eventFilter(o, e);
	}

public:
	Nav() {
		auto inside = new QWidget;
		column = new QVBoxLayout(inside);
		column->setContentsMargins(0, 0, 0, 0);
		column->setSpacing(4);
		column->addStretch();
		setWidget(inside);
		setWidgetResizable(true);
		setFrameShape(QFrame::NoFrame);
		setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
	}
	// Pages are added in the order of their numbers.
	QPushButton* add(const QString& key, const QString& title) {
		auto b = new QPushButton(QString(title).replace('&', "&&"));
		b->setObjectName("nav");
		b->setCheckable(true);
		b->setCursor(Qt::PointingHandCursor);
		b->setIconSize(QSize(10, 10));
		b->setMinimumWidth(170);
		b->installEventFilter(this);
		order.push_back(int(entries.size()));
		column->insertWidget(int(entries.size()), b);
		entries.push_back({key, b});
		return b;
	}
	// Applies the saved order. A page it does not know, such as that of a new plugin, goes to the end.
	void load() {
		std::vector<int> next;
		for (const QString& key : settings.value("nav/order").toStringList())
			for (size_t i = 0; i < entries.size(); i++)
				if (entries[i].key == key && std::find(next.begin(), next.end(), int(i)) == next.end())
					next.push_back(int(i));
		for (size_t i = 0; i < entries.size(); i++)
			if (std::find(next.begin(), next.end(), int(i)) == next.end())
				next.push_back(int(i));
		order = next;
		arrange();
	}
	void restore() {
		settings.remove("nav/order");
		load();
	}
	void move(int page, int position) {
		const auto list = shown();
		if (position < 0 || position >= int(list.size()))
			return;
		place(page, list[position]);
		save();
	}
	// The page at a visible position, or -1
	int at(int position) const {
		const auto list = shown();
		return position < int(list.size()) ? list[position] : -1;
	}
	int position(int page) const {
		const auto list = shown();
		const auto it = std::find(list.begin(), list.end(), page);
		return it == list.end() ? -1 : int(it - list.begin());
	}
	QSize sizeHint() const override {
		return {widget()->sizeHint().width() + (verticalScrollBar()->isVisible() ? verticalScrollBar()->width() : 0), 400};
	}
	void resizeEvent(QResizeEvent* e) override {
		QScrollArea::resizeEvent(e);
		updateGeometry();
	}
};
