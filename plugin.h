#pragma once
// Optional pages. Each is a shared library that ships with Cachy Pulse and is built against the same Qt.
// A missing, broken or outdated library is skipped, so Cachy Pulse never depends on one.
#include <QtWidgets>

struct PulsePlugin {
	int version;            // PULSE_PLUGIN_VERSION when it was built
	const char* id;         // Folder of its setup files below share/cachy-pulse/plugins
	const char* title;      // Name in the navigation
	const char* summary;    // What it does and which hardware it is for
	bool (*available)();    // Whether to offer the page. Asked often, so keep it cheap.
	QString (*problem)();   // What setup would fix, or empty when all is well
	QWidget* (*create)();   // The page. It fetches its own readings while visible.
};
#define PULSE_PLUGIN_VERSION 2
// Every library exports this function.
extern "C" typedef const PulsePlugin* (*PulsePluginEntry)();
#define PULSE_PLUGIN_ENTRY "cachy_pulse_plugin"

// A file installed below share/cachy-pulse, wherever this copy lives (home folder, /usr, AppImage).
inline QString sharedFile(const QString& name) {
	const QString beside = QCoreApplication::applicationDirPath() + "/../share/" + name;
	return QFile::exists(beside) ? QDir::cleanPath(beside) : QStandardPaths::locate(QStandardPaths::GenericDataLocation, name);
}
// Folder with a plugin's setup files.
inline QString pluginFolder(const char* id) {
	return QFileInfo(sharedFile(QString("cachy-pulse/plugins/%1/install.sh").arg(id))).path();
}

inline std::vector<const PulsePlugin*> loadPlugins() {
	std::vector<const PulsePlugin*> found;
	QDir dir(qEnvironmentVariable("CACHY_PULSE_PLUGINS", QCoreApplication::applicationDirPath() + "/../lib/cachy-pulse/plugins"));
	for (const QString& file : dir.entryList({"*.so"}, QDir::Files, QDir::Name)) {
		QLibrary library(dir.absoluteFilePath(file)); // Stays loaded when this object goes.
		auto entry = reinterpret_cast<PulsePluginEntry>(library.resolve(PULSE_PLUGIN_ENTRY));
		const PulsePlugin* p = entry ? entry() : nullptr;
		if (p && p->version == PULSE_PLUGIN_VERSION)
			found.push_back(p);
		else
			qWarning("Skipped plugin %s: %s", qPrintable(file), p ? "built for another version" : qPrintable(library.errorString()));
	}
	return found;
}
