#include "nav.h"
#include "update.h"
#include "single.h"
#include "settings.h"
#include "view.h"
#include "wizard.h"

namespace {
// Fusion with a check box that stays visible on the dark cards.
class Style : public QProxyStyle {
public:
	Style() : QProxyStyle("Fusion") {}
	int pixelMetric(PixelMetric metric, const QStyleOption* option, const QWidget* widget) const override {
		if (metric == PM_IndicatorWidth || metric == PM_IndicatorHeight)
			return 16;
		return QProxyStyle::pixelMetric(metric, option, widget);
	}
	void drawPrimitive(PrimitiveElement element, const QStyleOption* option, QPainter* p, const QWidget* widget) const override {
		if (element != PE_IndicatorCheckBox)
			return QProxyStyle::drawPrimitive(element, option, p, widget);
		bool on = option->state & State_On;
		QRectF box = QRectF(option->rect).adjusted(0.5, 0.5, -0.5, -0.5);
		p->save();
		p->setRenderHint(QPainter::Antialiasing);
		p->setOpacity(option->state & State_Enabled ? 1 : 0.45);
		p->setPen(QPen(on ? ui::accent : option->state & State_MouseOver ? ui::accent : ui::ink3, 1));
		p->setBrush(on ? ui::accent : ui::surface);
		p->drawRoundedRect(box, 4, 4);
		if (on) {
			p->setPen(QPen(ui::page, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
			p->drawPolyline(QPolygonF({QPointF(box.left() + box.width() * 0.24, box.center().y() + 0.5),
			                           QPointF(box.left() + box.width() * 0.43, box.bottom() - box.height() * 0.27),
			                           QPointF(box.right() - box.width() * 0.22, box.top() + box.height() * 0.3)}));
		}
		p->restore();
	}
};
// Hides to the tray on close when the user asked for that.
class Window : public QWidget {
public:
	std::function<bool()> stay;

protected:
	void closeEvent(QCloseEvent* e) override {
		if (stay && stay()) {
			e->ignore();
			hide();
			return;
		}
		e->accept();
		QCoreApplication::quit();
	}
};
// Tray icon that shows the CPU temperature as a number.
QIcon reading(double celsius) {
	QPixmap pm(64, 64);
	pm.fill(Qt::transparent);
	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing);
	p.setPen(Qt::NoPen);
	p.setBrush(celsius >= 93 ? ui::critical : celsius >= 85 ? ui::warning : ui::surface);
	p.drawRoundedRect(QRectF(1, 1, 62, 62), 14, 14);
	QFont f;
	f.setPixelSize(38);
	f.setWeight(QFont::DemiBold);
	p.setFont(f);
	p.setPen(celsius >= 85 && celsius < 93 ? ui::page : ui::ink);
	p.drawText(pm.rect(), Qt::AlignCenter, celsius < 0 ? "–" : QString::number(qRound(celsius)));
	return QIcon(pm);
}
// One PC in the tab bar.
struct Tab {
	std::unique_ptr<Remote> remote; // Empty for this PC
	Machine* pc = nullptr;
	QStackedWidget* holder = nullptr;
	Waiting* waiting = nullptr;
	View* view = nullptr;
};
} // namespace

int main(int argc, char** argv) {
	const QString token = qEnvironmentVariable("XDG_ACTIVATION_TOKEN"); // Qt uses it up.
	QApplication app(argc, argv);
	app.setApplicationName("Cachy Pulse");
	const bool asking = qEnvironmentVariableIsSet(PULSE_ASKPASS); // Started by ssh, see setup.h
#ifdef PULSE_TEST
	app.setOrganizationName("cachy-pulse-test");
	QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, QDir::currentPath() + "/shots/settings");
#else
	app.setOrganizationName("cachy-pulse");
#endif
	app.setDesktopFileName("cachy-pulse");
	app.setWindowIcon(QIcon(sharedFile("icons/hicolor/scalable/apps/cachy-pulse.svg")));
	if (argc > 1 && !asking && !qstrcmp(argv[1], "--list-plugins")) {
		for (const Plugin& p : loadPlugins())
			std::puts(p.id.toUtf8().constData());
		return 0;
	}
	Single single;
#ifndef PULSE_TEST
	if (!asking && !single.first(token, app.arguments().contains("--plugins")))
		return 0;
#endif
	app.setStyle(new Style);
	QPalette dark;
	dark.setColor(QPalette::Window, ui::page);
	dark.setColor(QPalette::WindowText, ui::ink);
	dark.setColor(QPalette::Base, ui::surface);
	dark.setColor(QPalette::AlternateBase, ui::raised);
	dark.setColor(QPalette::Text, ui::ink);
	dark.setColor(QPalette::Button, ui::raised);
	dark.setColor(QPalette::ButtonText, ui::ink);
	dark.setColor(QPalette::Highlight, QColor("#28505a"));
	dark.setColor(QPalette::HighlightedText, ui::ink);
	dark.setColor(QPalette::PlaceholderText, ui::ink3);
	dark.setColor(QPalette::Disabled, QPalette::Text, ui::ink3);
	dark.setColor(QPalette::Disabled, QPalette::WindowText, ui::ink3);
	dark.setColor(QPalette::Disabled, QPalette::ButtonText, ui::ink3);
	app.setPalette(dark);
	app.setStyleSheet(ui::stylesheet);
	if (asking)
		return Question(argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString()).ask();
	QSettings settings;

#ifdef PULSE_TEST
	// Clicks through the wizard against a real SSH server, see wizard-test.sh.
	if (qEnvironmentVariableIsSet("PULSE_TEST_WIZARD")) {
		AddWizard w(nullptr);
		w.host->setText(qEnvironmentVariable("PULSE_TEST_WIZARD").section(',', 0, 0));
		w.user->setText(qEnvironmentVariable("PULSE_TEST_WIZARD").section(',', 1, 1));
		QTimer click;
		int last = -1;
		QObject::connect(&click, &QTimer::timeout, [&] {
			if (w.busy())
				return;
			// A step that did not lead on is where it ends.
			if (w.step() == last || w.done) {
				std::puts(w.said().toUtf8().constData());
				return app.exit(w.done ? 0 : 1);
			}
			last = w.step();
			if (last == AddWizard::Check && !w.ready)
				return;
			w.next->click();
		});
		w.show();
		click.start(100);
		return app.exec();
	}
	// Updates a PC that the wizard has set up, and the same again with one that is not there.
	if (qEnvironmentVariableIsSet("PULSE_TEST_UPDATE")) {
		const QStringList to = qEnvironmentVariable("PULSE_TEST_UPDATE").split(',');
		Remote remote({"", to[0], to.value(1), setup::keyFile()});
		QWidget parent;
		std::vector<Updater::Target> targets;
		if (to.size() > 2)
			targets.push_back({"Gone", {"", to[2], to[1], ""}, [] { return nullptr; }});
		targets.push_back({"There", remote.address, [&] { return &remote; }});
		auto job = new Updater(&parent, loadPlugins(), targets);
		job->finished = [&](bool good, const QString& report) {
			std::puts(report.toUtf8().constData());
			app.exit(!good);
		};
		QTimer::singleShot(0, job, [job] { job->run(); });
		return app.exec();
	}
#endif

#ifdef PULSE_TEST
	// Installs a plugin from a local list, see plugin-test.py.
	if (qEnvironmentVariableIsSet("PULSE_TEST_CATALOG")) {
		Plugins p(loadPlugins());
		QTimer wait;
		bool started = false;
		QObject::connect(&wait, &QTimer::timeout, [&] {
			if (p.busy())
				return;
			if (!started) {
				started = true;
				return p.download(qEnvironmentVariable("PULSE_TEST_INSTALL"));
			}
			std::puts(p.describe().toUtf8().constData());
			app.quit();
		});
		// "off": as without consent
		const QString mode = qEnvironmentVariable("PULSE_TEST_ONLINE", "on");
		p.allow(false);
		if (mode != "off")
			p.allow(true);
		if (mode == "off")
			p.check();
		wait.start(50);
		return app.exec();
	}
#endif
	pulse_init();
	pulse_tick(1);
	Machine here(pulse_data);
	here.name = "This PC";
	here.store.record();

