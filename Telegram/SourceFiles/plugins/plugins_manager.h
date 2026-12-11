/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QString>
#include <QtCore/QStringList>

#include <vector>
#include <utility>

class HistoryItem;

namespace Plugins {

struct PluginInfo {
	QString file;
	QString id;
	QString title;
	QString version;
	QString author;
	QString description;
	QString sdk;
	QStringList requirements;
	bool enabled = false;
	bool loaded = false;
	QString error;
};

[[nodiscard]] bool CompiledIn();
[[nodiscard]] QString UnavailableReason();
[[nodiscard]] QString Folder();

[[nodiscard]] std::vector<PluginInfo> List();
void Start();
void Stop();
void Reload();
void SetEnabled(const QString &file, bool enabled);
[[nodiscard]] bool Remove(const QString &file);

[[nodiscard]] bool GlobalEnabled();
void SetGlobalEnabled(bool enabled);
[[nodiscard]] bool Flag(const QString &key, bool defaultValue);
void SetFlag(const QString &key, bool value);

[[nodiscard]] int IntFlag(const QString &key, int defaultValue);
void SetIntFlag(const QString &key, int value);

[[nodiscard]] bool ScreenshotProtectionEnabled();
void SetScreenshotProtection(bool enabled);

[[nodiscard]] bool SendMessageSync(quint64 peerId, const QString &text);
void NotifyMessage(HistoryItem *item);

[[nodiscard]] bool InterceptOutgoing(const QString &text, quint64 peerId);
[[nodiscard]] std::vector<std::pair<QString, QString>> SettingsItems();
void InvokeSettingsItem(const QString &file);

} // namespace Plugins