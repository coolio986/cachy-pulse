#pragma once
// Walks through adding another PC: what will happen, which PC, a check, the permissions, then the installation.
// Nothing is changed on either PC before the last step. The work itself is in setup.h and agent-install.sh.
#include "setup.h"

class AddWizard : public QDialog {
public:
	enum Step { Choose, About, Which, Check, Allow, Install, Steps };
	bool manual = false; // The user prefers to fill in everything
	QLineEdit *name = new QLineEdit, *host = new QLineEdit, *user = new QLineEdit;
	QCheckBox* control = new QCheckBox("Also allow ending and suspending that user's programs from here");
	QPushButton *back = new QPushButton("Back"), *next = new QPushButton("Next"), *cancel = new QPushButton("Cancel");
	bool ready = false;  // The check found nothing in the way
	bool done = false;   // Installed, and readings came back

private:
	QStackedWidget* pages = new QStackedWidget;
	QLabel *heading = label("", "heading"), *count = label("", "dim");
	QLabel *wrong = text(""), *found = text("", "tile"), *advice = text(""), *plan = text(""), *state = text("", "tile"), *detail = text("");
	QRadioButton *guided = new QRadioButton("Guide me through it (recommended)"), *self = new QRadioButton("Set it up manually");
	QProcess* job = nullptr;