	Window win;
	win.setObjectName("window");
	win.setWindowTitle("Cachy Pulse");
	auto outer = new QHBoxLayout(&win);
	outer->setContentsMargins(14, 14, 18, 12);
	outer->setSpacing(16);

	// Navigation.
	auto side = new QVBoxLayout;
	side->setSpacing(4);
	outer->addLayout(side);
	auto brand = label("<span style='color:#55dec7'>Cachy</span> Pulse", "brand");
	brand->setContentsMargins(10, 2, 10, 12);
	side->addWidget(brand);
	const auto plugins = loadPlugins();
	QStringList names = {"Overview", "Processor", "Graphics", "Processes", "Pressure", "Sensors", "Storage and network", "Flight recorder", "Alerts", "History"};
	for (const Plugin& p : plugins)
		names << p.title;
	auto tabs = new QButtonGroup(&win);
	auto nav = new Nav;
	for (int i = 0; i < names.size(); i++)
		tabs->addButton(nav->add(i < View::FirstPlugin ? names[i] : "plugin/" + plugins[i - View::FirstPlugin].id, names[i]), i);
	nav->load();
	side->addWidget(nav, 1);
	auto recording = label("", "dim");
	recording->setTextFormat(Qt::RichText);
	recording->setContentsMargins(10, 0, 0, 2);
	side->addWidget(recording);
	auto foot = label("", "dim");
	foot->setContentsMargins(10, 0, 0, 0);
	side->addWidget(foot);
	Settings options(&win, plugins);
	auto more = new QPushButton("Settings  ▴");
	more->setObjectName("nav");
	more->setCursor(Qt::PointingHandCursor);
	more->setToolTip("Options and plugins (Ctrl+,)");
	auto moreMenu = new QMenu(more);
	moreMenu->addAction("Settings", [&] { options.openAt(0); });
	moreMenu->addAction("Plugins", [&] { options.openAt(1); });
	QObject::connect(more, &QPushButton::clicked, [=] { moreMenu->popup(more->mapToGlobal(QPoint(0, -moreMenu->sizeHint().height() - 4))); });
	side->addWidget(more);
	QObject::connect(new QShortcut(QKeySequence("Ctrl+,"), &win), &QShortcut::activated, [&] { options.openAt(0); });

