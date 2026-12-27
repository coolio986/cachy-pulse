#pragma once
// Runs the probe of a plugin on a PC and draws the report it prints. The format is described in the README of
// https://github.com/coolio986/cachy-pulse-plugins. Reports may come from another PC, so everything in them is
// bounded and shown as plain text.
#include "plugin.h"
#include "remote.h"
#include "setup.h"
#include "widgets.h"

// The traffic light of a report. Each colour has its own shape and word, for those who cannot tell the colours apart.
enum class Light { None, Good, Warn, Bad };
inline Light lightOf(const QString& s) {
	return s == "good" ? Light::Good : s == "warn" ? Light::Warn : s == "bad" ? Light::Bad : Light::None;
}
inline QString lightWord(Light l) {
	return l == Light::Good ? "OK" : l == Light::Warn ? "Warning" : l == Light::Bad ? "Critical" : "–";
}
inline QColor lightColor(Light l) {
	return l == Light::Good ? ui::good : l == Light::Warn ? ui::warning : l == Light::Bad ? ui::critical : ui::axis;
}
inline QPixmap lightMark(Light l, int size = 12) {
	const qreal ratio = qApp->devicePixelRatio();
	QPixmap pm(QSize(size, size) * ratio);
	pm.setDevicePixelRatio(ratio);
	pm.fill(Qt::transparent);
	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing);
	p.setPen(Qt::NoPen);
	p.setBrush(lightColor(l));
	const double s = size;
	if (l == Light::Warn)
		p.drawPolygon(QPolygonF({{s / 2, 0.5}, {s - 0.2, s - 1}, {0.2, s - 1}}));
	else if (l == Light::Bad)
		p.drawRoundedRect(QRectF(1, 1, s - 2, s - 2), 2, 2);
	else
		p.drawEllipse(QRectF(1, 1, s - 2, s - 2).adjusted(l == Light::None ? 2 : 0, l == Light::None ? 2 : 0, l == Light::None ? -2 : 0, l == Light::None ? -2 : 0));
	return pm;
}

// The recent course of one number of a report
class Spark : public QWidget {
	std::deque<std::pair<double, double>> points; // Seconds, value
	double hover = -1;                            // Pointer x, negative when away

	// The reading nearest to the pointer
	int picked() const {
		if (hover < 0 || points.size() < 2)
			return -1;
		const double from = points.front().first, at = from + std::clamp(hover / std::max(1, width()), 0., 1.) * std::max(1., points.back().first - from);
		int best = 0;
		for (int i = 1; i < int(points.size()); i++)
			if (std::abs(points[i].first - at) < std::abs(points[best].first - at))
				best = i;
		return best;
	}
	void tell() {
		const QString text = stats();
		if (text.isEmpty())
			return QToolTip::hideText();
		QToolTip::showText(mapToGlobal(QPoint(int(hover), height())), text, this, {}, 60000);
	}

public:
	double top = 0;                      // Zero scales to the highest value
	std::function<QString(double)> name; // A value with its unit
	Spark() {
		setFixedHeight(34);
		setMouseTracking(true);
	}
	// The reading under the pointer, and the range of all that are drawn
	QString stats() const {
		const int i = picked();
		if (i < 0)
			return {};
		double low = points[0].second, high = low, sum = 0;
		for (const auto& [t, v] : points) {
			low = std::min(low, v);
			high = std::max(high, v);
			sum += v;
		}
		auto say = [this](double v) { return (name ? name(v) : QString::number(v)).toHtmlEscaped(); };
		const double ago = std::max(0., pulse_now() - points[i].first);
		return QString("<b>%1</b><br>%2, %3 ago<br><br>Last %4<br>Lowest %5<br>Average %6<br>Highest %7")
		    .arg(say(points[i].second), QDateTime::currentDateTime().addMSecs(-qint64(ago * 1000)).toString("HH:mm:ss"), ui::span(ago),
		         ui::span(points.back().first - points.front().first), say(low), say(sum / points.size()), say(high));
	}
	void add(double v) {
		points.push_back({pulse_now(), v});
		if (points.size() > 720)
			points.pop_front();
		update();
		if (hover >= 0 && underMouse())
			tell();
	}

protected:
	void mouseMoveEvent(QMouseEvent* e) override {
		hover = e->position().x();
		update();
		tell();
	}
	void leaveEvent(QEvent*) override {
		hover = -1;
		update();
		QToolTip::hideText();
	}
	void paintEvent(QPaintEvent*) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		p.setPen(QPen(ui::grid, 1));
		p.drawLine(QPointF(0, height() - 0.5), QPointF(width(), height() - 0.5));
		if (points.size() < 2)
			return;
		double high = top;
		if (high <= 0)
			for (const auto& at : points)
				high = std::max(high, at.second);
		const double from = points.front().first, span = std::max(1., points.back().first - from);
		QPolygonF line;
		for (const auto& [t, v] : points)
			line << QPointF((t - from) / span * width(), (height() - 2) - std::clamp(high > 0 ? v / high : 0, 0., 1.) * (height() - 5));
		QPainterPath area;
		area.addPolygon(line);
		area.lineTo(width(), height());
		area.lineTo(0, height());
		QColor shade = ui::blue;
		shade.setAlpha(40);
		p.fillPath(area, shade);
		p.setPen(QPen(ui::blue, 1.5));
		p.drawPolyline(line);
		if (const int i = picked(); i >= 0) {
			const double x = std::clamp(line[i].x(), 3., width() - 3.);
			p.setPen(QPen(ui::ink2, 1));
			p.drawLine(QPointF(x, 0), QPointF(x, height()));
			p.setPen(Qt::NoPen);
			p.setBrush(ui::ink);
			p.drawEllipse(QPointF(x, line[i].y()), 3, 3);
		}
	}
};

