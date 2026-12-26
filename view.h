#pragma once
// Everything shown for one PC: its pages once readings exist, and the state of the connection before that.
#include "alerts.h"
#include "flight.h"
#include "graphics.h"
#include "overview.h"
#include "past.h"
#include "plugins.h"
#include "processes.h"
#include "processor.h"
#include "remote.h"
#include "sensors.h"
#include "setup.h"
#include "stalls.h"
#include "system.h"

// The pages of one PC.
class View : public QStackedWidget {
public:
	enum { ProcessesPage = 3, PressurePage = 4, AlertsPage = 8, HistoryPage = 9, PluginsPage = 10, FirstPlugin = 11 };
	Machine& pc;
	Overview* overview;
	Processor* processor;
	Graphics* graphics;
	Processes* tasks;
	Stalls* stalls;
	Sensors* sensors;
	System* machine;
	Flight* flight = nullptr; // Only for this PC
	Alerts* alerts;
	Past* past;
	Plugins* extras = nullptr; // Only for this PC
	int origin = 0; // Page to return to from a selection
	std::function<void(int)> open;

	explicit View(Machine& pc, const std::vector<const PulsePlugin*>& plugins = {}) : pc(pc) {
		addWidget(overview = new Overview(pc));
		addWidget(processor = new Processor(pc));
		addWidget(graphics = new Graphics(pc));
		addWidget(tasks = new Processes(pc));
		addWidget(stalls = new Stalls(pc));
		addWidget(sensors = new Sensors(pc));
		addWidget(machine = new System(pc));
		if (pc.local())
			addWidget(flight = new Flight(pc));
		else
			addWidget(elsewhere("Flight recorder", "The flight recorder controls and reviews recordings on this PC only. Choose the This PC tab to use it."));
		addWidget(alerts = new Alerts(pc));
		addWidget(past = new Past(pc));
		if (pc.local())
			addWidget(extras = new Plugins(pc, plugins));
		else
			addWidget(elsewhere("Plugins", "Plugins work on this PC only. Choose the This PC tab to use them."));
		for (const PulsePlugin* p : plugins)
			addWidget(pc.local() ? p->create() : elsewhere(p->title, "This page works on this PC only. Choose the This PC tab to use it."));

		past->leave = [this] {
			this->pc.store.from = this->pc.store.to = 0;
			past->live();
			open(origin);
		};
		pc.store.inspect = [this](const Ring* ring, int pid) {
			if (currentIndex() != HistoryPage)
				origin = currentIndex();
			else
				ring = nullptr; // Refining on the page itself keeps its graph.
			past->inspect(ring, pid);
			open(HistoryPage);
		};
		overview->showProcesses = [this] { open(ProcessesPage); };
		overview->showPressure = [this] { open(PressurePage); };
	}
	// Stands in for a page that exists only for this PC.
	static QWidget* elsewhere(const QString& title, const QString& why) {
		auto none = new QWidget;
		none->setObjectName("page");
		auto box = new QVBoxLayout(none);
		box->setContentsMargins(0, 0, 0, 0);
		auto card = new Card(title);
		card->body->addWidget(label(why, "dim"));
		box->addWidget(card);
		box->addStretch();
		return none;
	}
	// Run on every reading, whether or not this PC is on screen.
	void evaluate() {
		alerts->evaluate();
		stalls->evaluate();
		if (flight)
			flight->poll();
	}
	void refresh() {
		switch (currentIndex()) {
		case 0: overview->refresh(); break;
		case 1: processor->refresh(); break;
		case 2: graphics->refresh(); break;
		case 3: tasks->refresh(); break;
		case 4: stalls->refresh(); break;
		case 5: sensors->refresh(); break;
		case 6: machine->refresh(); break;
		case 7:
			if (flight)
				flight->refresh();
			break;
		case 8: alerts->refresh(); break;
		case 9: past->refresh(); break;
		case PluginsPage:
			if (extras)
				extras->refresh();
			break;
		}
		currentWidget()->update();
		for (QWidget* w : currentWidget()->findChildren<QWidget*>())
			if (dynamic_cast<Plot*>(w) || dynamic_cast<CoreGrid*>(w) || dynamic_cast<CoreHeat*>(w) || dynamic_cast<CoreBars*>(w))
				w->update();
	}
};

