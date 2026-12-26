#pragma once
// The plugins that can be had, and their installation, setup and removal.
#include "plugin.h"
#include "widgets.h"
#include <QtNetwork>

// Every release of the plugin repository carries this list with the checksum of each file.
#define PULSE_PLUGIN_SOURCE "https://github.com/coolio986/cachy-pulse-plugins/releases/"

class Plugins : public QWidget {
	struct Item {
		QString id, title, summary, version, url, sha256; // As offered. Empty url when it is only installed.
		bool active = false;                 // Loaded at the start
		const PulsePlugin* loaded = nullptr; // Its own page, if it has one
		QLabel *state = nullptr, *output = nullptr;
		QPushButton *get = nullptr, *setup = nullptr, *remove = nullptr;
		QString note;       // Result of the last action
		bool stale = false; // Installed or updated since the start
	};
	std::map<QString, Item> items;
	std::vector<Plugin> loaded;
	QNetworkAccessManager net;
	QVBoxLayout* list = new QVBoxLayout;
	QLabel* source = label("", "dim");
	QPushButton *again = new QPushButton("Check again"), *file = new QPushButton("Install from file"), *restart = new QPushButton("Restart Cachy Pulse");
	QProcess* job = nullptr;
	QString working; // Plugin that a download or job is for
	bool asked = false;