	static QLabel* text(const QString& s, const char* name = nullptr) {
		auto l = label("", name);
		l->setTextFormat(Qt::PlainText);
		l->setText(s);
		l->setWordWrap(true);
		l->setTextInteractionFlags(Qt::TextSelectableByMouse);
		return l;
	}
	QVBoxLayout* page() {
		auto w = new QWidget;
		auto box = new QVBoxLayout(w);
		box->setContentsMargins(0, 6, 0, 6);
		box->setSpacing(12);
		pages->addWidget(w);
		return box;
	}
	static void points(QVBoxLayout* box, const QStringList& list) {
		for (const QString& s : list) {
			auto row = new QHBoxLayout;
			row->setSpacing(8);
			row->addWidget(label("•"), 0, Qt::AlignTop);
			row->addWidget(text(s), 1);
			box->addLayout(row);
		}
	}
	void stop() {
		if (!job)
			return;
		job->disconnect();
		job->kill();
		job->waitForFinished(500);
		job->deleteLater();
		job = nullptr;
	}
	void title(Step to) {
		static const char* titles[] = {"Add a PC", "What will happen", "Which PC?", "Checking the connection", "What may this PC do there?", "Installing"};
		pages->setCurrentIndex(to);
		heading->setText(titles[to]);
		count->setText(to == Choose ? QString() : QString("Step %1 of %2").arg(int(to)).arg(int(Steps) - 1));
	}
	void turnTo(Step to) {
		title(to);
		if (to == Which)
			host->setFocus();
		if (to == Check)
			probe();
		if (to == Allow)
			summary();
		if (to == Install)
			install();
		buttons();
	}
	void buttons() {
		const int at = pages->currentIndex();
		back->setVisible(at > Choose && !done);
		back->setEnabled(!job);
		next->setText(at == Allow ? "Log in and install" : at == Check && !ready ? "Check again" : at == Install ? done ? "Finish" : "Try again" : "Next");
		next->setEnabled(!job);
		next->setDefault(true);
		cancel->setVisible(!done);
	}
	void forward() {
		switch (pages->currentIndex()) {
		case Choose:
			manual = self->isChecked();
			return manual ? accept() : turnTo(About);
		case About: return turnTo(Which);
		case Which:
			if (!address().valid()) {
				wrong->setText(host->text().trimmed().isEmpty() ? "Enter the address of the other PC." : "The address and user may contain letters, digits, dots, colons, dashes and underscores.");
				return;
			}
			wrong->clear();
			return turnTo(Check);
		case Check: return turnTo(ready ? Allow : Check);
		case Allow: return turnTo(Install);
		case Install: return done ? accept() : turnTo(Install);
		}
	}
	// Tries to connect without a password and without trusting anything new. It changes nothing on either PC.
	void probe() {
		ready = false;
		found->setText("Connecting to " + address().host + "…");
		advice->clear();
		job = new QProcess(this);
		job->setProcessChannelMode(QProcess::MergedChannels);
		connect(job, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
			if (e == QProcess::FailedToStart)
				judge(-1, "");
		});
		connect(job, &QProcess::finished, this, [this](int code) { judge(code, QString::fromUtf8(job->readAll())); });
		job->start("ssh", QStringList{"-o", "StrictHostKeyChecking=yes"} + address().ssh() << "true");
		job->closeWriteChannel();
	}
	void judge(int code, const QString& said) {
		job->deleteLater();
		job = nullptr;
		const QString who = address().host;
		auto say = [this](bool good, const QString& head, const QString& more) {
			ready = good;
			found->setText((good ? "● " : "▲ ") + head);
			advice->setText(more);
		};
		const QString identity = "Its identity is not known here yet. During the next step you compare a fingerprint with the one on that PC's own screen, so have it at hand. "
		                         "Your password is asked for only after that.";
		if (code == -1)
			say(false, "The ssh program is missing on this PC", "Install the OpenSSH client, then check again.");
		else if (code == 0)
			say(true, "Connected with your SSH key", "Its identity is already known and it accepts your key, so no password is needed.");
		else if (said.contains("HAS CHANGED"))
			say(false, "This is not the PC seen before at this address",
			    "Its identity has changed. That happens after a reinstallation, or when another machine answers in its place to get your password. "
			    "If you know the reason, remove the old identity in a terminal, then check again:\nssh-keygen -R " + who);
		else if (said.contains("Permission denied")) {
			const QString ways = said.section("Permission denied (", 1).section(')', 0, 0);
			if (ways.isEmpty() || ways.contains("password") || ways.contains("keyboard-interactive"))
				say(true, "The PC answers", "Its identity is already known. You will be asked for that user's password once.");
			else
				say(false, "That PC does not accept passwords",
				    "It takes SSH keys only, which is a good setting. Allow this PC's usual key there first, for example by adding the text of your .pub file from ~/.ssh "
				    "to ~/.ssh/authorized_keys on that PC, then check again.");
		} else if (said.contains("Host key verification failed") || said.contains("host key is known"))
			say(true, "The PC answers", identity);
		else if (said.contains("Connection refused"))
			say(false, "The PC answers, but its SSH server is not running", server());
		else if (said.contains("resolve"))
			say(false, "No PC with this name was found", "Check the spelling, or go back and use its IP address. On that PC, this shows it:\nip -brief address");
		else
			say(false, "The PC does not answer", "It may be off, asleep, on another network, or a firewall blocks SSH (port 22). Check the address too.\n\n" + server() + "\n\nssh said: " + said.trimmed().section('\n', -1).left(300));
		buttons();
	}
	static QString server() {
		return "To start the SSH server, run this on that PC:\nArch, Fedora, openSUSE:  sudo systemctl enable --now sshd\nDebian, Ubuntu:  sudo apt install openssh-server";
	}
	void summary() {
		const QString there = (address().user.isEmpty() ? QString() : address().user + " on ") + address().host;
		plan->setText("When you continue:\n\n"
		              "On this PC\n"
		              "    ~/.ssh/cachy_pulse_ed25519    a key only for Cachy Pulse, made once\n"
		              "    ~/.ssh/known_hosts    the other PC's identity, after you confirm it\n\n"
		              "For " + there + "\n"
		              "    ~/.local/bin/cachy-pulse-agent    the program that sends the readings\n"
		              "    ~/.ssh/authorized_keys    one line that lets the key start that program and nothing else" + setup::plugins());
	}
	void install() {
		done = false;
		state->setText("Logging in and installing…");
		detail->setText("Answer the questions that open in their own window. This can take half a minute.");
		job = setup::start(this, address(), control->isChecked() ? setup::AddWithControl : setup::Add, [this](int code, const QString& said) {
			job = nullptr;
			if (code) {
				state->setText("▲ Not installed");
				detail->setText(setup::explain(said));
				return buttons();
			}
			verify();
		});
		buttons();
	}
	// The finished setup has to work the way it will be used: with the new key, unattended.
	void verify() {
		state->setText("Installed. Testing the new key…");
		detail->clear();
		job = new QProcess(this);
		connect(job, &QProcess::finished, this, [this] {
			done = job->readAllStandardOutput().contains(WIRE_MAGIC);
			const QString said = QString::fromUtf8(job->readAllStandardError()).trimmed().right(600);
			job->deleteLater();
			job = nullptr;
			state->setText(done ? "● Ready" : "▲ Installed, but the new key does not work");
			detail->setText(done ? "Readings arrive with the new key. " + QString(control->isChecked() ? "It may also end and suspend that user's programs." : "It can only read.") +
			                           "\n\nTo undo all of this later, right-click the PC's tab and choose Remove, and uninstall there."
			                     : "That PC's SSH server may ignore ~/.ssh/authorized_keys. It said:\n" + said);
			buttons();
		});
		job->start("ssh", result().ssh() << "exec ~/.local/bin/" WIRE_AGENT);
		job->closeWriteChannel();
		buttons();
	}