// Edits the list that a plugin asks for, such as servers. Kept in a file that only the user can read.
class ListDialog : public QDialog {
	QGridLayout* grid = new QGridLayout;
	QStringList columns;
	QSet<QString> secret;
	std::vector<std::vector<QLineEdit*>> rows;

	void add(const QJsonObject& values = {}) {
		std::vector<QLineEdit*> row;
		const int at = grid->rowCount();
		for (int c = 0; c < columns.size(); c++) {
			auto e = new QLineEdit(values[columns[c]].toString());
			e->setAccessibleName(columns[c]);
			if (secret.contains(columns[c]))
				e->setEchoMode(QLineEdit::Password);
			grid->addWidget(e, at, c);
			row.push_back(e);
		}
		auto drop = new QPushButton("Remove");
		grid->addWidget(drop, at, columns.size());
		connect(drop, &QPushButton::clicked, this, [row, drop] {
			for (QLineEdit* e : row) {
				e->clear();
				e->hide();
			}
			drop->hide();
		});
		rows.push_back(row);
	}

public:
	static QString path(const QString& id) {
		return qEnvironmentVariable("CACHY_PULSE_CONFIG", QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/cachy-pulse/plugins") + "/" + id + ".json";
	}
	ListDialog(QWidget* parent, const Plugin& plugin) : QDialog(parent) {
		const QJsonObject about = plugin.info["settings"].toObject();
		const QString key = about["key"].toString();
		for (const QJsonValue& c : about["columns"].toArray())
			columns << c.toString();
		for (const QJsonValue& c : about["secret"].toArray())
			secret << c.toString();
		setWindowTitle(about["title"].toString());
		setMinimumWidth(680);
		auto box = new QVBoxLayout(this);
		box->setContentsMargins(18, 16, 18, 16);
		box->setSpacing(12);
		auto note = label(about["note"].toString(), "dim");
		note->setTextFormat(Qt::PlainText);
		note->setWordWrap(true);
		box->addWidget(note);
		for (int c = 0; c < columns.size(); c++)
			grid->addWidget(label(columns[c], "cardTitle"), 0, c);
		box->addLayout(grid);
		QFile file(path(plugin.id));
		QJsonObject all = file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
		file.close();
		for (const QJsonValue& v : all[key].toArray())
			add(v.toObject());
		if (rows.empty())
			add();
		auto more = new QPushButton("Add another");
		connect(more, &QPushButton::clicked, this, [this] { add(); });
		box->addWidget(more, 0, Qt::AlignLeft);
		box->addStretch();
		auto buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
		connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
		connect(buttons, &QDialogButtonBox::accepted, this, [=, this]() mutable {
			QJsonArray list;
			for (const auto& row : rows) {
				QJsonObject o;
				for (int c = 0; c < columns.size(); c++)
					if (!row[c]->text().trimmed().isEmpty())
						o[columns[c]] = row[c]->text().trimmed();
				if (!o.isEmpty())
					list << o;
			}
			all[key] = list;
			QDir().mkpath(QFileInfo(path(plugin.id)).path());
			QSaveFile out(path(plugin.id));
			if (!out.open(QIODevice::WriteOnly) || !out.setPermissions(QFile::ReadOwner | QFile::WriteOwner) || out.write(QJsonDocument(all).toJson()) < 0 || !out.commit()) {
				QMessageBox::warning(this, windowTitle(), "Could not save " + path(plugin.id));
				return;
			}
			accept();
		});
		box->addWidget(buttons);
	}
};

class ReportPage : public QWidget {
public:
	// What a report may offer to do. The commands are fixed here, and only for This PC. A report picks one and names a place.
	struct Deed {
		QString title, question;
		QStringList command;
	};
	static Deed deed(const QJsonObject& action, bool local) {
		const QString kind = action["kind"].toString(), at = action["at"].toString();
		if (!local || !at.startsWith('/'))
			return {};
		const QStorageInfo place(at); // Has to be the top of a mounted Btrfs, whatever the report says.
		const QString tool = QStandardPaths::findExecutable("btrfs", {"/usr/bin", "/usr/sbin", "/sbin", "/bin"});
		if (tool.isEmpty() || !place.isValid() || place.fileSystemType() != "btrfs" || place.rootPath() != at)
			return {};
		if (kind == "btrfs-check")
			return {"Check all data", "This reads all data on the file system of " + at + " and compares it with its checksums. Your files are not changed. Where a second copy exists, damage is repaired from it.\n\n"
			        "It takes a few minutes per 100 GB on an SSD and hours on a large hard disk. Programs may be slower meanwhile. It goes on if you close Cachy Pulse.",
			        {tool, "scrub", "start", at}};
		if (kind == "btrfs-reset")
			return {"Reset the count", "This sets the error count of the file system of " + at + " to zero. No data is changed.", {tool, "device", "stats", "-z", at}};
		return {};
	}

private:
	Machine& pc;
	const Plugin plugin;
	struct Metric {
		QLabel *value, *mark;
		Spark* spark;
		double last = NAN, at = 0; // Of a counter
	};
	std::map<QString, Metric> metrics;
	struct Section {
		Card* card;
		QLabel *note, *detail;
		QTableWidget* table;
		QStringList details;
		QString chosen;
		QPushButton* act;
		QList<QJsonObject> actions;
	};
	std::map<QString, Section> sections;
	QLabel *mark = new QLabel, *headline = label("", "tile"), *when = label("", "dim"), *notice = label();
	QPushButton *again = new QPushButton("Check now"), *edit = new QPushButton, *install = new QPushButton("Update that PC");
	QHBoxLayout* tiles = new QHBoxLayout;
	QVBoxLayout* list = new QVBoxLayout;
	QWidget* body = new QWidget;
	QTimer timer;
	double started = -1e9, answered = 0;
	bool running = false;
	QString version; // Of the part on the other PC
	quint64 turn = 0; // Tells a late answer from the one awaited