// Name, address and login of another PC.
class AddressDialog : public QDialog {
	QLineEdit *name = new QLineEdit, *host = new QLineEdit, *user = new QLineEdit, *key = new QLineEdit;

public:
	explicit AddressDialog(QWidget* parent, const Address& a = {}) : QDialog(parent) {
		setWindowTitle(a.host.isEmpty() ? "Add a PC" : "Edit " + a.title());
		auto form = new QFormLayout(this);
		form->setContentsMargins(18, 16, 18, 16);
		form->setVerticalSpacing(10);
		name->setText(a.name);
		name->setPlaceholderText("Optional");
		host->setText(a.host);
		host->setPlaceholderText("Address or host name");
		user->setText(a.user);
		user->setPlaceholderText("Same as here");
		key->setText(a.key);
		key->setPlaceholderText("Leave empty, setup makes one");
		key->setMinimumWidth(320);
		auto browse = new QPushButton("Browse");
		connect(browse, &QPushButton::clicked, this, [this] {
			QString file = QFileDialog::getOpenFileName(this, "Private key", QDir::homePath() + "/.ssh");
			if (!file.isEmpty())
				key->setText(file);
		});
		auto row = new QHBoxLayout;
		row->addWidget(key, 1);
		row->addWidget(browse);
		form->addRow("Tab name", name);
		form->addRow("Address", host);
		form->addRow("User", user);
		form->addRow("Private key file", row);
		auto hint = label("If that PC is not set up yet, Cachy Pulse guides you through it next.", "dim");
		form->addRow(hint);
		auto buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
		form->addRow(buttons);
		connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
		connect(buttons, &QDialogButtonBox::accepted, this, [this, hint] {
			if (address().valid())
				return accept();
			hint->setText("Enter an address and user without spaces.");
			hint->setStyleSheet("color:#fbb315");
		});
	}
	Address address() const {
		return {name->text().trimmed(), host->text().trimmed(), user->text().trimmed(), key->text().trimmed()};
	}
};

// Shown in place of the pages until another PC sends its first reading.
class Waiting : public QWidget {
	Remote& pc;
	QLabel *heading = label("", "tile"), *text = label(), *hint = label("", "dim"), *output = label("", "dim");
	QCheckBox* control = new QCheckBox("Also allow ending and suspending that user's programs from here");
	QPushButton *retry = new QPushButton("Try again"), *install = new QPushButton("Set up this PC");
	QProcess* job = nullptr;

public:
	std::function<void()> moved; // The address now uses another key

	explicit Waiting(Remote& pc) : pc(pc) {
		setObjectName("page");
		auto outer = new QVBoxLayout(this);
		outer->setContentsMargins(0, 0, 0, 0);
		auto card = new Card("Connection to " + pc.name);
		card->body->addWidget(heading);
		for (QLabel* l : {text, hint, output}) {
			l->setWordWrap(true);
			l->setTextFormat(Qt::PlainText);
			l->setTextInteractionFlags(Qt::TextSelectableByMouse);
			card->body->addWidget(l);
		}
		card->body->addWidget(control);
		auto row = new QHBoxLayout;
		row->addWidget(install);
		row->addWidget(retry);
		row->addStretch();
		card->body->addLayout(row);
		outer->addWidget(card);
		outer->addStretch();
		connect(retry, &QPushButton::clicked, this, [this] {
			output->clear();
			this->pc.start();
		});
		connect(install, &QPushButton::clicked, this, [this] { build(); });
	}
	~Waiting() {
		if (job) {
			job->disconnect();
			job->kill();
			job->waitForFinished(500);
		}
	}
	void refresh() {
		const bool offline = pc.state == Remote::Offline;
		// A PC whose identity changed is never set up from here: that is what an attack looks like.
		const bool can = offline && !job && (pc.problem == Remote::Login || pc.problem == Remote::HostKey || pc.problem == Remote::NoAgent || pc.problem == Remote::OldAgent);
		heading->setText(job ? "Setting up" : offline ? "Not connected" : "Connecting");
		text->setText(job ? QString("Follow the questions that open. Installing takes a few seconds after that.") : pc.message);
		QString more;
		if (can) {
			more = "Setting it up takes one login with that user's password or your usual SSH key. It installs a small agent in that user's home folder and a new key that can "
			       "start the agent and nothing else: no commands, no files, no forwarding. No administrator rights are used, no port is opened, and the password is not saved.";
			if (pc.address.user == "root")
				more += "\n\nThis logs in as root. An ordinary user is safer and sees the same readings.";
		} else if (pc.problem == Remote::Changed)
			more = "This happens after that PC was reinstalled, or when another machine answers in its place. If you know the reason, remove the old identity in a terminal, then try again:\n"
			       "ssh-keygen -R " + pc.address.host;
		else if (pc.problem == Remote::Network && offline)
			more = "Trying again automatically.\n\nThe other PC needs a running SSH server. If it has none, run this there:\n"
			       "Arch, Fedora, openSUSE:  sudo systemctl enable --now sshd\nDebian, Ubuntu:  sudo apt install openssh-server\n"
			       "Keep it to your own network: do not forward its port on your router.";
		hint->setText(offline && !job ? more : QString());
		hint->setVisible(!hint->text().isEmpty());
		text->setVisible(!text->text().isEmpty());
		output->setVisible(!output->text().isEmpty());
		retry->setVisible(offline && !job);
		install->setVisible(can);
		control->setVisible(can);
	}
	void build() {
		if (job)
			return;
		output->clear();
		job = setup::start(this, pc.address, false, control->isChecked(), [this](int code, const QString& said) {
			job = nullptr;
			output->setText(!code ? QString()
			                : said.contains("Host key verification failed") ? QString("Stopped: the identity was not confirmed. Nothing was changed.")
			                : said.contains("Permission denied") ? QString("The login was refused. Nothing was changed. That PC may not accept passwords over SSH; then add your own key there first.")
			                                                     : "Setting up failed:\n" + said);
			if (!code) {
				pc.address.key = setup::keyFile();
				if (moved)
					moved();
				pc.start();
			}
			refresh();
		});
		refresh();
	}
};
