#pragma once
// Finds and loads installed plugins. One that is missing, broken or outdated is skipped.
//
// There are two kinds. One brings a page of its own in plugin.so, see plugin-api.h, and works on this PC only.
// The other brings a probe, a program that prints a report, and works on every PC. report.h draws its page.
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
#define PULSE_REPORT_VERSION 4 // The "api" of plugins with a probe
struct Plugin {
	QString id, title, folder;
	QJsonObject info;
	const PulsePlugin* native = nullptr; // Empty for one with a probe
	bool available() const {
		return !native || native->available();
	}
};
inline bool supportedPlugin(const QJsonObject& info) {
	const int api = info["api"].toInt();
	return api == PULSE_PLUGIN_VERSION || api == PULSE_REPORT_VERSION;
}
// The file that an installed plugin cannot do without
inline QString pluginFile(const QString& folder, const QJsonObject& info) {
	return folder + (info["api"].toInt() == PULSE_REPORT_VERSION ? "/probe" : "/plugin.so");
}
inline std::vector<Plugin> loadPlugins() {
	std::vector<Plugin> found;
	const QDir root(pluginRoot());
	for (const QString& id : root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
		const QString folder = root.absoluteFilePath(id);
		const QJsonObject info = pluginInfo(folder);
		if (id.startsWith('.') || info.isEmpty())
			continue;
		// Asked before loading, because loading already runs code of the plugin.
		if (!supportedPlugin(info)) {
			qWarning("Skipped plugin %s: made for another version of Cachy Pulse", qPrintable(id));
			continue;
		}
		if (info["api"].toInt() == PULSE_REPORT_VERSION) {
			if (info["id"].toString() == id && QFileInfo(folder + "/probe").isExecutable())
				found.push_back({id, info["title"].toString().left(40), folder, info});
			else
				qWarning("Skipped plugin %s: its probe is missing", qPrintable(id));
			continue;
		}
		QLibrary library(folder + "/plugin.so"); // Stays loaded when this object goes.
		auto entry = reinterpret_cast<PulsePluginEntry>(library.resolve(PULSE_PLUGIN_ENTRY));
		const PulsePlugin* p = entry ? entry(QFile::encodeName(folder).constData()) : nullptr;
		if (p && p->version == PULSE_PLUGIN_VERSION && id == p->id)
			found.push_back({id, p->title, folder, info, p});
		else
			qWarning("Skipped plugin %s: %s", qPrintable(id), p ? "it does not match its folder or this version" : qPrintable(library.errorString()));
	}
	return found;
}
