#pragma once
// Process table with list, tree and grouped views, a detail panel and signals.
#include "widgets.h"
#include <cerrno>
#include <csignal>
#include <cstring>
#include <map>
#include <strings.h>
#include <unistd.h>

class Processes : public Page {
	enum Column { Name, Pid, User, State, Cpu, Wait, Memory, Threads, Read, Write, Video, Command, Count };
	enum Mode { List, Tree, Groups };
	struct Row {
		PulseProc p;
		int depth = 0, members = 1;
	};

	class Model final : public QAbstractTableModel {
		Machine& pc;
		// The sampler may release its buffer between refreshes.
		std::vector<PulseProc> snapshot;
		mutable QHash<int, QString> users;
		mutable QHash<quint64, QString> commands;

		static int compare(const PulseProc& a, const PulseProc& b, int column) {
			auto order = [](double x, double y) { return (x > y) - (x < y); };
			switch (column) {
			case Pid: return order(a.pid, b.pid);
			case User: return order(a.uid, b.uid);
			case State: return order(a.state, b.state);
			case Cpu: return order(a.pct, b.pct);
			case Wait: return order(a.wait, b.wait);
			case Memory: return order(a.mib, b.mib);
			case Threads: return order(a.threads, b.threads);
			case Read: return order(a.rd, b.rd);
			case Write: return order(a.wr, b.wr);
			case Video: return order(a.gpu_mib, b.gpu_mib);
			default: return strcasecmp(a.name, b.name);
			}
		}
		bool before(const PulseProc& a, const PulseProc& b) const {
			int c = compare(a, b, column);
			if (!c)
				return a.pid < b.pid;
			return direction == Qt::AscendingOrder ? c < 0 : c > 0;
		}
		bool matches(const PulseProc& p) const {
			return filter.isEmpty() || QString::fromUtf8(p.name).contains(filter, Qt::CaseInsensitive) ||
			       QString::number(p.pid).contains(filter) || command(p).contains(filter, Qt::CaseInsensitive);
		}
		void rebuild() {
			rows.clear();
			std::vector<const PulseProc*> shown;
			for (const auto& p : snapshot)
				if ((kernel || !p.kernel) && (!mine || p.uid == pc.uid))
					shown.push_back(&p);
			if (mode == List) {
				for (auto p : shown)
					if (matches(*p))
						rows.push_back({*p});
				std::sort(rows.begin(), rows.end(), [this](const Row& a, const Row& b) { return before(a.p, b.p); });
			} else if (mode == Groups) {
				std::map<std::string, Row> groups;
				for (auto p : shown) {
					if (!filter.isEmpty() && !QString::fromUtf8(p->name).contains(filter, Qt::CaseInsensitive))
						continue;
					auto found = groups.find(p->name);
					if (found == groups.end()) {
						groups[p->name] = {*p};
						continue;
					}
					PulseProc& g = found->second.p;
					found->second.members++;
					g.pct += p->pct;
					g.mib += p->mib;
					if (p->wait >= 0)
						g.wait = std::max(0., g.wait) + p->wait;
					g.threads += p->threads;
					g.seconds += p->seconds;
					if (g.uid != p->uid)
						g.uid = -1;
					if (p->rd >= 0)
						g.rd = std::max(0., g.rd) + p->rd;
					if (p->wr >= 0)
						g.wr = std::max(0., g.wr) + p->wr;
					if (p->gpu_mib >= 0)
						g.gpu_mib = std::max(0., g.gpu_mib) + p->gpu_mib;
				}
				for (auto& g : groups)
					rows.push_back(g.second);
				std::sort(rows.begin(), rows.end(), [this](const Row& a, const Row& b) { return before(a.p, b.p); });
			} else {
				QHash<int, int> index;
				for (int i = 0; i < int(shown.size()); i++)
					index[shown[i]->pid] = i;
				std::vector<std::vector<int>> children(shown.size());
				std::vector<int> roots;
				std::vector<char> keep(shown.size(), filter.isEmpty());
				for (int i = 0; i < int(shown.size()); i++) {
					auto parent = index.constFind(shown[i]->ppid);
					if (parent == index.constEnd() || *parent == i)
						roots.push_back(i);
					else
						children[*parent].push_back(i);
				}
				if (!filter.isEmpty()) // A match keeps its chain of parents so its place stays visible.
					for (int i = 0; i < int(shown.size()); i++)
						if (matches(*shown[i]))
							for (int at = i, hops = 0; at >= 0 && !keep[at] && hops < 256; hops++) {
								keep[at] = 1;
								auto parent = index.constFind(shown[at]->ppid);
								at = parent == index.constEnd() || *parent == at ? -1 : *parent;
							}
				auto sorted = [&](std::vector<int>& list) {
					std::sort(list.begin(), list.end(), [&](int a, int b) { return before(*shown[a], *shown[b]); });
				};
				sorted(roots);
				std::vector<std::pair<int, int>> stack;
				for (auto it = roots.rbegin(); it != roots.rend(); ++it)
					stack.push_back({*it, 0});
				while (!stack.empty()) {
					auto [i, depth] = stack.back();
					stack.pop_back();
					if (!keep[i])
						continue;
					rows.push_back({*shown[i], std::min(depth, 12)});
					sorted(children[i]);
					for (auto it = children[i].rbegin(); it != children[i].rend(); ++it)
						stack.push_back({*it, depth + 1});
				}
			}
		}

