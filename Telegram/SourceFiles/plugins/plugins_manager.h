/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QString>

#include <vector>

class HistoryItem;

namespace Plugins {

struct PluginInfo {
	QString file;
	QString title;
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

void NotifyMessage(HistoryItem *item);

} // namespace Plugins