	// Header: what machine this is, then the controls that apply to every page.
	auto content = new QVBoxLayout;
	content->setSpacing(12);
	outer->addLayout(content, 1);
	auto strip = new QHBoxLayout;
	strip->setSpacing(6);
	auto bar = new QTabBar;
	bar->setExpanding(false);
	bar->setDrawBase(false);
	bar->setUsesScrollButtons(true);
	bar->setFocusPolicy(Qt::NoFocus);
	bar->setContextMenuPolicy(Qt::CustomContextMenu);
	bar->setCursor(Qt::PointingHandCursor);
	auto add = new QPushButton("+  Add PC");
	add->setObjectName("add");
	add->setCursor(Qt::PointingHandCursor);
	add->setToolTip("Watch another PC over SSH");
	strip->addWidget(bar);
	strip->addWidget(add);
	strip->addStretch();
	content->addLayout(strip);
	auto top = new QHBoxLayout;
	top->setSpacing(10);
	content->addLayout(top);
	auto heading = new QVBoxLayout;
	heading->setSpacing(1);
	auto title = label(names[0], "heading");
	auto info = label("", "dim");
	info->setTextFormat(Qt::PlainText);
	heading->addWidget(title);
	heading->addWidget(info);
	info->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); // Gives way to the controls.
	top->addLayout(heading, 1);
	auto alarm = new QPushButton;
	alarm->setCursor(Qt::PointingHandCursor);
	alarm->setToolTip("Open alerts");
	top->addWidget(alarm);
	auto status = label();
	status->setMinimumWidth(64);
	top->addWidget(status);
	auto range = new QComboBox;
	range->addItems({"Last minute", "Last 5 minutes", "Last 15 minutes", "Last hour"});
	range->setToolTip("Time shown by every graph");
	top->addWidget(range);
	auto speed = new QComboBox;
	speed->addItems({"Every 1 s", "Every 2 s", "Every 5 s", "Every 10 s"});
	speed->setToolTip("How often readings are taken");
	top->addWidget(speed);
	auto pause = new QPushButton("Pause");
	pause->setCheckable(true);
	pause->setToolTip("Ctrl+P");
	top->addWidget(pause);

	auto stack = new QStackedWidget;
	content->addWidget(stack, 1);
	std::vector<std::unique_ptr<Tab>> pcs;
	int page = 0;

	const int windows[] = {60, 300, 900, 3600}, seconds[] = {1, 2, 5, 10};
	QSystemTrayIcon tray;
	QMenu trayMenu;
	QTimer timer;
	int shownTemp = -1000;

	auto current = [&]() -> Tab& { return *pcs[std::max(0, bar->currentIndex())]; };
	auto local = [&]() -> View& { return *pcs[0]->view; };
	auto onScreen = [&] { return win.isVisible() && !win.isMinimized(); };
	// A mark beside the name tells the state of a PC whose tab is not open.
	// The user can have the warnings of a PC ignored. Its pages still show them, but nothing calls for attention.
	auto muteKey = [](const Machine& pc) { return pc.local() ? QString("this-pc") : pc.id; };
	QStringList mutedPcs = settings.value("muted").toStringList();
	auto muted = [&](const Tab& t) { return mutedPcs.contains(muteKey(*t.pc)); };
	auto marks = [&] {
		for (size_t i = 0; i < pcs.size(); i++) {
			const Tab& t = *pcs[i];
			bool off = t.remote && t.remote->state != Remote::Live, quiet = muted(t), critical = !quiet && t.view && t.view->critical(), firing = critical || (!quiet && t.view && t.view->alerts->active());
			QString text = QString(t.pc->name).replace('&', "&&");
			bar->setTabText(int(i), off ? "○  " + text : firing ? "▲  " + text : text);
			bar->setTabTextColor(int(i), !off && firing ? critical ? QColor("#ff8a8b") : ui::warning : int(i) == bar->currentIndex() ? ui::accent : ui::ink2);
			bar->setTabToolTip(int(i), !t.remote ? QString("Read directly") : (off ? QString(t.remote->state == Remote::Connecting ? "Connecting" : "Not connected") : QString("Connected over SSH")) +
			                                           QString(quiet ? "\nIts warnings are ignored" : "") + "\nRight-click for more");
		}
	};
	auto render = [&]() {
		if (pcs.empty())
			return;
		Tab& t = current();
		const auto& s = t.pc->data;
		bool paused = pause->isChecked();
		marks();
		for (int i = 0; i < names.size(); i++) {
			const int at = nav->position(i);
			tabs->button(i)->setToolTip((at >= 0 && at < 10 ? QString("Ctrl+%1. ").arg((at + 1) % 10) : QString()) + "Drag to move");
		}
		for (size_t i = 0; i < plugins.size(); i++) {
			auto b = tabs->button(View::FirstPlugin + int(i));
			b->setVisible(plugins[i].available());
			if (plugins[i].native)
				continue;
			const ReportPage* r = t.view ? t.view->reports[i] : nullptr;
			const Light light = r && !(t.remote && t.remote->state != Remote::Live) ? r->light : Light::None;
			b->setIcon(QIcon(lightMark(light, 10)));
			if (r && !r->summary.isEmpty())
				b->setToolTip("<qt>" + (lightWord(light) + ": " + r->summary).toHtmlEscaped() + "</qt>");
		}
		recording->setText(!t.remote && t.view->flight->recording() ? QString("<span style='color:%1'>● Recording</span>").arg(ui::hex(ui::good)) : QString());
		const bool off = t.remote && t.remote->state != Remote::Live;
		const bool late = t.remote && !off && !paused && t.remote->quiet() > seconds[speed->currentIndex()] + 4;
		status->setText(off ? t.remote->state == Remote::Connecting ? "○  Connecting" : "○  Not connected" : paused ? "Paused" : late ? "○  No readings" : "●  Live");
		status->setToolTip(off ? t.remote->message : late ? QString("The last reading came %1 ago").arg(ui::span(t.remote->quiet())) : QString());
		status->setStyleSheet(off || paused || late ? "color:#fbb315" : "color:#0aac23");
		alarm->setVisible(t.view);
		if (!t.view) {
			info->setText(t.remote->address.host);
			foot->setText("");
			return t.waiting->refresh();
		}
		QString about = QString("%1  ·  %2  ·  Linux %3").arg(s.hostname, s.model, s.kernel);
		info->setText(off ? "Last readings before the connection was lost  ·  " + about : about);
		const bool quiet = muted(t);
		int hours = int(s.up / 3600), firing = t.view->alerts->active();
		foot->setText(QString("Up %1 d %2 h\n%3").arg(hours / 24).arg(hours % 24).arg(QTime::currentTime().toString("HH:mm:ss")));
		alarm->setText(firing ? QString("▲  %1 alert%2").arg(firing).arg(firing > 1 ? "s" : "") + (quiet ? ", ignored" : "") : quiet ? "Alerts ignored" : "●  No alerts");
		alarm->setStyleSheet(firing && !quiet ? "color:#fbb315;border-color:#7a5a12;" : "color:#9aa7b8;");
		t.view->refresh();
	};
	// Per-process disk rates and CPU wait cost more, so they are read only where they are shown.
	auto detail = [&](const Tab& t) { return &t == &current() && page == View::ProcessesPage && onScreen() ? 2 : 1; };
	auto sample = [&]() {
		pulse_tick(detail(*pcs[0]));
		here.store.record();
		local().evaluate();
		if (tray.isVisible() && qRound(pulse_data.temps[0]) != shownTemp) {
			shownTemp = qRound(pulse_data.temps[0]);
			tray.setIcon(reading(pulse_data.temps[0]));
		}
		if (tray.isVisible())
			tray.setToolTip(QString("CPU %1 °C, %2 % busy\nMemory %3 of %4 GiB")
			                    .arg(pulse_data.temps[0], 0, 'f', 0)
			                    .arg(pulse_data.busy[0], 0, 'f', 0)
			                    .arg(pulse_data.used, 0, 'f', 1)
			                    .arg(pulse_data.ram, 0, 'f', 1));
		if (!onScreen())
			return;
		// Another PC redraws when its own reading arrives. Until then only its state can change.
		if (!current().remote || current().remote->state != Remote::Live || current().remote->quiet() > seconds[speed->currentIndex()] + 4)
			render();
		else
			marks();
	};
	auto update = [&]() {
		if (!pause->isChecked())
			sample();
	};
	auto levels = [&] {
		for (auto& t : pcs)
			if (t->remote)
				t->remote->setLevel(detail(*t));
	};
	// The same page stays open when the PC changes, which makes them easy to compare.
	auto open = [&](int i) {
		page = i;
		tabs->button(i)->setChecked(true);
		if (current().view)
			current().view->setCurrentIndex(i);
		title->setText(names[i]);
		settings.setValue("page", i);
		levels();
		render();
	};
	auto announce = [&](const QString& heading, const QString& body) {
		if (!options.notify->isChecked())
			return;
		if (tray.isVisible())
			tray.showMessage(heading, body, QSystemTrayIcon::Warning, 10000);
		else
			QProcess::startDetached("notify-send", {"-a", "Cachy Pulse", "-i", "utilities-system-monitor", heading, body});
	};
	// Puts the current agent and the probes of the plugins on another PC, and on all others that lack them. Keys keep the rights they have.
	bool updating = false;
	auto deploy = [&](Tab* t) {
		if (updating)
			return;
		const auto installed = loadPlugins(); // As they are on the disk, which is what gets copied
		std::vector<Updater::Target> targets;
		QStringList names;
		for (auto& p : pcs) {
			Tab* const other = p.get();
			if (!other->remote || (other != t && (other->remote->state != Remote::Live || !Updater::outdated(*other->remote, installed))))
				continue;
			names << other->pc->name;
			targets.push_back({other->pc->name, other->remote->address, [&pcs, other]() -> Remote* {
				                   for (auto& p : pcs)
					                   if (p.get() == other)
						                   return other->remote.get();
				                   return nullptr;
			                   }});
		}
		if (QMessageBox::question(&win, "Update " + names.join(", "),
		                          "This logs in to " + names.join(" and ") + " once, asking for the password if needed, and updates for that user:\n\n    ~/.local/bin/cachy-pulse-agent" + setup::plugins() +
		                              "\n\nThe key of Cachy Pulse can then start these parts and still nothing else. This PC will see what they report, such as log messages and the names of services and containers there.",
		                          QMessageBox::Ok | QMessageBox::Cancel, QMessageBox::Ok) != QMessageBox::Ok)
			return;
		updating = true;
		auto wait = new QProgressDialog(&win);
		wait->setWindowTitle("Cachy Pulse");
		wait->setCancelButton(nullptr);
		wait->setRange(0, 0);
		wait->setMinimumDuration(0);
		wait->setMinimumWidth(420);
		wait->show();
		auto job = new Updater(&win, installed, targets);
		job->progress = [wait](const QString& s) { wait->setLabelText(s); };
		job->finished = [&, wait](bool good, const QString& report) {
			updating = false;
			delete wait;
			auto box = new QMessageBox(good ? QMessageBox::Information : QMessageBox::Warning, "Cachy Pulse", good ? "Everything is up to date." : "Not every PC could be updated.", QMessageBox::Ok, &win);
			box->setAttribute(Qt::WA_DeleteOnClose);
			box->setTextFormat(Qt::PlainText);
			box->setInformativeText(report);
			box->open();
		};
		job->run();
	};
	auto build = [&](Tab& t) {
		t.view = new View(*t.pc, plugins);
		t.view->open = open;
		t.view->alerts->announce = [&, at = &t](const QString& heading, const QString& body) {
			if (!muted(*at))
				announce(heading, body);
		};
		for (size_t i = 0; i < plugins.size(); i++)
			if (ReportPage* r = t.view->reports[i]) {
				r->paused = [&] { return pause->isChecked(); };
				r->deploy = [&, at = &t] { deploy(at); };
				if (t.pc->local())
					r->others = [&, i] {
						QJsonArray list;
						for (auto& p : pcs)
							if (p->remote)
								list << QJsonObject{{"name", p->pc->name}, {"host", p->remote->address.host},
								                    {"report", p->view && p->remote->state == Remote::Live ? p->view->reports[i]->last : QJsonObject()}};
						return list;
					};
				r->changed = [&, r, at = &t, name = plugins[i].title](Light before) {
					if (r->light == Light::Bad && !muted(*at) && (before == Light::Good || before == Light::Warn))
						announce(at->pc->name + ": " + name, r->summary);
				};
			}
		t.view->setCurrentIndex(page);
		t.holder->addWidget(t.view);
		t.holder->setCurrentWidget(t.view);
	};
	auto demolish = [&](Tab& t) {
		if (!t.view)
			return;
		t.view->stalls->finish();
		delete t.view;
		t.view = nullptr;
	};
	std::function<void()> remember; // Saves the list of PCs
	auto attach = [&](const Address& address) {
		auto made = std::make_unique<Tab>();
		Tab* t = made.get();
		t->remote = std::make_unique<Remote>(address);
		t->pc = t->remote.get();
		t->pc->store.window = windows[std::max(0, range->currentIndex())];
		t->holder = new QStackedWidget;
		t->holder->addWidget(t->waiting = new Waiting(*t->remote));
		t->waiting->moved = [&] { remember(); };
		stack->addWidget(t->holder);
		pcs.push_back(std::move(made));
		bar->addTab(t->pc->name);
		t->remote->setInterval(seconds[std::max(0, speed->currentIndex())]);
		t->remote->setPaused(pause->isChecked());
		t->remote->sampled = [&, t](bool fresh) {
			if (fresh) {
				demolish(*t);
				t->pc->reset();
			}
			t->pc->store.record();
			if (!t->view)
				build(*t);
			t->view->evaluate();
			if (t == &current() && onScreen())
				render();
		};
		t->remote->changed = [&, t] {
			t->waiting->refresh();
			// Something the user has to settle takes the place of old readings. A short outage does not.
			if (t->view)
				t->holder->setCurrentWidget(t->remote->state == Remote::Offline && t->remote->problem != Remote::Network ? static_cast<QWidget*>(t->waiting) : t->view);
			if (onScreen())
				render();
		};
		t->remote->start();
	};
	auto store = [&] {
		std::vector<Address> list;
		for (auto& t : pcs)
			if (t->remote)
				list.push_back(t->remote->address);
		Address::save(settings, list);
		// A PC that was removed is not ignored if it comes back.
		QStringList kept;
		for (auto& t : pcs)
			if (muted(*t))
				kept << muteKey(*t->pc);
		settings.setValue("muted", mutedPcs = kept);
	};
	auto mute = [&](const Tab& t, bool on) {
		mutedPcs.removeAll(muteKey(*t.pc));
		if (on)
			mutedPcs << muteKey(*t.pc);
		settings.setValue("muted", mutedPcs);
		render();
	};
	remember = store;
	auto detach = [&](int i) {
		Tab* t = pcs[i].get();
		demolish(*t);
		// Leave the bar and the list in step before anything can redraw.
		QSignalBlocker quiet(bar);
		stack->removeWidget(t->holder);
		delete t->holder;
		bar->removeTab(i);
		pcs.erase(pcs.begin() + i);
	};
	auto choose = [&](int i) {
		if (i < 0 || i >= int(pcs.size()))
			return;
		stack->setCurrentWidget(pcs[i]->holder);
		open(page);
	};
	{
		auto t = std::make_unique<Tab>();
		t->pc = &here;
		t->holder = new QStackedWidget;
		stack->addWidget(t->holder);
		pcs.push_back(std::move(t));
		bar->addTab(here.name);
		build(*pcs[0]);
	}
	auto reveal = [&]() {
		win.show();
		win.setWindowState(win.windowState() & ~Qt::WindowMinimized);
		win.raise();
		win.activateWindow();
		render();
	};
	auto applyTray = [&]() {
		bool want = options.tray->isChecked() && QSystemTrayIcon::isSystemTrayAvailable();
		options.background->setEnabled(want);
		if (want && !tray.isVisible()) {
			tray.setIcon(reading(pulse_data.temps[0]));
			tray.show();
		} else if (!want && tray.isVisible())
			tray.hide();
	};

	QObject::connect(tabs, &QButtonGroup::idClicked, open);
	QObject::connect(alarm, &QPushButton::clicked, [&] { open(View::AlertsPage); });
	QObject::connect(bar, &QTabBar::currentChanged, choose);
	QObject::connect(add, &QPushButton::clicked, [&] {
		AddWizard wizard(&win);
		if (wizard.exec() != QDialog::Accepted)
			return;
		Address address = wizard.result();
		if (wizard.manual) {
			AddressDialog ask(&win);
			if (ask.exec() != QDialog::Accepted)
				return;
			address = ask.address();
		}
		attach(address);
		store();
		bar->setCurrentIndex(int(pcs.size()) - 1);
	});
	QObject::connect(bar, &QWidget::customContextMenuRequested, [&](const QPoint& at) {
		int i = bar->tabAt(at);
		if (i < 0)
			return;
		Tab* const t = pcs[i].get();
		QMenu m(&win);
		auto ignore = m.addAction("Ignore warnings from this PC");
		ignore->setCheckable(true);
		ignore->setChecked(muted(*t));
		QObject::connect(ignore, &QAction::toggled, [&, t](bool on) { mute(*t, on); });
		if (!i) {
			m.exec(bar->mapToGlobal(at));
			return;
		}
		m.addSeparator();
		auto again = m.addAction("Reconnect"), renew = m.addAction("Update the agent and plugins there"), edit = m.addAction("Edit"), remove = m.addAction("Remove"), uninstall = m.addAction("Remove, and uninstall there");
		auto chosen = m.exec(bar->mapToGlobal(at));
		if (chosen == again)
			t->remote->start();
		else if (chosen == renew)
			deploy(t);
		else if (chosen == edit) {
			AddressDialog ask(&win, t->remote->address);
			if (ask.exec() != QDialog::Accepted)
				return;
			// A changed address may be another PC, so begin again with an empty history.
			detach(i);
			attach(ask.address());
			store();
			bar->setCurrentIndex(int(pcs.size()) - 1);
			choose(bar->currentIndex());
		} else if (chosen == uninstall) {
			const QString name = t->pc->name, host = t->remote->address.host;
			setup::start(&win, t->remote->address, setup::Remove, [&, name, host, t](int code, const QString& said) {
				if (code) {
					QMessageBox::warning(&win, "Cachy Pulse", QString("%1 stays in the list, because uninstalling there failed:\n\n%2").arg(name, said));
					return;
				}
				for (int k = 1; k < int(pcs.size()); k++) // The tabs may have changed meanwhile.
					if (pcs[k].get() == t && t->remote->address.host == host) {
						detach(k);
						store();
						choose(bar->currentIndex());
						break;
					}
			});
		} else if (chosen == remove) {
			detach(i);
			store();
			choose(bar->currentIndex());
		}
	});
	QObject::connect(new QShortcut(QKeySequence("Esc"), &win), &QShortcut::activated, [&] {
		if (page == View::HistoryPage && current().view)
			current().view->past->leave();
	});
	for (int step : {1, -1})
		QObject::connect(new QShortcut(QKeySequence(step > 0 ? "Ctrl+Tab" : "Ctrl+Shift+Tab"), &win), &QShortcut::activated,
		                 [&, step] { bar->setCurrentIndex((bar->currentIndex() + step + bar->count()) % bar->count()); });
	QObject::connect(pause, &QPushButton::toggled, [&](bool checked) {
		pause->setText(checked ? "Resume" : "Pause");
		for (auto& t : pcs)
			if (t->remote)
				t->remote->setPaused(checked);
		if (checked) {
			timer.stop();
			render();
		} else {
			sample();
			timer.start();
		}
	});
	QObject::connect(speed, &QComboBox::currentIndexChanged, [&](int i) {
		timer.setInterval(seconds[i] * 1000);
		settings.setValue("interval", i);
		for (auto& t : pcs)
			if (t->remote)
				t->remote->setInterval(seconds[i]);
	});
	QObject::connect(range, &QComboBox::currentIndexChanged, [&](int i) {
		for (auto& t : pcs)
			t->pc->store.window = windows[i];
		settings.setValue("window", i);
		render();
	});
	QObject::connect(&timer, &QTimer::timeout, update);
	for (int i = 0; i < 10; i++)
		QObject::connect(new QShortcut(QKeySequence(QString("Ctrl+%1").arg((i + 1) % 10)), &win), &QShortcut::activated, [&, i] {
			if (nav->at(i) >= 0)
				open(nav->at(i));
		});
	QObject::connect(new QShortcut(QKeySequence("Ctrl+P"), &win), &QShortcut::activated, pause, &QPushButton::toggle);
	QObject::connect(new QShortcut(QKeySequence("Ctrl+Q"), &win), &QShortcut::activated, &app, &QCoreApplication::quit);
	QObject::connect(new QShortcut(QKeySequence("Ctrl+F"), &win), &QShortcut::activated, [&] {
		open(View::ProcessesPage);
		if (current().view)
			current().view->tasks->focusFilter();
	});

	trayMenu.addAction("Show Cachy Pulse", reveal);
	trayMenu.addAction("Pause or resume", pause, &QPushButton::toggle);
	trayMenu.addSeparator();
	trayMenu.addAction("Quit", &app, &QCoreApplication::quit);
	tray.setContextMenu(&trayMenu);
	QObject::connect(&tray, &QSystemTrayIcon::activated, [&](QSystemTrayIcon::ActivationReason why) {
		if (why != QSystemTrayIcon::Trigger)
			return;
		if (win.isVisible() && !win.isMinimized())
			win.hide();
		else
			reveal();
	});
	options.changed = applyTray;
	local().flight->changed = render;
	win.stay = [&] { return tray.isVisible() && options.background->isChecked(); };
	QObject::connect(&app, &QCoreApplication::aboutToQuit, [&] {
		for (auto& t : pcs)
			if (t->view)
				t->view->stalls->finish();
		settings.setValue("geometry", win.saveGeometry());
	});
	app.setQuitOnLastWindowClosed(false);

	speed->setCurrentIndex(std::clamp(settings.value("interval", 0).toInt(), 0, 3));
	range->setCurrentIndex(std::clamp(settings.value("window", 0).toInt(), 0, 3));
	timer.start(seconds[speed->currentIndex()] * 1000);
	int last = settings.value("page", 0).toInt(); // Its plugin may be gone
	if (last < 0 || last >= names.size() || (last >= View::FirstPlugin && !plugins[last - View::FirstPlugin].available()))
		last = 0;
	open(last);
	win.setMinimumSize(1120, 720);
	win.resize(QSize(1360, 900).boundedTo(app.primaryScreen()->availableSize() - QSize(40, 80)));
	if (settings.contains("geometry"))
		win.restoreGeometry(settings.value("geometry").toByteArray());
	applyTray();