	static QString folder(const QString& id) {
		return pluginRoot() + "/" + id;
	}
	static bool safeId(const QString& id) {
		static const QRegularExpression ok("^[a-z0-9][a-z0-9-]{0,31}$");
		return ok.match(id).hasMatch();
	}
	// Fetches over HTTPS only, and gives up on anything larger than expected.
	void fetch(const QUrl& url, qint64 limit, std::function<void(QByteArray, QString)> done) {
		bool allowed = url.scheme() == "https";
#ifdef PULSE_TEST
		allowed = allowed || url.isLocalFile();
#endif
		if (!allowed)
			return done({}, "the address is not a secure one");
		QNetworkRequest request(url);
		request.setTransferTimeout(20000);
		QNetworkReply* reply = net.get(request);
		connect(reply, &QNetworkReply::downloadProgress, reply, [reply, limit](qint64 got, qint64 total) {
			if (got > limit || total > limit)
				reply->abort();
		});
		connect(reply, &QNetworkReply::finished, this, [reply, done] {
			reply->deleteLater();
			done(reply->error() ? QByteArray() : reply->readAll(), reply->error() ? reply->errorString() : QString());
		});
	}
	void parse(const QByteArray& json) {
		for (const QJsonValue& v : QJsonDocument::fromJson(json).object()["plugins"].toArray()) {
			const QString id = v["id"].toString(), url = v["url"].toString(), sum = v["sha256"].toString();
			static const QRegularExpression hash("^[0-9a-f]{64}$");
			bool ours = url.startsWith(PULSE_PLUGIN_SOURCE "download/");
#ifdef PULSE_TEST
			ours = ours || url.startsWith("file:");
#endif
			if (!safeId(id) || !hash.match(sum).hasMatch() || !ours)
				continue;
			Item& i = items[id];
			i.id = id;
			i.title = v["title"].toString().left(60);
			i.summary = v["summary"].toString().left(600);
			if (!supportedPlugin(v.toObject())) {
				i.note = v["api"].toInt() > PULSE_REPORT_VERSION ? "The offered version needs a newer Cachy Pulse." : "Not updated for this version of Cachy Pulse yet.";
				continue;
			}
			i.version = v["version"].toString().left(20);
			i.url = url;
			i.sha256 = sum;
		}
	}
	void installed() {
		const QDir root(pluginRoot());
		for (const QString& id : root.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
			const QJsonObject info = pluginInfo(root.filePath(id));
			if (!safeId(id) || info["id"].toString() != id)
				continue;
			Item& i = items[id];
			i.id = id;
			if (i.title.isEmpty())
				i.title = info["title"].toString().left(60);
			if (i.summary.isEmpty())
				i.summary = info["summary"].toString().left(600);
			for (const Plugin& p : loaded)
				if (id == p.id) {
					i.active = true;
					i.loaded = p.native;
				}
		}
	}
	void rebuild() {
		installed();
		while (QLayoutItem* old = list->takeAt(0)) {
			delete old->widget();
			delete old;
		}
		for (auto& [id, i] : items) {
			auto card = new Card(i.title);
			i.state = card->aside;
			auto about = label();
			about->setTextFormat(Qt::PlainText);
			about->setText(i.summary);
			i.output = label("", "dim");
			for (QLabel* l : {about, i.output}) {
				l->setWordWrap(true);
				l->setTextFormat(Qt::PlainText);
				l->setTextInteractionFlags(Qt::TextSelectableByMouse);
				card->body->addWidget(l);
			}
			auto row = new QHBoxLayout;
			row->addWidget(i.get = new QPushButton);
			row->addWidget(i.setup = new QPushButton);
			row->addWidget(i.remove = new QPushButton("Remove"));
			row->addStretch();
			i.remove->setObjectName("danger");
			card->body->addLayout(row);
			const QString key = id;
			connect(i.get, &QPushButton::clicked, this, [this, key] {
				const Item& i = items[key];
				if (QMessageBox::question(this, "Install a plugin",
				                          QString("Install %1 %2?\n\nA plugin runs as part of Cachy Pulse with your rights. This one comes from\n%3\nand is checked against its published checksum.")
				                              .arg(i.title, i.version, i.url),
				                          QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes)
					download(key);
			});
			connect(i.setup, &QPushButton::clicked, this, [this, key] { system(key, false); });
			connect(i.remove, &QPushButton::clicked, this, [this, key] { drop(key); });
			list->addWidget(card);
		}
		refresh();
	}
	void finish(const QString& id, const QString& note) {
		working.clear();
		items[id].note = note;
		rebuild();
	}
	// Unpacks beside the plugins, checks what came out, then swaps it in as a whole.
	QString unpack(const QByteArray& archive, QString& id) {
		QDir().mkpath(pluginRoot());
		QTemporaryDir work(pluginRoot() + "/.new-XXXXXX");
		QFile packed(work.path() + "/archive");
		if (!work.isValid() || !packed.open(QIODevice::WriteOnly) || packed.write(archive) != archive.size())
			return "Could not write to " + pluginRoot();
		packed.close();
		QProcess tar;
		tar.start("tar", {"-xzf", packed.fileName(), "-C", work.path(), "--no-same-owner", "--no-same-permissions"});
		if (!tar.waitForFinished(30000) || tar.exitStatus() != QProcess::NormalExit || tar.exitCode())
			return "The file could not be unpacked.";
		const QStringList folders = QDir(work.path()).entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
		if (folders.size() != 1 || !safeId(folders[0]) || (!id.isEmpty() && folders[0] != id))
			return "This is not a Cachy Pulse plugin.";
		const QString fresh = work.path() + "/" + folders[0];
		const QJsonObject info = pluginInfo(fresh);
		if (info["id"].toString() != folders[0])
			return "This is not a Cachy Pulse plugin.";
		if (!supportedPlugin(info))
			return "This plugin was made for another version of Cachy Pulse.";
		if (!QFile::exists(pluginFile(fresh, info)))
			return "This is not a Cachy Pulse plugin.";
		id = folders[0];
		const QString old = work.path() + "/.old";
		if (QFile::exists(folder(id)) && !QDir().rename(folder(id), old))
			return "The installed version could not be replaced.";
		if (!QDir().rename(fresh, folder(id))) {
			QDir().rename(old, folder(id));
			return "The plugin could not be put in place.";
		}
		return {};
	}
	void place(const QByteArray& archive, QString id) {
		const QString wrong = unpack(archive, id);
		if (id.isEmpty()) {
			working.clear();
			source->setText(wrong);
			return refresh();
		}
		if (wrong.isEmpty())
			items[id].stale = true;
		finish(id, wrong);
	}
	// Runs the plugin's install.sh as root, for parts that belong to the system.
	void system(const QString& id, bool removing) {
		if (!working.isEmpty())
			return;
		working = id;
		items[id].note = removing ? "Removing…" : "Setting up. Building a driver can take a minute…";
		job = new QProcess(this);
		job->setProcessChannelMode(QProcess::MergedChannels);
		connect(job, &QProcess::errorOccurred, this, [this, id](QProcess::ProcessError e) {
			if (e != QProcess::FailedToStart)
				return;
			job->deleteLater();
			job = nullptr;
			finish(id, "Could not start pkexec. Install polkit, or run install.sh by hand as the plugin's README describes.");
		});
		connect(job, &QProcess::finished, this, [this, id, removing](int code) {
			const QString said = QString::fromUtf8(job->readAll()).trimmed().right(2000);
			job->deleteLater();
			job = nullptr;
			if (!code && removing)
				return erase(id);
			const bool cancelled = code == 126 || code == 127;
			const QString title = items[id].title;
			finish(id, cancelled ? QString("Cancelled, nothing was changed.")
			           : code ? QString("%1 failed:\n%2").arg(removing ? "Removing" : "Setup", said) : QString("Setup finished."));
			if (cancelled)
				return;
			// It took a password and a while, so the result must not go unnoticed.
			auto box = new QMessageBox(code ? QMessageBox::Warning : QMessageBox::Information, title,
			                           code ? "Setup did not finish." : "Setup finished. The page is in the list on the left.", QMessageBox::Ok, this);
			box->setAttribute(Qt::WA_DeleteOnClose);
			box->setInformativeText(code ? said : QString());
			box->open();
		});
		QStringList args{"/bin/sh", folder(id) + "/install.sh"};
		if (removing)
			args << "remove";
		job->start("pkexec", args);
		refresh();
	}
	void erase(const QString& id) {
		const bool gone = QDir(folder(id)).removeRecursively();
		items[id].loaded = nullptr;
		items[id].active = false;
		items[id].stale = false;
		loaded.erase(std::remove_if(loaded.begin(), loaded.end(), [&](const Plugin& p) { return id == p.id; }), loaded.end());
		finish(id, gone ? "Removed." : "Some files in " + folder(id) + " could not be deleted.");
	}
	void drop(const QString& id) {
		// Parts in the system go first, while the script that removes them is still here.
		if (items[id].loaded && items[id].loaded->available() && QFile::exists(folder(id) + "/install.sh"))
			system(id, true);
		else
			erase(id);
	}

public:
	std::function<void()> relaunch;

	explicit Plugins(const std::vector<Plugin>& plugins) : loaded(plugins) {
		auto outer = new QVBoxLayout(this);
		outer->setContentsMargins(0, 12, 0, 0);
		outer->setSpacing(12);
		source->setWordWrap(true);
		source->setTextFormat(Qt::PlainText);
		outer->addWidget(source);
		auto area = new QScrollArea;
		auto inside = new QWidget;
		auto column = new QVBoxLayout(inside);
		column->setContentsMargins(0, 0, 0, 0);
		column->addLayout(list);
		column->addStretch();
		area->setWidget(inside);
		area->setWidgetResizable(true);
		area->setFrameShape(QFrame::NoFrame);
		area->setStyleSheet("QScrollArea, QScrollArea > QWidget > QWidget {background:transparent;}");
		outer->addWidget(area, 1);
		auto row = new QHBoxLayout;
		row->addWidget(again);
		row->addWidget(file);
		row->addStretch();
		row->addWidget(restart);
		outer->addLayout(row);
		connect(again, &QPushButton::clicked, this, [this] { look(true); });
		connect(restart, &QPushButton::clicked, this, [this] {
			if (relaunch)
				relaunch();
		});
		connect(file, &QPushButton::clicked, this, [this] {
			const QString path = QFileDialog::getOpenFileName(this, "Install a plugin", QDir::homePath(), "Plugins (*.tar.gz)");
			if (path.isEmpty() || QMessageBox::warning(this, "Install a plugin", "A plugin runs as part of Cachy Pulse with your rights, and a file from your disk is not checked. Install it only if you trust where it came from.",
			                                           QMessageBox::Ok | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Ok)
				return;
			QFile f(path);
			if (f.open(QIODevice::ReadOnly))
				place(f.readAll(), {});
		});
		rebuild();
	}
	~Plugins() {
		if (job)
			job->disconnect(); // A running setup is left to finish.
	}
	// Asks for the list the first time the page is opened, never by itself.
	void look(bool anew = false) {
		if ((asked && !anew) || !working.isEmpty())
			return;
		asked = true;
		source->setText("Getting the list from GitHub…");
		QString from = PULSE_PLUGIN_SOURCE "latest/download/index.json";
#ifdef PULSE_TEST
		from = qEnvironmentVariable("PULSE_TEST_CATALOG", "file:///nonexistent");
#endif
		fetch(QUrl(from), 1 << 20, [this](const QByteArray& json, const QString& wrong) {
			if (wrong.isEmpty())
				parse(json);
			source->setText(wrong.isEmpty() ? "Plugins are published separately, at github.com/coolio986/cachy-pulse-plugins."
			                                : "The list could not be fetched, so only installed plugins are shown: " + wrong);
			rebuild();
		});
	}
	void download(const QString& id) {
		if (!working.isEmpty() || !items.count(id) || items[id].url.isEmpty())
			return;
		working = id;
		items[id].note = "Downloading…";
		refresh();
		fetch(QUrl(items[id].url), 64 << 20, [this, id](const QByteArray& archive, const QString& wrong) {
			if (!wrong.isEmpty())
				return finish(id, "The download failed: " + wrong);
			if (QCryptographicHash::hash(archive, QCryptographicHash::Sha256).toHex() != items[id].sha256.toLatin1())
				return finish(id, "The download does not match its checksum, so it was not installed.");
			place(archive, id);
		});
	}
	void refresh() {
		bool stale = false;
		for (auto& [id, i] : items) {
			const QJsonObject info = pluginInfo(folder(id));
			const QString have = info["version"].toString();
			const bool here = !info.isEmpty() && QFile::exists(pluginFile(folder(id), info)), usable = i.active && here && !i.stale;
			const bool newer = here && !i.url.isEmpty() && QVersionNumber::fromString(i.version) > QVersionNumber::fromString(have);
			const QString problem = usable && i.loaded ? i.loaded->problem() : QString();
			const bool fine = usable && problem.isEmpty();
			stale |= here && (i.stale || !i.active);
			i.state->setText(QString("<span style='color:%1'>%2</span>")
			                     .arg(ui::hex(!here ? ui::ink2 : fine ? ui::good : ui::warning),
			                          !here ? "○ Not installed" : !usable ? "▲ Restart to load it" : fine ? "● Ready" : i.loaded && i.loaded->available() ? "▲ Needs attention" : "▲ Needs setup") +
			                 ui::dim("&nbsp;&nbsp;" + (here ? have : i.version).toHtmlEscaped()));
			i.output->setText(!i.note.isEmpty() && (i.note != "Setup finished." || fine) ? i.note : problem);
			i.output->setVisible(!i.output->text().isEmpty());
			i.output->setStyleSheet(i.note.contains(" failed") ? "color:" + ui::hex(ui::warning) : QString());
			i.get->setText(newer ? "Update to " + i.version : "Install");
			i.get->setVisible(!i.url.isEmpty() && (!here || newer));
			i.setup->setText(usable && i.loaded && i.loaded->available() ? "Set up again" : "Set up");
			i.setup->setVisible(usable && !problem.isEmpty() && QFile::exists(folder(id) + "/install.sh"));
			i.remove->setVisible(here);
			for (QPushButton* b : {i.get, i.setup, i.remove})
				b->setEnabled(working.isEmpty());
		}
		restart->setVisible(stale);
		for (QPushButton* b : {again, file, restart})
			b->setEnabled(working.isEmpty());
	}
	bool busy() const {
		return !working.isEmpty() || source->text().startsWith("Getting");
	}
	QString describe() const { // For the test
		QString all = source->text();
		for (const auto& [id, i] : items)
			all += "\n" + id + ": " + i.state->text() + " " + i.output->text();
		return all;
	}
};
