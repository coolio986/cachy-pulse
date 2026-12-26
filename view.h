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
		key->setPlaceholderText("Usual SSH keys");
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
		auto hint = label("Logs in over SSH with a key. Passwords are not supported.", "dim");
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
	QPushButton *retry = new QPushButton("Try again"), *install = new QPushButton("Install agent");
	QProcess* setup = nullptr;

public:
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
		auto row = new QHBoxLayout;
		row->addWidget(retry);
		row->addWidget(install);
		row->addStretch();
		card->body->addLayout(row);
		outer->addWidget(card);
		outer->addStretch();
		connect(retry, &QPushButton::clicked, this, [this] { this->pc.start(); });
		connect(install, &QPushButton::clicked, this, [this] { build(); });
	}
	~Waiting() {
		if (setup) {
			setup->disconnect();
			setup->kill();
			setup->waitForFinished(500);
		}
	}
	void refresh() {
		const bool offline = pc.state == Remote::Offline;
		heading->setText(setup ? "Installing the agent" : offline ? "Not connected" : "Connecting");
		text->setText(setup ? QString("Copying its source and building it there.") : pc.message);
		const QString at = (pc.address.user.isEmpty() ? QString() : pc.address.user + "@") + pc.address.host;
		QString more;
		if (pc.problem == Remote::Login)
			more = "To allow it, run this in a terminal, then try again:\nssh-copy-id " + (pc.address.key.isEmpty() ? QString() : "-i " + pc.address.key + ".pub ") + at;
		else if (pc.problem == Remote::HostKey)
			more = "Run this in a terminal, compare the fingerprint and confirm it, then try again:\nssh " + at;
		else if (pc.problem == Remote::NoAgent || pc.problem == Remote::OldAgent)
			more = "Installing copies the agent's source to ~/.local/src/cachy-pulse-agent on that PC and builds it into ~/.local/bin. It needs a C compiler there and no "
			       "administrator rights. The agent runs only while Cachy Pulse is connected.";
		else if (pc.problem == Remote::Network && offline)
			more = "Trying again automatically.";
		hint->setText(offline && !setup ? more : QString());
		hint->setVisible(!hint->text().isEmpty());
		text->setVisible(!text->text().isEmpty());
		output->setVisible(!output->text().isEmpty());
		retry->setVisible(offline && !setup);
		install->setVisible(offline && !setup && (pc.problem == Remote::NoAgent || pc.problem == Remote::OldAgent));
	}
	void build() {
		if (setup)
			return;
		QString script = sharedFile("cachy-pulse-agent/agent-install.sh");
		if (script.isEmpty()) {
			output->setText("The agent's source is missing on this PC. Run make install.");
			return refresh();
		}
		output->clear();
		setup = new QProcess(this);
		setup->setProcessChannelMode(QProcess::MergedChannels);
		connect(setup, &QProcess::finished, this, [this](int code) {
			QString said = QString::fromUtf8(setup->readAll()).trimmed();
			setup->deleteLater();
			setup = nullptr;
			output->setText(code ? "Installing failed:\n" + said.right(1500) : QString());
			if (!code)
				pc.start();
			refresh();
		});
		setup->start("sh", QStringList{script} + pc.address.ssh());
		refresh();
	}
};