	public:
		std::vector<Row> rows;
		int column = Cpu;
		Qt::SortOrder direction = Qt::DescendingOrder;
		Mode mode = List;
		bool kernel = false, mine = false;
		QString filter;
		Model(Machine& pc, QObject* parent) : QAbstractTableModel(parent), pc(pc) {}
		QString user(int id) const {
			if (id < 0)
				return "–";
			auto found = users.constFind(id);
			if (found != users.constEnd())
				return *found;
			return users[id] = pc.user(id);
		}
		QString command(const PulseProc& p) const {
			if (p.kernel)
				return {};
			quint64 key = (quint64(p.pid) << 40) ^ p.start;
			auto found = commands.constFind(key);
			if (found != commands.constEnd())
				return *found;
			if (commands.size() > 6000)
				commands.clear();
			return commands[key] = pc.command(p.pid, p.start);
		}
		static QString state(char c) {
			switch (c) {
			case 'R': return "Running";
			case 'S': return "Sleeping";
			case 'D': return "Waiting on disk";
			case 'I': return "Idle";
			case 'Z': return "Zombie";
			case 'T': return "Suspended";
			case 't': return "Traced";
			default: return QString(QChar(c));
			}
		}
		void update(bool sample) {
			beginResetModel();
			if (sample) {
				snapshot.clear();
				if (pc.data.np > 0)
					snapshot.assign(pc.data.procs, pc.data.procs + pc.data.np);
			}
			rebuild();
			endResetModel();
		}
		int total() const {
			return int(snapshot.size());
		}
		const Row* row(int r) const {
			return r >= 0 && r < int(rows.size()) ? &rows[r] : nullptr;
		}
		// Identity that survives a refresh: the name for a group, otherwise the PID.
		QString key(const Row& r) const {
			return mode == Groups ? QString::fromUtf8(r.p.name) : QString::number(r.p.pid);
		}
		int find(const QString& wanted) const {
			for (int r = 0; r < int(rows.size()); r++)
				if (key(rows[r]) == wanted)
					return r;
			return -1;
		}
		int rowCount(const QModelIndex& parent = {}) const override {
			return parent.isValid() ? 0 : int(rows.size());
		}
		int columnCount(const QModelIndex& parent = {}) const override {
			return parent.isValid() ? 0 : Count;
		}
		void sort(int key, Qt::SortOrder order) override {
			if (key < 0 || key >= Count)
				return;
			beginResetModel();
			column = key;
			direction = order;
			rebuild();
			endResetModel();
		}
		QVariant headerData(int key, Qt::Orientation axis, int role) const override {
			static const char* titles[] = {"Process", "PID",    "User",    "State",        "CPU %", "CPU wait", "Memory",
			                               "Threads", "Read", "Write", "Video memory", "Command line"};
			static const char* tips[] = {"", "", "", "", "100 % is one logical CPU",
			                             "Time threads were ready to run but had to queue. 100 % is one waiting thread.", "Resident memory, including shared pages",
			                             "", "Disk bytes read per second, readable for your own processes",
			                             "Disk bytes written per second, readable for your own processes",
			                             "Reported by the NVIDIA driver", ""};
			if (axis != Qt::Horizontal || key < 0 || key >= Count)
				return {};
			if (role == Qt::DisplayRole)
				return QString::fromLatin1(titles[key]);
			if (role == Qt::TextAlignmentRole)
				return int(Qt::AlignVCenter | (left(key) ? Qt::AlignLeft : Qt::AlignRight));
			if (role == Qt::ToolTipRole && tips[key][0])
				return QString::fromLatin1(tips[key]);
			return {};
		}
		static bool left(int column) {
			return column == Name || column == User || column == State || column == Command;
		}
		QVariant data(const QModelIndex& idx, int role) const override {
			const Row* r = row(idx.row());
			if (!idx.isValid() || !r)
				return {};
			const PulseProc& p = r->p;
			bool group = mode == Groups;
			if (role == Qt::TextAlignmentRole)
				return int(Qt::AlignVCenter | (left(idx.column()) ? Qt::AlignLeft : Qt::AlignRight));
			if (role == Qt::UserRole && idx.column() == Cpu)
				return p.pct;
			if (role == Qt::ForegroundRole && (idx.column() == Command || idx.column() == State || idx.column() == User))
				return QBrush(ui::ink2);
			if (role == Qt::ToolTipRole)
				return group ? QString("%1 processes named %2").arg(r->members).arg(p.name) : command(p);
			if (role != Qt::DisplayRole)
				return {};
			switch (idx.column()) {
			case Name: {
				QString name = QString::fromUtf8(p.name);
				if (mode == Tree && r->depth)
					return QString(r->depth * 3 - 2, QChar(0x2002)) + "└ " + name;
				return name;
			}
			case Pid: return group ? QString("× %1").arg(r->members) : QString::number(p.pid);
			case User: return user(p.uid);
			case State: return group ? QString() : state(p.state);
			case Cpu: return QString::number(p.pct, 'f', 1);
			case Wait: return p.wait < 0 ? QString("–") : ui::fmt(p.wait, " %");
			case Memory: return ui::mib(p.mib);
			case Threads: return p.threads;
			case Read: return p.rd < 0 ? QString("–") : ui::rate(p.rd);
			case Write: return p.wr < 0 ? QString("–") : ui::rate(p.wr);
			case Video: return p.gpu_mib < 0 ? QString() : ui::mib(p.gpu_mib);
			case Command: return group ? QString() : command(p);
			}
			return {};
		}
	};

