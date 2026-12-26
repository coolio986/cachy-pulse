#pragma once
// Guided setup of another PC: confirm its identity, log in once, install the agent and a key that can only start it.
#include "plugin.h"
#include "remote.h"
#include "widgets.h"

// ssh runs this program again to ask its questions, so a password goes straight to ssh and is never kept.
#define PULSE_ASKPASS "CACHY_PULSE_ASKPASS"
class Question : public QDialog {
	QLineEdit* answer = nullptr;

public:
	explicit Question(const QString& prompt) {
		const QString host = qEnvironmentVariable(PULSE_ASKPASS);
		const bool identity = prompt.contains("(yes/no");
		setWindowTitle("Cachy Pulse");
		auto box = new QVBoxLayout(this);
		box->setContentsMargins(20, 18, 20, 16);
		box->setSpacing(12);
		box->addWidget(label(identity ? "Is this the right PC?" : "Log in to " + host.toHtmlEscaped(), "heading"));
		auto plain = [&](const QString& text, const char* name = nullptr) {
			auto l = label("", name);
			l->setTextFormat(Qt::PlainText); // The other side may have written part of it.
			l->setText(text);
			l->setWordWrap(true);
			l->setMinimumWidth(520);
			l->setTextInteractionFlags(Qt::TextSelectableByMouse);
			box->addWidget(l);
		};
		if (identity) {
			plain("This PC has not connected to " + host + " before. Someone on the network could pose as it to get your password, so compare the fingerprint first.");
			static const QRegularExpression print("(\\S+) key fingerprint is:? ?(SHA256:[A-Za-z0-9+/=]+)");
			const auto m = print.match(prompt);
			plain(m.hasMatch() ? m.captured(1) + "\n" + m.captured(2) : prompt.trimmed());
			if (m.hasMatch()) { // All of it has to be readable, so it sets the width of the window.
				auto print = qobject_cast<QLabel*>(box->itemAt(box->count() - 1)->widget());
				print->setWordWrap(false);
				print->setStyleSheet("font-family:monospace;font-size:15px;font-weight:600;");
			}
			plain("On the other PC, at its own keyboard, run this and look for the same text:\nfor k in /etc/ssh/ssh_host_*_key.pub; do ssh-keygen -lf $k; done", "dim");
		} else {
			plain(prompt.trimmed());
			answer = new QLineEdit;
			answer->setEchoMode(QLineEdit::Password);
			box->addWidget(answer);
			plain("Used for this one login and not saved.", "dim");
		}
		auto buttons = new QDialogButtonBox;
		auto yes = buttons->addButton(identity ? "It matches, connect" : "Log in", QDialogButtonBox::AcceptRole);
		auto no = buttons->addButton("Cancel", QDialogButtonBox::RejectRole);
		(identity ? no : yes)->setDefault(true);
		connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
		connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
		box->addWidget(buttons);
	}
	int ask() {
#ifdef PULSE_TEST
		if (qEnvironmentVariableIsSet("PULSE_TEST_SECRET")) // wizard-test.sh answers in place of a person.
			return std::puts(answer ? qgetenv("PULSE_TEST_SECRET").constData() : "yes") < 0 || std::fflush(stdout);
#endif
		if (exec() != Accepted)
			return 1;
		const QByteArray said = (answer ? answer->text().toUtf8() : QByteArray("yes")) + "\n";
		return std::fwrite(said.constData(), 1, said.size(), stdout) == size_t(said.size()) && !std::fflush(stdout) ? 0 : 1;
	}
};

namespace setup {
inline QString keyFile() {
	return QDir::homePath() + "/.ssh/cachy_pulse_ed25519";
}
// Makes the key once. It has no passphrase, which is why the other PC lets it do nothing but start the agent.
inline QString makeKey() {
	const QString file = keyFile();
	if (QFile::exists(file) && QFile::exists(file + ".pub"))
		return {};
	if (QFile::exists(file) || QFile::exists(file + ".pub"))
		return "Half of the key " + file + " is missing. Move the other half away, then try again.";
	QDir().mkpath(QDir::homePath() + "/.ssh");
	QFile::setPermissions(QDir::homePath() + "/.ssh", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
	QProcess p;
	p.start("ssh-keygen", {"-q", "-t", "ed25519", "-N", "", "-C", "cachy-pulse", "-f", file});
	return p.waitForFinished(10000) && p.exitStatus() == QProcess::NormalExit && !p.exitCode() ? QString() : QString("ssh-keygen could not make a key.");
}
// What went wrong, for the user
inline QString explain(const QString& said) {
	if (said.contains("Host key verification failed"))
		return "Stopped: the identity was not confirmed. Nothing was changed on the other PC.";
	if (said.contains("Permission denied"))
		return "The login was refused, so nothing was changed on the other PC. Check the user name and password. If that PC accepts only SSH keys, allow yours there first.";
	return said.isEmpty() ? QString("The connection ended early.") : said;
}
// The plugins that go along to another PC, for the user
inline QString plugins() {
	QStringList names;
	for (const Plugin& p : loadPlugins())
		if (!p.native)
			names << p.title;
	return names.isEmpty() ? QString() : "\n    ~/.local/share/cachy-pulse-agent    read-only parts of your plugins: " + names.join(", ");
}
// Logs in with whatever the user has there, a key or a password, and runs agent-install.sh.
// Update brings the agent and the plugins there up to date and leaves what the key may do as it is.
enum Task { Add, AddWithControl, Update, Remove };
inline QProcess* start(QObject* parent, const Address& address, Task task, std::function<void(int, QString)> done) {
	const QString script = sharedFile("cachy-pulse-agent/agent-install.sh");
	QString wrong = script.isEmpty() ? QString("The agent's files are missing on this PC. Install Cachy Pulse again.") : task == Update ? QString() : makeKey();
	if (!wrong.isEmpty()) {
		done(1, wrong);
		return nullptr;
	}
	auto p = new QProcess(parent);
	auto env = QProcessEnvironment::systemEnvironment();
	env.insert("SSH_ASKPASS", QCoreApplication::applicationFilePath());
	env.insert("SSH_ASKPASS_REQUIRE", "force");
	env.insert(PULSE_ASKPASS, address.host);
	env.insert("CACHY_PULSE_PROBES", pluginRoot());
	p->setProcessEnvironment(env);
	p->setProcessChannelMode(QProcess::MergedChannels);
	QObject::connect(p, &QProcess::finished, parent, [p, done](int code, QProcess::ExitStatus status) {
		const QString said = QString::fromUtf8(p->readAll()).trimmed().right(1500);
		p->deleteLater();
		done(status == QProcess::NormalExit ? code : 1, said);
	});
	QStringList args{script};
	if (task != Update)
		args << (task == Remove ? "--remove" : "--key") << keyFile() + ".pub";
	if (task == Add)
		args << "--read-only";
	p->start("sh", args + address.ssh(true));
	return p;
}
} // namespace setup
