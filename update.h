#pragma once
// Brings the agent and the plugins on other PCs up to date, one PC after the other, and checks that the new parts answer.
#include "setup.h"

class Updater : public QObject {
public:
	struct Target {
		QString name;
		Address address;
		std::function<Remote*()> remote; // Nothing once its tab is closed
	};
	std::function<void(const QString&)> progress;
	std::function<void(bool good, const QString& report)> finished;

	// Whether a PC lacks a plugin of this one or has another version of it
	static bool outdated(const Remote& r, const std::vector<Plugin>& plugins) {
		for (const Plugin& p : plugins)
			if (!p.native && r.probes.value(p.id) != p.info["version"].toString())
				return true;
		return false;
	}

	Updater(QWidget* parent, const std::vector<Plugin>& plugins, std::vector<Target> targets) : QObject(parent), window(parent), plugins(plugins), targets(std::move(targets)) {
		connect(&poll, &QTimer::timeout, this, [this] { look(); });
	}
	void run() {
		if (at >= targets.size()) {
			finished(good, lines.join("\n\n"));
			return deleteLater();
		}
		const Target& t = targets[at];
		if (progress)
			progress(QString("Updating %1 (%2 of %3)…").arg(t.name).arg(at + 1).arg(targets.size()));
		setup::start(window, t.address, setup::Update, [self = QPointer<Updater>(this)](int code, const QString& said) {
			if (!self)
				return;
			if (code)
				return self->next(false, "not updated. " + setup::explain(said));
			Remote* r = self->targets[self->at].remote();
			if (!r)
				return self->next(true, "updated.");
			r->probes.clear();
			r->start();
			self->waited.start();
			self->poll.start(250);
		});
	}

private:
	QWidget* window;
	const std::vector<Plugin> plugins;
	std::vector<Target> targets;
	size_t at = 0;
	bool good = true;
	QStringList lines;
	QTimer poll;
	QElapsedTimer waited;

	void look() {
		const Remote* r = targets[at].remote();
		if (!r || (r->state == Remote::Live && !outdated(*r, plugins)))
			next(true, "updated, and the new version answers.");
		else if (waited.elapsed() > 25000)
			next(false, "the files were copied, but the new version does not answer. " + (r->message.isEmpty() ? QString("Try Reconnect in the menu of its tab.") : r->message));
	}
	void next(bool ok, const QString& what) {
		poll.stop();
		good &= ok;
		lines << (ok ? "● " : "▲ ") + targets[at].name + ": " + what;
		at++;
		run();
	}
};