#ifdef PULSE_TEST
	attach({"Agent", "agent", "", ""});
	if (!qEnvironmentVariableIsEmpty("PULSE_TEST_HOST")) // user@host,key
		attach({"SSH", qEnvironmentVariable("PULSE_TEST_HOST").section('@', 1).section(',', 0, 0), qEnvironmentVariable("PULSE_TEST_HOST").section('@', 0, 0),
		        qEnvironmentVariable("PULSE_TEST_HOST").section(',', 1)});
	attach({"Refused", "127.0.0.1", "nobody", "/dev/null"});
#else
	for (const Address& a : Address::load(settings))
		attach(a);
#endif
	options.plugins->relaunch = [&] {
		const QString image = qEnvironmentVariable("APPIMAGE");
		single.release(); // Or the new copy would only show this one.
		if (QProcess::startDetached(image.isEmpty() ? app.applicationFilePath() : image, {"--plugins"}))
			app.quit();
		else
			single.again();
	};
	single.show = [&](bool plugins) {
		reveal();
		if (plugins)
			options.openAt(1);
	};
	single.busy = [&] { return updating || app.activeModalWidget() || options.plugins->busy(); };
	single.quit = [&] {
		single.release();
		app.quit();
	};
	win.show();
	if (app.arguments().contains("--plugins"))
		options.openAt(1);
	QTimer::singleShot(250, &win, update);

