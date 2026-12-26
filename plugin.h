#pragma once
// Finds and loads installed plugins. One that is missing, broken or outdated is skipped.
#include "plugin-api.h"
#include <QtWidgets>

// A file installed below share, wherever this copy lives (home folder, /usr, AppImage).
inline QString sharedFile(const QString& name) {
	const QString beside = QCoreApplication::applicationDirPath() + "/../share/" + name;
	return QFile::exists(beside) ? QDir::cleanPath(beside) : QStandardPaths::locate(QStandardPaths::GenericDataLocation, name);
}
// Plugins belong to the user, so installing one needs no administrator rights.
inline QString pluginRoot() {
	return qEnvironmentVariable("CACHY_PULSE_PLUGINS", QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/cachy-pulse/plugins");
}
inline QJsonObject pluginInfo(const QString& folder) {
	QFile file(folder + "/plugin.json");
	return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.read(65536)).object() : QJsonObject();
}
inline std::vector<const PulsePlugin*> loadPlugins() {
	std::vector<const PulsePlugin*> found;
	const QDir root(pluginRoot());
	for (const QString& id : root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
		const QString folder = root.absoluteFilePath(id);
		if (id.startsWith('.') || !QFile::exists(folder + "/plugin.so"))
			continue;
		// Asked before loading, because loading already runs code of the plugin.
		if (pluginInfo(folder)["api"].toInt() != PULSE_PLUGIN_VERSION) {
			qWarning("Skipped plugin %s: made for another version of Cachy Pulse", qPrintable(id));
			continue;
		}
		QLibrary library(folder + "/plugin.so"); // Stays loaded when this object goes.
		auto entry = reinterpret_cast<PulsePluginEntry>(library.resolve(PULSE_PLUGIN_ENTRY));
		const PulsePlugin* p = entry ? entry(QFile::encodeName(folder).constData()) : nullptr;
		if (p && p->version == PULSE_PLUGIN_VERSION && id == p->id)
			found.push_back(p);
		else
			qWarning("Skipped plugin %s: %s", qPrintable(id), p ? "it does not match its folder or this version" : qPrintable(library.errorString()));
	}
	return found;
}