	Remote* remote() const {
		return pc.local() ? nullptr : static_cast<Remote*>(&pc);
	}
	static QString text(const QJsonValue& v, int most = 300) {
		return (v.isDouble() ? QString::number(v.toDouble()) : v.toString()).left(most);
	}
	static QString amount(double v, const QString& unit) {
		if (std::isnan(v))
			return "–";
		if (unit == "B")
			return ui::bytes(v);
		return QString::number(v, 'f', v < 10 && v != std::floor(v) ? 1 : 0) + (unit.isEmpty() || unit == "%" ? unit : " " + unit);
	}
	void setLight(Light l, const QString& said) {
		const Light before = light;
		light = l;
		summary = said;
		mark->setPixmap(lightMark(l, 16));
		mark->setToolTip(lightWord(l));
		headline->setText(said);
		if (changed)
			changed(before);
	}
	void trouble(const QString& why, bool deploy = false) {
		notice->setText(why);
		notice->setVisible(!why.isEmpty());
		install->setVisible(deploy);
	}
	void done(const QByteArray& json, const QString& wrong) {
		running = false;
		again->setEnabled(true);
		const QJsonDocument doc = QJsonDocument::fromJson(json);
		if (!wrong.isEmpty() || !doc.isObject()) {
			setLight(Light::None, answered ? "Last check failed" : "No report");
			return trouble(wrong.isEmpty() ? "The report could not be read." : wrong);
		}
		answered = pulse_now();
		const Remote* r = remote();
		const bool other = r && r->probes.value(plugin.id) != plugin.info["version"].toString();
		// After an update of the plugin, this window has the old one until it is started again.
		const bool newer = other && QVersionNumber::fromString(r->probes.value(plugin.id)) > QVersionNumber::fromString(plugin.info["version"].toString());
		trouble(newer ? "That PC has a newer version of this plugin. Start Cachy Pulse again, or update the plugin here."
		        : other ? "That PC has an older version of this plugin." : "", other && !newer);
		fill(doc.object());
	}
	void fill(const QJsonObject& o) {
		last = o;
		body->show();
		setLight(lightOf(o["status"].toString()), text(o["summary"]));
		QSet<QString> seen;
		for (const QJsonValue& v : o["metrics"].toArray()) {
			const QString id = text(v["name"], 60);
			if (id.isEmpty() || seen.size() >= 8)
				continue;
			seen << id;
			auto it = metrics.find(id);
			if (it == metrics.end()) {
				auto card = new Card(id);
				card->title->setTextFormat(Qt::PlainText);
				Metric m{label("", "tile"), new QLabel, new Spark};
				auto row = new QHBoxLayout;
				row->addWidget(m.value);
				row->addWidget(m.mark);
				row->addStretch();
				card->body->addLayout(row);
				card->body->addWidget(m.spark);
				tiles->addWidget(card, 1);
				it = metrics.emplace(id, m).first;
			}
			Metric& m = it->second;
			double x = v["value"].isDouble() ? v["value"].toDouble() : NAN;
			if (v["counter"].toBool()) { // Shown as its rate. A restart begins at zero again.
				const double now = pulse_now(), before = m.last, since = now - m.at;
				m.last = x;
				m.at = now;
				x = std::isnan(before) || x < before || since <= 0 ? NAN : (x - before) / since;
			}
			const Light l = lightOf(v["status"].toString());
			m.value->setText(amount(x, text(v["unit"], 16)));
			m.mark->setPixmap(l == Light::Warn || l == Light::Bad ? lightMark(l) : QPixmap());
			m.spark->top = v["max"].toDouble();
			m.spark->name = [unit = text(v["unit"], 16)](double x) { return amount(x, unit); };
			if (!std::isnan(x))
				m.spark->add(x);
		}
		for (auto it = metrics.begin(); it != metrics.end();) {
			if (seen.contains(it->first)) {
				++it;
				continue;
			}
			delete it->second.value->parentWidget();
			it = metrics.erase(it);
		}
		seen.clear();
		int place = 0;
		for (const QJsonValue& v : o["sections"].toArray()) {
			const QString id = text(v["title"], 100);
			if (id.isEmpty() || seen.contains(id) || seen.size() >= 20)
				continue;
			seen << id;
			auto it = sections.find(id);
			if (it == sections.end())
				it = sections.emplace(id, make(id)).first;
			if (list->indexOf(it->second.card) != place) {
				list->removeWidget(it->second.card);
				list->insertWidget(place, it->second.card);
			}
			place++;
			table(it->second, v.toObject());
		}
		for (auto it = sections.begin(); it != sections.end();) {
			if (seen.contains(it->first)) {
				++it;
				continue;
			}
			delete it->second.card;
			it = sections.erase(it);
		}
	}
	void offer(Section& s, int row) {
		const QString title = row >= 0 && row < s.actions.size() ? deed(s.actions[row], pc.local()).title : QString();
		s.act->setText(title);
		s.act->setVisible(!title.isEmpty());
	}
	void perform(const QJsonObject& action) {
		const Deed d = deed(action, pc.local());
		if (d.title.isEmpty() || QMessageBox::question(this, d.title, d.question + "\n\nYou will be asked for the administrator password.\nCommand:  " + d.command.join(' '),
		                                               QMessageBox::Ok | QMessageBox::Cancel, QMessageBox::Ok) != QMessageBox::Ok)
			return;
		auto p = new QProcess(this);
		auto env = QProcessEnvironment::systemEnvironment();
		if (env.contains("APPIMAGE"))
			env.remove("LD_LIBRARY_PATH");
		p->setProcessEnvironment(env);
		p->setProcessChannelMode(QProcess::MergedChannels);
		connect(p, &QProcess::errorOccurred, this, [this, p, d](QProcess::ProcessError e) {
			if (e != QProcess::FailedToStart)
				return;
			p->deleteLater();
			QMessageBox::warning(this, d.title, "pkexec is missing on this PC. Run this in a terminal instead:\nsudo " + d.command.join(' '));
		});
		connect(p, &QProcess::finished, this, [this, p, d](int code) {
			const QString said = QString::fromUtf8(p->readAll()).trimmed().right(1000);
			p->deleteLater();
			if (code && code != 126 && code != 127) // Those two mean that the user cancelled.
				QMessageBox::warning(this, d.title, "It did not work:\n" + said);
			QTimer::singleShot(1500, this, [this] {
				if (!running)
					start();
			});
		});
		p->start("pkexec", d.command);
	}
	Section make(const QString& title) {
		Section s{new Card(title), label("", "dim"), label("", "dim"), new QTableWidget, {}, {}, new QPushButton, {}};
		s.card->title->setTextFormat(Qt::PlainText);
		for (QLabel* l : {s.note, s.detail}) {
			l->setTextFormat(Qt::PlainText);
			l->setWordWrap(true);
			l->setTextInteractionFlags(Qt::TextSelectableByMouse);
		}
		s.table->verticalHeader()->hide();
		s.table->verticalHeader()->setDefaultSectionSize(26);
		s.table->setShowGrid(false);
		s.table->setWordWrap(false);
		s.table->setEditTriggers(QAbstractItemView::NoEditTriggers);
		s.table->setSelectionBehavior(QAbstractItemView::SelectRows);
		s.table->setSelectionMode(QAbstractItemView::SingleSelection);
		s.table->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		s.table->setIconSize(QSize(12, 12));
		s.card->body->addWidget(s.note);
		s.card->body->addWidget(s.table);
		s.card->body->addWidget(s.detail);
		s.detail->hide();
		s.card->body->addWidget(s.act, 0, Qt::AlignLeft);
		s.act->hide();
		connect(s.act, &QPushButton::clicked, this, [this, title] {
			auto it = sections.find(title);
			const int row = it == sections.end() ? -1 : it->second.table->currentRow();
			if (row >= 0 && row < it->second.actions.size())
				perform(it->second.actions[row]);
		});
		connect(s.table, &QTableWidget::currentCellChanged, this, [this, title](int row) {
			auto it = sections.find(title);
			if (it == sections.end() || row < 0 || row >= it->second.details.size())
				return;
			it->second.chosen = it->second.table->item(row, 1) ? it->second.table->item(row, 1)->text() : QString();
			it->second.detail->setText(it->second.details[row]);
			it->second.detail->setVisible(!it->second.details[row].isEmpty());
			offer(it->second, row);
		});
		return s;
	}
	// The first column of the report names the row. The light goes before it.
	void table(Section& s, const QJsonObject& o) {
		QTableWidget* t = s.table;
		QSignalBlocker quiet(t);
		const QJsonArray names = o["columns"].toArray(), rows = o["rows"].toArray();
		const int columns = std::min<int>(names.size(), 9), count = std::min<int>(rows.size(), 500);
		if (t->columnCount() != columns + 1) {
			t->setColumnCount(columns + 1);
			for (int c = 0; c <= columns; c++)
				t->setHorizontalHeaderItem(c, new QTableWidgetItem);
		}
		std::vector<Qt::Alignment> align(columns + 1, Qt::AlignVCenter | Qt::AlignLeft);
		t->horizontalHeaderItem(0)->setText("Status");
		t->horizontalHeaderItem(0)->setTextAlignment(align[0]);
		int widest = 1; // "*" before a name marks the column that takes the free space, ">" one of numbers.
		for (int c = 1; c <= columns; c++) {
			QString name = text(names[c - 1], 40);
			if (name.startsWith('>'))
				align[c] = Qt::AlignVCenter | Qt::AlignRight;
			if (name.startsWith('*'))
				widest = c;
			if (name.startsWith('>') || name.startsWith('*'))
				name.remove(0, 1);
			t->horizontalHeaderItem(c)->setText(name);
			t->horizontalHeaderItem(c)->setTextAlignment(align[c]);
		}
		t->setRowCount(count);
		s.details.clear();
		s.actions.clear();
		int chosen = -1;
		for (int r = 0; r < count; r++) {
			const QJsonObject row = rows[r].toObject();
			const QJsonArray cells = row["cells"].toArray();
			const Light l = lightOf(row["status"].toString());
			for (int c = 0; c <= columns; c++) {
				QTableWidgetItem* cell = t->item(r, c);
				if (!cell)
					t->setItem(r, c, cell = new QTableWidgetItem);
				const QString said = c ? text(cells[c - 1]) : lightWord(l);
				cell->setText(said);
				cell->setTextAlignment(align[c]);
				cell->setForeground(c || l == Light::Bad ? ui::ink : ui::ink2);
				if (!c)
					cell->setIcon(QIcon(lightMark(l)));
				else
					cell->setToolTip(said.size() > 40 ? "<qt>" + said.toHtmlEscaped() + "</qt>" : QString());
			}
			s.details << text(row["detail"], 4000);
			s.actions << row["action"].toObject();
			if (!s.chosen.isEmpty() && chosen < 0 && text(cells[0]) == s.chosen)
				chosen = r;
		}
		for (int c = 0; c <= columns; c++)
			t->horizontalHeader()->setSectionResizeMode(c, c == widest ? QHeaderView::Stretch : QHeaderView::ResizeToContents);
		for (int r = 0; r < count && chosen < 0 && s.chosen.isEmpty(); r++) // Something to do shows by itself.
			if (!deed(s.actions[r], pc.local()).title.isEmpty())
				chosen = r;
		if (chosen >= 0)
			t->selectRow(chosen);
		else
			t->clearSelection();
		s.detail->setText(chosen >= 0 ? s.details[chosen] : QString());
		s.detail->setVisible(!s.detail->text().isEmpty());
		offer(s, chosen);
		t->setVisible(count);
		t->setFixedHeight(t->horizontalHeader()->sizeHint().height() + std::min(count, 14) * 26 + 4);
		const QString note = count ? text(o["note"], 1000) : text(o["empty"], 1000);
		s.note->setText(note);
		s.note->setVisible(!note.isEmpty());
	}
	void start() {
		running = true;
		started = pulse_now();
		again->setEnabled(false);
		const quint64 mine = ++turn;
		QPointer<ReportPage> self(this);
		auto finish = [self, mine](const QByteArray& json, const QString& wrong) {
			if (self && self->running && self->turn == mine)
				self->done(json, wrong);
		};
		if (Remote* r = remote())
			return r->probe(plugin.id, finish);
		auto p = new QProcess(this);
		auto env = QProcessEnvironment::systemEnvironment();
		if (env.contains("APPIMAGE")) // Its libraries are not meant for the programs of the system.
			env.remove("LD_LIBRARY_PATH");
		// An overview also gets the latest reports of the other PCs, as JSON on its standard input.
		const bool overview = plugin.info["overview"].toBool() && others;
		if (overview)
			env.insert("CACHY_PULSE_PCS", "stdin");
		p->setProcessEnvironment(env);
		connect(p, &QProcess::finished, this, [p, finish](int code, QProcess::ExitStatus how) {
			const QByteArray json = p->readAllStandardOutput();
			const QString said = QString::fromUtf8(p->readAllStandardError()).trimmed().section('\n', -1).left(300);
			p->deleteLater();
			finish(json.left(1 << 20), how == QProcess::NormalExit && !code ? QString() : "The check failed. " + said);
		});
		connect(p, &QProcess::errorOccurred, this, [p, finish](QProcess::ProcessError e) {
			if (e != QProcess::FailedToStart)
				return;
			p->deleteLater();
			finish({}, "The check could not be started. It needs python3.");
		});
		QTimer::singleShot(90000, p, [p] { p->kill(); });
		p->start(plugin.folder + "/probe", QStringList());
		if (overview)
			p->write(QJsonDocument(others()).toJson(QJsonDocument::Compact));
		p->closeWriteChannel();
	}
	void tick() {
		if (running && pulse_now() - started > 100)
			done({}, "The check did not answer.");
		if (running || (paused && paused()))
			return;
		if (const Remote* r = remote()) {
			if (r->state != Remote::Live)
				return;
			if (!r->probes.contains(plugin.id)) {
				if (install->isHidden())
					setLight(Light::None, "Not installed on that PC yet");
				return trouble("The part of this plugin that reads that PC has to be installed there first.", true);
			}
			if (const QString there = r->probes.value(plugin.id); there != version) { // Installed or updated there: ask at once
				version = there;
				running = false;
				started = -1e9;
			}
		}
		// Often while someone looks, now and then for the light in the navigation.
		const double rest = std::clamp(plugin.info["every"].toInt(60), 10, 86400), live = std::clamp(plugin.info["live"].toInt(int(rest)), 2, 86400);
		if (pulse_now() - started >= (isVisible() && !window()->isMinimized() ? std::min(rest, live) : rest))
			start();
		when->setText(answered ? "Checked " + ui::span(pulse_now() - answered) + " ago" : QString());
	}

public:
	Light light = Light::None;
	QString summary;
	std::function<void(Light before)> changed;
	std::function<void()> deploy;
	std::function<bool()> paused;
	QJsonObject last;                   // Latest report
	std::function<QJsonArray()> others; // Reports of the same plugin on other PCs