#ifdef PULSE_TEST
	// Render every page off screen. Samples arrive quickly so the graphs have something to show.
	QDir().mkpath("shots");
	qputenv(PULSE_ASKPASS, "office-pc");
	for (auto [file, prompt] : {std::pair("50-identity", "The authenticity of host 'office-pc (10.0.0.5)' can't be established.\nED25519 key fingerprint is: SHA256:q2V0dXBleGFtcGxlZmluZ2VycHJpbnQxMjM0NTY3ODkwYWI\nThis key is not known by any other names.\nAre you sure you want to continue connecting (yes/no/[fingerprint])? "),
	                            std::pair("51-password", "user@office-pc's password: ")}) {
		Question q(prompt);
		q.adjustSize();
		q.grab().save(QString("shots/%1.png").arg(file));
	}
	qunsetenv(PULSE_ASKPASS);
	for (int i : {0, 1}) {
		options.openAt(i);
		options.grab().save(QString("shots/%1.png").arg(i ? "39-plugins" : "38-settings"));
	}
	options.close();
	{
		AddWizard w(&win);
		w.host->setText("office-pc");
		w.user->setText("sam");
		for (int i = 0; i < AddWizard::Steps; i++) {
			w.goTo(AddWizard::Step(i));
			w.grab().save(QString("shots/6%1-wizard.png").arg(i));
		}
	}
	win.resize(1360, 900);
	for (auto& t : pcs)
		t->pc->store.window = 20;
	View *v = &local(), *w = nullptr;
	timer.setInterval(150);
	struct Step {
		int page;
		const char* file;
		std::function<void()> before;
	};
	auto plots = [&](QWidget* page) {
		std::vector<Plot*> found;
		for (QWidget* w : page->findChildren<QWidget*>())
			if (auto p = dynamic_cast<Plot*>(w))
				found.push_back(p);
		return found;
	};
	// Real mouse events across the middle of a graph.
	auto drag = [&](const QList<QWidget*>& among, const Ring* ring, bool release) {
		for (QWidget* w : among) {
			auto p = dynamic_cast<Plot*>(w);
			if (!p || p->series.empty() || p->series[0].ring != ring)
				continue;
			auto send = [&](QEvent::Type type, double x) {
				QPointF at(p->width() * x, p->height() / 2.);
				QMouseEvent e(type, at, p->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
				QCoreApplication::sendEvent(p, &e);
			};
			send(QEvent::MouseButtonPress, 0.70);
			send(QEvent::MouseMove, 0.90);
			if (release)
				send(QEvent::MouseButtonRelease, 0.90);
			return;
		}
	};
	std::vector<Step> steps = {
	    {0, "01-overview", [] {}},
	    {0, "02-overview-hover", [&] { for (Plot* p : plots(v->overview)) p->hover = p->width() * 0.6; }},
	    {1, "03-processor", [&] { for (Plot* p : plots(v->overview)) p->hover = -1; }},
	    {2, "04-graphics", [] {}},
	    {3, "05-processes", [&] { v->tasks->selectFirst(); }},
	    {3, "06-processes-tree", [&] { v->tasks->setView(1); }},
	    {3, "07-processes-groups", [&] { v->tasks->setView(2); v->tasks->selectFirst(); }},
	    {4, "12-pressure", [] {}},
	    {5, "08-sensors", [] {}},
	    {6, "09-storage-network", [] {}},
	    {7, "10-flight-recorder", [] {}},
	    {8, "11-alerts", [] {}},
	    {1, "13-processor-drag", [&] { drag(v->processor->findChildren<QWidget*>(), &here.store.user, false); }},
	    {2, "14-graphics-selected", [&] { drag(v->graphics->findChildren<QWidget*>(), &here.store.gpu[0].busy, true); }},
	    {-1, "15-history-gpu", [] {}},
	    {-1, "16-history-cpu", [&] { v->past->live(); v->past->inspect(&here.store.cpu, 0); }},
	    {-1, "17-history-program", [&] { drag({v->past->graph()}, &here.store.cpu, true); }},
	    {-1, "18-history-program", [&] { v->past->selectRow(0); }},
	    {-1, "19-history-fans", [&] { v->past->choose("Fan speeds"); }},
	    {-1, "19-history-temperatures", [&] { v->past->choose("CPU and GPU temperature"); }},
	    {0, "20-agent-overview", [&] { bar->setCurrentIndex(1); w = current().view; }},
	    {3, "21-agent-processes", [&] { w->tasks->selectFirst(); }},
	    {4, "22-agent-pressure", [] {}},
	    {2, "23-agent-graphics", [&] { drag(w->graphics->findChildren<QWidget*>(), &current().pc->store.gpu[0].busy, true); }},
	    {-1, "24-agent-history", [] {}},
	    {7, "25-agent-recorder", [] {}},
	    {8, "26-agent-alerts", [] {}},
	    {0, "27-ssh", [&] { bar->setCurrentIndex(2); }},
	    {-1, "28-refused", [&] { bar->setCurrentIndex(bar->count() - 1); }},
	    {-1, "29-agent-lost", [&] { // Only the agent this test started
		     bar->setCurrentIndex(1);
		     QProcess::execute("pkill", {"-P", QString::number(getpid()), "cachy-pulse-age"});
	     }},
	    {-1, "30-agent-waiting", [] {}},
	    {-1, "31-agent-waiting", [] {}},
	    {-1, "32-agent-waiting", [] {}},
	    {-1, "33-agent-back", [] {}},
	    {0, "35-nav-dragged", [&] {
		     nav->restore();
		     // Alerts onto Processor, with real mouse events. Dragging must not open the page.
		     QWidget *b = tabs->button(View::AlertsPage), *to = tabs->button(1);
		     auto send = [&](QEvent::Type type, const QPoint& global) {
			     QMouseEvent e(type, QPointF(b->mapFromGlobal(global)), QPointF(global), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
			     QCoreApplication::sendEvent(b, &e);
		     };
		     const QPoint from = b->mapToGlobal(b->rect().center()), end = to->mapToGlobal(to->rect().center());
		     send(QEvent::MouseButtonPress, from);
		     for (int k = 1; k <= 20; k++)
			     send(QEvent::MouseMove, from + (end - from) * k / 20);
		     send(QEvent::MouseButtonRelease, end);
		     nav->move(0, 2);
		     nav->load(); // As at the next start
		     const int want[] = {View::AlertsPage, 1, 0, 2, 3};
		     for (int k = 0; k < 5; k++)
			     if (nav->at(k) != want[k] || page != 0)
				     qFatal("The pages were not moved as asked: place %d has page %d, open is %d", k, nav->at(k), page);
	     }},
	    {-1, "37-ignored", [&] {
		     // A report chooses among fixed commands. It cannot bring one, name a place that is no Btrfs, or act on another PC.
		     for (const QJsonObject& bad : {QJsonObject{{"kind", "rm"}, {"at", "/"}}, QJsonObject{{"kind", "btrfs-check"}, {"at", "/proc"}}, QJsonObject{{"kind", "btrfs-check"}, {"at", "--help"}},
		                                    QJsonObject{{"kind", "btrfs-check"}, {"at", "/; reboot"}}, QJsonObject{{"command", "reboot"}}, QJsonObject()})
			     if (!ReportPage::deed(bad, true).command.isEmpty())
				     qFatal("A report got a command through");
		     if (!ReportPage::deed({{"kind", "btrfs-check"}, {"at", "/"}}, false).command.isEmpty())
			     qFatal("A report of another PC may act here");
		     mute(*pcs[0], true);
		     mute(*pcs[1], true);
		     store();
		     if (settings.value("muted").toStringList().size() != 2 || bar->tabText(0).contains("▲") || bar->tabText(1).contains("▲"))
			     qFatal("An ignored PC still has a mark");
	     }},
	    {-1, "35-spark", [&] {
		     Spark s;
		     s.resize(200, 34);
		     s.name = [](double v) { return QString::number(v) + " tok/s"; };
		     auto point = [&](double x) {
			     QMouseEvent e(QEvent::MouseMove, QPointF(x, 10), QPointF(x, 10), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
			     QCoreApplication::sendEvent(&s, &e);
			     return s.stats();
		     };
		     if (!point(5).isEmpty())
			     qFatal("An empty graph has something to tell");
		     s.add(10);
		     QThread::msleep(60);
		     s.add(40);
		     const QString left = point(0), right = point(199);
		     s.grab();
		     if (!left.contains("<b>10 tok/s</b>") || !left.contains("Average 25 tok/s") || !left.contains("Highest 40 tok/s"))
			     qFatal("Wrong values under the pointer: %s", qPrintable(left));
		     QEvent away(QEvent::Leave);
		     QCoreApplication::sendEvent(&s, &away);
		     if (!s.stats().isEmpty() || right == left)
			     qFatal("The graph does not follow the pointer");
	     }},
	    {-1, "36-nav-restored", [&] {
		     nav->restore();
		     for (int k = 0; k < 10; k++)
			     if (nav->at(k) != k)
				     qFatal("The original order was not restored");
	     }},
	    {-1, "34-removed", [&] { detach(bar->count() - 1); detach(1); choose(bar->currentIndex()); }},
	};
	if (!plugins.empty()) {
		steps.clear();
		static QStringList files; // Keeps the names alive
		for (bool agent : {false, true})
			for (size_t i = 0; i < plugins.size(); i++)
				files << QString("%1-%2%3").arg(40 + int(files.size())).arg(plugins[i].id, agent ? "-agent" : "");
		static std::vector<QByteArray> names;
		for (const QString& f : files)
			names.push_back(f.toUtf8());
		for (size_t i = 0; i < names.size(); i++)
			steps.push_back({View::FirstPlugin + int(i % plugins.size()), names[i].constData(), [&, i] {
				                 bar->setCurrentIndex(i >= plugins.size());
				                 for (QTableWidget* t : current().view->currentWidget()->findChildren<QTableWidget*>().mid(0, 1))
					                 t->selectRow(0);
			                 }});
		steps.push_back({0, "59-plugin-overview", [&] {
			                 bar->setCurrentIndex(0);
			                 // Whatever these PCs report, ignoring one takes away its mark and nothing else.
			                 for (int k : {0, 1}) {
				                 mute(*pcs[k], false); // An earlier run may have left it on.
				                 const bool bad = pcs[k]->view && pcs[k]->view->critical();
				                 marks();
				                 if (bad != bar->tabText(k).contains("▲"))
					                 qFatal("The mark of a PC in trouble is wrong");
				                 mute(*pcs[k], true);
				                 if (bar->tabText(k).contains("▲") || (pcs[k]->view && pcs[k]->view->critical() != bad))
					                 qFatal("An ignored PC still has a mark");
			                 }
		                 }});
		ListDialog* dialog = nullptr;
		for (const Plugin& p : plugins)
			if (p.info.contains("settings") && !dialog) {
				dialog = new ListDialog(&win, p);
				dialog->ensurePolished();
				dialog->adjustSize();
				dialog->grab().save("shots/58-plugin-settings.png");
			}
	}
	size_t at = 0;
	auto shooter = new QTimer(&win);
	QObject::connect(shooter, &QTimer::timeout, [&, shooter] {
		static bool armed = false;
		if (at >= steps.size()) {
			shooter->stop();
			pause->click();
			speed->setCurrentIndex(1);
			pause->click();
			range->setCurrentIndex(2);
			win.close();
			return;
		}
		if (!armed) {
			if (steps[at].page >= 0)
				open(steps[at].page);
			steps[at].before();
			render();
			armed = true;
			return;
		}
		win.grab().save(QString("shots/%1.png").arg(steps[at].file));
		armed = false;
		at++;
	});
	QTimer::singleShot(4500, &win, [shooter] { shooter->start(450); });
#endif
	return app.exec();
}