	class CpuBar final : public QStyledItemDelegate {
	public:
		using QStyledItemDelegate::QStyledItemDelegate;
		void paint(QPainter* p, const QStyleOptionViewItem& o, const QModelIndex& idx) const override {
			QStyledItemDelegate::paint(p, o, idx);
			const double pct = idx.data(Qt::UserRole).toDouble();
			if (pct <= 0)
				return;
			QRect bar = o.rect.adjusted(6, 0, -6, -3);
			bar.setTop(bar.bottom() - 1);
			bar.setWidth(qMax(2, qRound(bar.width() * qMin(pct / 100., 1.))));
			p->fillRect(bar, ui::blue);
		}
	};

	Model* model = new Model(pc, this);
	QTableView* table = new QTableView(this);
	QLineEdit* search = new QLineEdit(this);
	QComboBox* view = new QComboBox(this);
	QCheckBox *mine = new QCheckBox("Only mine", this), *kernel = new QCheckBox("Kernel threads", this);
	QLabel *count = label("", "dim"), *about = label(), *note = label("", "dim");
	QPushButton *terminate = new QPushButton("Terminate"), *force = new QPushButton("Force stop"),
	            *suspend = new QPushButton("Suspend");
	Ring when, cpu, memory;
	Plot *cpuPlot, *memoryPlot;
	QString tracked;
	bool populating = false;