	ReportPage(Machine& pc, const Plugin& plugin) : pc(pc), plugin(plugin) {
		setObjectName("page");
		auto outer = new QVBoxLayout(this);
		outer->setContentsMargins(0, 0, 0, 0);
		outer->setSpacing(12);
		auto top = new QFrame;
		top->setObjectName("card");
		auto head = new QVBoxLayout(top);
		head->setContentsMargins(16, 12, 16, 12);
		auto row = new QHBoxLayout;
		row->setSpacing(10);
		row->addWidget(mark);
		headline->setTextFormat(Qt::PlainText);
		headline->setWordWrap(true);
		row->addWidget(headline, 1);
		row->addWidget(when);
		row->addWidget(install);
		row->addWidget(edit);
		row->addWidget(again);
		head->addLayout(row);
		notice->setTextFormat(Qt::PlainText);
		notice->setWordWrap(true);
		notice->setStyleSheet("color:" + ui::hex(ui::warning));
		notice->hide();
		head->addWidget(notice);
		outer->addWidget(top);
		install->hide();
		const QJsonObject options = plugin.info["settings"].toObject();
		edit->setText(options["title"].toString().replace('&', "&&"));
		edit->setVisible(pc.local() && !options.isEmpty());
		auto area = new QScrollArea;
		auto column = new QVBoxLayout(body);
		column->setContentsMargins(0, 0, 0, 0);
		column->setSpacing(12);
		tiles->setSpacing(12);
		column->addLayout(tiles);
		list->setSpacing(12);
		column->addLayout(list);
		column->addStretch();
		body->hide();
		area->setWidget(body);
		area->setWidgetResizable(true);
		area->setFrameShape(QFrame::NoFrame);
		outer->addWidget(area, 1);
		mark->setPixmap(lightMark(Light::None, 16));
		headline->setText("Checking…");
		connect(again, &QPushButton::clicked, this, [this] {
			if (!running && (!remote() || remote()->probes.contains(this->plugin.id)))
				start();
		});
		connect(install, &QPushButton::clicked, this, [this] {
			if (deploy)
				deploy();
		});
		connect(edit, &QPushButton::clicked, this, [this] {
			if (ListDialog(this, this->plugin).exec() == QDialog::Accepted && !running)
				start();
		});
		connect(&timer, &QTimer::timeout, this, [this] { tick(); });
		timer.start(500);
	}
	~ReportPage() {
		for (QProcess* p : findChildren<QProcess*>()) {
			p->disconnect();
			p->kill();
			p->waitForFinished(500);
		}
	}
};
