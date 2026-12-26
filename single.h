#pragma once
// Keeps it to one window per user. A second start shows the first one and ends. After an update, the running copy
// makes way for the new version instead.
#include <QtNetwork>
#include <functional>
#include <memory>

#ifndef PULSE_VERSION
#define PULSE_VERSION "0"
#endif

class Single : public QObject {
	const QString base = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + "/cachy-pulse";
	QLockFile lock{base + ".lock"}; // Settles who is first when two start at once
	QLocalServer server;

	bool own() {
		if (!lock.tryLock(0))
			return false;
		QLocalServer::removeServer(base + ".sock"); // Left by a copy that crashed. The lock proves that none is running.
		server.setSocketOptions(QLocalServer::UserAccessOption);
		server.listen(base + ".sock");
		return true;
	}
	// The answer of the running copy, empty if there is none
	QByteArray ask(const QJsonObject& wish) {
		QLocalSocket s;
		s.connectToServer(base + ".sock");
		if (!s.waitForConnected(500))
			return {};
		s.write(QJsonDocument(wish).toJson(QJsonDocument::Compact) + "\n");
		while (!s.canReadLine())
			if (!s.waitForReadyRead(3000))
				return {};
		return s.readLine().trimmed();
	}

public:
	std::function<void(bool plugins)> show;
	std::function<bool()> busy; // Something is going on that must not be cut off
	std::function<void()> quit;

	Single() {
		lock.setStaleLockTime(0); // Only the death of its owner frees it, never its age.
		connect(&server, &QLocalServer::newConnection, this, [this] {
			while (QLocalSocket* s = server.nextPendingConnection()) {
				connect(s, &QLocalSocket::disconnected, s, &QObject::deleteLater);
				QTimer::singleShot(5000, s, [s] { s->abort(); });
				auto read = [this, s] {
					if (!s->canReadLine())
						return;
					const QJsonObject wish = QJsonDocument::fromJson(s->readLine(4096)).object();
					const bool yield = wish["version"].toString() != PULSE_VERSION && quit && !(busy && busy());
					s->write(yield ? "yield\n" : "shown\n");
					s->waitForBytesWritten(500);
					if (yield)
						return quit();
					// Lets a Wayland desktop raise the window, because the user asked for it.
					if (const QByteArray token = wish["token"].toString().toUtf8(); !token.isEmpty())
						qputenv("XDG_ACTIVATION_TOKEN", token);
					if (show)
						show(wish["plugins"].toBool());
				};
				connect(s, &QLocalSocket::readyRead, this, read);
				read();
			}
		});
	}
	// Whether this copy should go on. If the running one hangs, a second one is better than none.
	bool first(const QString& token, bool plugins) {
		QElapsedTimer waited;
		waited.start();
		bool yielded = false;
		while (!own()) {
			if (!yielded) {
				const QByteArray said = ask({{"version", PULSE_VERSION}, {"token", token}, {"plugins", plugins}});
				if (said == "shown")
					return false;
				yielded = said == "yield";
			}
			if (waited.elapsed() > 8000)
				return true;
			QThread::msleep(100); // It may be starting or ending right now.
		}
		return true;
	}
	void release() {
		server.close();
		lock.unlock();
	}
	void again() {
		own();
	}
};