	const Row* current() const {
		return model->row(table->currentIndex().row());
	}
	void populate(bool sample) {
		int scroll = table->verticalScrollBar()->value();
		const Row* before = current();
		QString key = before ? model->key(*before) : QString();
		populating = true; // Restoring the selection must not look like a new choice.
		model->update(sample);
		int row = key.isEmpty() ? -1 : model->find(key);
		if (row >= 0)
			table->selectRow(row);
		populating = false;
		table->verticalScrollBar()->setValue(sample ? scroll : 0);
		count->setText(QString("%1 of %2 shown").arg(model->rowCount()).arg(model->total()));
		detail(sample);
	}
	void detail(bool sample) {
		if (populating)
			return;
		const Row* r = current();
		QString key = r ? model->key(*r) : QString();
		if (key != tracked) {
			tracked = key;
			when.clear();
			cpu.clear();
			memory.clear();
			note->clear();
		}
		bool single = r && model->mode != Groups, own = single && (r->p.uid == pc.uid || pc.uid == 0);
		for (auto b : {terminate, force, suspend}) {
			b->setEnabled(own && r->p.pid > 1);
			b->setToolTip(single && !own ? "This process belongs to another user" : "");
		}
		suspend->setText(single && r->p.state == 'T' ? "Resume" : "Suspend");
		if (!r) {
			about->setText(ui::dim("Select a process to see its details."));
			cpuPlot->update();
			memoryPlot->update();
			return;
		}
		if (sample) {
			when.push(QDateTime::currentMSecsSinceEpoch() / 1000.);
			cpu.push(r->p.pct);
			memory.push(r->p.mib * 1048576);
		}
		const PulseProc& p = r->p;
		auto line = [](const QString& k, const QString& v) {
			return QString("<tr><td style='color:%1;padding-right:14px'>%2</td><td>%3</td></tr>").arg(ui::hex(ui::ink2), k, v);
		};
		QString text = QString("<span style='font-size:15px;font-weight:600'>%1</span>").arg(QString::fromUtf8(p.name).toHtmlEscaped());
		text += "<table cellspacing='0' cellpadding='1'>";
		if (model->mode == Groups) {
			text += line("Processes", QString::number(r->members));
			text += line("Threads", QString::number(p.threads));
			text += line("CPU time", ui::span(p.seconds));
		} else {
			QString parent = "–";
			for (const auto& other : model->rows)
				if (other.p.pid == p.ppid)
					parent = QString("%1 (%2)").arg(QString::fromUtf8(other.p.name).toHtmlEscaped()).arg(p.ppid);
			if (parent == "–" && p.ppid > 0)
				parent = QString::number(p.ppid);
			double age = data.up - double(p.start) / pc.hz;
			text += line("PID", QString("%1 &nbsp;%2").arg(p.pid).arg(ui::dim("parent " + parent)));
			text += line("Owner", QString("%1 &nbsp;%2").arg(model->user(p.uid), ui::dim(Model::state(p.state).toLower())));
			text += line("Running for", QString("%1 &nbsp;%2").arg(ui::span(std::max(0., age)), ui::dim("CPU time " + ui::span(p.seconds))));
			text += line("Threads", QString("%1 &nbsp;%2").arg(p.threads).arg(ui::dim(QString("nice %1").arg(p.nice))));
			QString command = model->command(p);
			if (!command.isEmpty())
				text += line("Command", command.left(150).toHtmlEscaped() + (command.size() > 150 ? "…" : ""));
		}
		about->setText(text + "</table>");
		cpuPlot->update();
		memoryPlot->update();
	}
	void send(int sig, const QString& verb) {
		const Row* r = current();
		if (!r || model->mode == Groups || r->p.pid <= 1)
			return;
		const int pid = r->p.pid;
		const unsigned long long start = r->p.start;
		const QString name = QString::fromUtf8(r->p.name);
		if (sig == SIGTERM || sig == SIGKILL) {
			QMessageBox box(QMessageBox::Warning, "Cachy Pulse", QString("%1 %2 (PID %3)%4?").arg(verb, name).arg(pid).arg(pc.local() ? QString() : " on " + pc.name),
			                QMessageBox::Cancel, this);
			box.setInformativeText(sig == SIGKILL ? "The program stops at once and cannot save its work."
			                                      : "The program is asked to close. Unsaved work may be lost.");
			auto go = box.addButton(verb, QMessageBox::DestructiveRole);
			box.exec();
			if (box.clickedButton() != go)
				return;
		}
		QPointer<QLabel> says = note; // The answer may come after this page has gone.
		pc.signal(pid, start, sig, [says, verb, name, pid](int result) {
			if (!says)
				return;
			if (result == -1)
				says->setText(QString("%1 (PID %2) has already exited.").arg(name).arg(pid));
			else if (result)
				says->setText(QString("%1 failed for %2 (PID %3): %4.").arg(verb, name).arg(pid).arg(result == -2 ? "the PC is not connected" : strerror(result)));
			else
				says->setText(QString("%1 sent to %2 (PID %3).").arg(verb, name).arg(pid));
		});
	}
	void menu(const QPoint& at) {
		const Row* r = current();
		if (!r)
			return;
		QMenu m(this);
		const QString name = QString::fromUtf8(r->p.name);
		if (model->mode == Groups) {
			m.addAction(QString("List the %1 processes named %2").arg(r->members).arg(name), [this, name] {
				search->setText(name);
				view->setCurrentIndex(List);
			});
		} else {
			bool own = r->p.uid == pc.uid || pc.uid == 0;
			const int pid = r->p.pid;
			const QString command = model->command(r->p);
			m.addAction("Terminate", [this] { send(SIGTERM, "Terminate"); })->setEnabled(own);
			m.addAction("Force stop", [this] { send(SIGKILL, "Force stop"); })->setEnabled(own);
			if (r->p.state == 'T')
				m.addAction("Resume", [this] { send(SIGCONT, "Resume"); })->setEnabled(own);
			else
				m.addAction("Suspend", [this] { send(SIGSTOP, "Suspend"); })->setEnabled(own);
			m.addSeparator();
			m.addAction("Copy PID", [pid] { QGuiApplication::clipboard()->setText(QString::number(pid)); });
			m.addAction("Copy command line", [command] { QGuiApplication::clipboard()->setText(command); })
			    ->setEnabled(!command.isEmpty());
			m.addAction(QString("Show only %1").arg(name), [this, name] { search->setText(name); });
		}
		m.exec(table->viewport()->mapToGlobal(at));
	}

public:
	explicit Processes(Machine& pc) : Page(pc) {
		setObjectName("page");
		auto layout = new QVBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(12);
		auto tools = new QHBoxLayout;
		tools->setSpacing(12);
		search->setPlaceholderText("Filter by name, PID or command line");
		search->setClearButtonEnabled(true);
		view->addItems({"List", "Tree", "Grouped by name"});
		view->setToolTip("How processes are arranged");
		tools->addWidget(search, 1);
		tools->addWidget(view);
		tools->addWidget(mine);
		tools->addWidget(kernel);
		tools->addWidget(count);
		layout->addLayout(tools);

		auto frame = new QFrame;
		frame->setObjectName("card");
		auto inner = new QVBoxLayout(frame);
		inner->setContentsMargins(6, 6, 6, 6);
		inner->addWidget(table);
		layout->addWidget(frame, 1);
		table->setModel(model);
		table->setItemDelegateForColumn(Cpu, new CpuBar(table));
		table->setSelectionMode(QAbstractItemView::SingleSelection);
		table->setSelectionBehavior(QAbstractItemView::SelectRows);
		table->setShowGrid(false);
		table->setAlternatingRowColors(true);
		table->setWordWrap(false);
		table->setTextElideMode(Qt::ElideRight);
		table->setContextMenuPolicy(Qt::CustomContextMenu);
		table->verticalHeader()->hide();
		table->verticalHeader()->setDefaultSectionSize(qMax(28, fontMetrics().height() + 10));
		auto header = table->horizontalHeader();
		header->setMinimumSectionSize(56);
		header->setSectionResizeMode(Command, QHeaderView::Stretch);
		const int widths[] = {176, 70, 80, 84, 92, 84, 84, 70, 86, 86, 108};
		for (int c = Name; c < Command; c++)
			table->setColumnWidth(c, widths[c]);
		header->setSortIndicator(Cpu, Qt::DescendingOrder);
		table->setSortingEnabled(true);

		auto panel = new QFrame;
		panel->setObjectName("card");
		panel->setFixedHeight(204);
		auto row = new QHBoxLayout(panel);
		row->setContentsMargins(16, 12, 16, 12);
		row->setSpacing(18);
		auto text = new QVBoxLayout;
		about->setTextFormat(Qt::RichText);
		about->setWordWrap(true);
		about->setAlignment(Qt::AlignTop | Qt::AlignLeft);
		about->setTextInteractionFlags(Qt::TextSelectableByMouse);
		text->addWidget(about, 1);
		text->addWidget(note);
		row->addLayout(text, 5);
		cpuPlot = new Plot(store, Plot::Auto, 100, [](double v) { return ui::num(v, 0) + " %"; }, 96);
		cpuPlot->time = &when;
		cpuPlot->add(cpu, ui::blue, "CPU");
		cpuPlot->select();
		cpuPlot->source = &store.cpu;
		cpuPlot->pid = [this] {
			const Row* r = current();
			return r && model->mode != Groups ? r->p.pid : 0;
		};
		memoryPlot = new Plot(store, Plot::Bytes, 1048576, [](double v) { return ui::bytes(v); }, 96);
		memoryPlot->time = &when;
		memoryPlot->add(memory, ui::violet, "Memory");
		const std::pair<const char*, Plot*> plots[] = {{"CPU, 100 % is one logical CPU", cpuPlot}, {"Memory", memoryPlot}};
		for (const auto& [caption, plot] : plots) {
			auto box = new QVBoxLayout;
			box->setSpacing(4);
			box->addWidget(label(caption, "dim"));
			box->addWidget(plot, 1);
			row->addLayout(box, 3);
		}
		auto buttons = new QVBoxLayout;
		buttons->setSpacing(8);
		force->setObjectName("danger");
		for (auto b : {terminate, force, suspend})
			buttons->addWidget(b);
		buttons->addStretch();
		row->addLayout(buttons);
		layout->addWidget(panel);

		connect(search, &QLineEdit::textChanged, this, [this](const QString& text) {
			model->filter = text.trimmed();
			populate(false);
		});
		connect(view, &QComboBox::currentIndexChanged, this, [this](int i) {
			model->mode = Mode(i);
			table->clearSelection();
			table->setCurrentIndex({});
			populate(false);
		});
		connect(mine, &QCheckBox::toggled, this, [this](bool on) {
			model->mine = on;
			populate(false);
		});
		connect(kernel, &QCheckBox::toggled, this, [this](bool on) {
			model->kernel = on;
			populate(false);
		});
		connect(table->selectionModel(), &QItemSelectionModel::currentRowChanged, this, [this] { detail(false); });
		connect(table, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) { menu(at); });
		connect(terminate, &QPushButton::clicked, this, [this] { send(SIGTERM, "Terminate"); });
		connect(force, &QPushButton::clicked, this, [this] { send(SIGKILL, "Force stop"); });
		connect(suspend, &QPushButton::clicked, this, [this] {
			const Row* r = current();
			if (r && r->p.state == 'T')
				send(SIGCONT, "Resume");
			else
				send(SIGSTOP, "Suspend");
		});
	}
	void refresh() {
		populate(true);
	}
	void focusFilter() {
		search->setFocus();
		search->selectAll();
	}
	// Test hooks.
	void setView(int mode) {
		view->setCurrentIndex(mode);
	}
	void selectFirst() {
		if (model->rowCount())
			table->selectRow(0);
	}
};