public:
	explicit AddWizard(QWidget* parent) : QDialog(parent) {
		setWindowTitle("Add a PC");
		setMinimumSize(640, 470);
		auto outer = new QVBoxLayout(this);
		outer->setContentsMargins(22, 18, 22, 16);
		outer->setSpacing(10);
		auto top = new QHBoxLayout;
		top->addWidget(heading);
		top->addStretch();
		top->addWidget(count);
		outer->addLayout(top);
		outer->addWidget(pages, 1);
		auto row = new QHBoxLayout;
		row->addWidget(cancel);
		row->addStretch();
		row->addWidget(back);
		row->addWidget(next);
		outer->addLayout(row);

		auto box = page(); // Choose
		box->addWidget(text("Watch another Linux PC from here. Its readings travel over an encrypted SSH connection."));
		guided->setChecked(true);
		box->addSpacing(6);
		box->addWidget(guided);
		box->addWidget(text("Explains each step, checks the connection, and installs what the other PC needs.", "dim"));
		box->addWidget(self);
		box->addWidget(text("For a PC that already runs the agent, or to use an SSH key of your own. You enter the address, user and key file.", "dim"));
		box->addStretch();

		box = page(); // About
		points(box, {"You enter the other PC's address and a user there.",
		             "Cachy Pulse checks that it can reach it. This changes nothing.",
		             "The first time, you compare that PC's fingerprint, so that nobody can pose as it. Then you log in once. The password goes straight to ssh and is never saved.",
		             "A small program, the agent, is installed for that user. The other PC does not need Cachy Pulse itself, and no administrator rights are used.",
		             "A new key is allowed to start the agent, and nothing else: no commands, no files, no forwarding.",
		             "From then on, Cachy Pulse connects with that key. The agent runs only while it is connected and opens no port."});
		box->addWidget(text("Good to know: this PC will see the names and command lines of programs that run there. Have the other PC switched on, and its keyboard and screen in reach.", "dim"));
		box->addStretch();

		box = page(); // Which
		auto form = new QFormLayout;
		form->setVerticalSpacing(10);
		host->setPlaceholderText("For example 10.0.0.5 or office-pc");
		user->setPlaceholderText("Same as here: " + qEnvironmentVariable("USER"));
		name->setPlaceholderText("Optional, for example Office");
		form->addRow("Address", host);
		form->addRow("User there", user);
		form->addRow("Tab name", name);
		box->addLayout(form);
		wrong->setStyleSheet("color:" + ui::hex(ui::warning));
		box->addWidget(wrong);
		auto root = text("root can do everything on that PC. An ordinary user is safer and sees the same readings.");
		root->setStyleSheet("color:" + ui::hex(ui::warning));
		root->hide();
		connect(user, &QLineEdit::textChanged, root, [root](const QString& s) { root->setVisible(s.trimmed() == "root"); });
		box->addWidget(root);
		box->addWidget(text("To find the address, run this on the other PC:\nip -brief address\n\n" + server() +
		                        "\n\nKeep SSH on your own network or VPN. Do not forward its port on your router.", "dim"));
		box->addStretch();

		box = page(); // Check
		box->addWidget(found);
		box->addWidget(advice);
		box->addStretch();

		box = page(); // Allow
		box->addWidget(text("Cachy Pulse always sees the readings and the list of programs. More than that is up to you:"));
		box->addWidget(control);
		box->addWidget(text("Left off, the other PC itself refuses such requests, even if someone gets hold of the key.", "dim"));
		box->addSpacing(6);
		box->addWidget(plan);
		box->addStretch();

		box = page(); // Install
		box->addWidget(state);
		box->addWidget(detail);
		box->addStretch();

		connect(next, &QPushButton::clicked, this, [this] { forward(); });
		connect(back, &QPushButton::clicked, this, [this] { turnTo(pages->currentIndex() == Install ? Allow : Step(pages->currentIndex() - 1)); });
		connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
		connect(this, &QDialog::finished, this, [this] { stop(); });
		turnTo(Choose);
	}
	~AddWizard() {
		stop();
	}
	// How to log in for the setup
	Address address() const {
		return {name->text().trimmed(), host->text().trimmed(), user->text().trimmed(), ""};
	}
	// How to connect once it is set up
	Address result() const {
		Address a = address();
		a.key = setup::keyFile();
		return a;
	}
	int step() const {
		return pages->currentIndex();
	}
	bool busy() const {
		return job;
	}
	QString said() const {
		return state->text() + " | " + detail->text() + " | " + found->text() + " | " + advice->text();
	}
	void goTo(Step s) { // For the page test
		title(s);
		if (s == Allow)
			summary();
		buttons();
	}
};
