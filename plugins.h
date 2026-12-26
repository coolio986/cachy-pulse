#pragma once
// The list of plugins, with their state and setup.
#include "plugin.h"
#include "widgets.h"

class Plugins : public Page {
	struct Row {
		const PulsePlugin* plugin;
		QLabel *state, *output;
		QPushButton *setup, *remove;
	};
	std::vector<Row> rows;
	QProcess* job = nullptr;
	QTemporaryDir* copy = nullptr;

	void run(size_t i, bool removing) {
		if (job)
			return;
		QString folder = pluginFolder(rows[i].plugin->id);
		// Root cannot read inside a mounted AppImage, so hand it a copy.
		if (qEnvironmentVariableIsSet("APPIMAGE")) {
			delete copy;
			copy = new QTemporaryDir;
			if (!copy->isValid() || QProcess::execute("cp", {"-rL", folder + "/.", copy->path()})) {
				rows[i].output->setText("Could not copy the setup files.");
				return refresh();
			}
			folder = copy->path();
		}
		job = new QProcess(this);
		job->setProcessChannelMode(QProcess::MergedChannels);
		connect(job, &QProcess::errorOccurred, this, [this, i](QProcess::ProcessError e) {
			if (e == QProcess::FailedToStart)
				finish(i, "Could not start pkexec. Install polkit, or run the setup by hand as its README describes.");
		});
		connect(job, &QProcess::finished, this, [this, i, removing](int code) {
			QString said = QString::fromUtf8(job->readAll()).trimmed().right(2000);
			finish(i, code == 126 || code == 127 ? QString("Cancelled, nothing was changed.")
			          : code ? QString("%1 failed:\n%2").arg(removing ? "Removing" : "Setup", said) : removing ? said : QString("Setup finished."));
		});
		QStringList args{"/bin/sh", folder + "/install.sh"};
		if (removing)
			args << "remove";
		rows[i].output->setText(removing ? "Removing…" : "Setting up. Building a driver can take a minute…");
		job->start("pkexec", args);
		refresh();
	}
	void finish(size_t i, const QString& text) {
		job->deleteLater();
		job = nullptr;
		rows[i].output->setText(text);
		refresh();
	}

public:
	Plugins(Machine& pc, const std::vector<const PulsePlugin*>& plugins) : Page(pc) {
		setObjectName("page");
		auto outer = new QVBoxLayout(this);
		outer->setContentsMargins(0, 0, 0, 0);
		outer->setSpacing(12);
		if (plugins.empty()) {
			auto card = new Card("No plugins");
			card->body->addWidget(label("This copy of Cachy Pulse came without plugins. Everything else works as usual.", "dim"));
			outer->addWidget(card);
		}
		for (const PulsePlugin* p : plugins) {
			auto card = new Card(p->title);
			Row r{p, card->aside, label("", "dim"), new QPushButton("Set up"), new QPushButton("Remove")};
			auto about = label(p->summary);
			about->setWordWrap(true);
			card->body->addWidget(about);
			r.output->setWordWrap(true);
			r.output->setTextFormat(Qt::PlainText);
			r.output->setTextInteractionFlags(Qt::TextSelectableByMouse);
			card->body->addWidget(r.output);
			auto buttons = new QHBoxLayout;
			buttons->addWidget(r.setup);
			buttons->addWidget(r.remove);
			buttons->addStretch();
			card->body->addLayout(buttons);
			r.remove->setObjectName("danger");
			size_t i = rows.size();
			connect(r.setup, &QPushButton::clicked, this, [this, i] { run(i, false); });
			connect(r.remove, &QPushButton::clicked, this, [this, i] { run(i, true); });
			rows.push_back(r);
			outer->addWidget(card);
		}
		outer->addStretch();
	}
	~Plugins() {
		if (job)
			job->disconnect(); // A running setup is left to finish.
		delete copy;
	}
	void refresh() {
		for (Row& r : rows) {
			const bool on = r.plugin->available();
			const QString problem = r.plugin->problem();
			r.state->setText(QString("<span style='color:%1'>%2</span>")
			                     .arg(ui::hex(problem.isEmpty() ? ui::good : on ? ui::warning : ui::ink2),
			                          problem.isEmpty() ? "● Ready" : on ? "▲ Needs attention" : "○ Not set up"));
			if (!job && r.output->text().isEmpty())
				r.output->setText(problem);
			const bool scripted = QFile::exists(pluginFolder(r.plugin->id) + "/install.sh");
			r.setup->setText(on ? "Set up again" : "Set up");
			r.setup->setVisible(scripted && !problem.isEmpty());
			r.remove->setVisible(scripted && on);
			r.setup->setEnabled(!job);
			r.remove->setEnabled(!job);
			r.output->setVisible(!r.output->text().isEmpty());
		}
	}
};
