/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "plugins/plugins_manager.h"

class QFrame;
class QToolButton;
class QWidget;

namespace HistoryView {

class PluginChatControls final {
public:
	PluginChatControls(
		QWidget *composer,
		QWidget *chat,
		Fn<void()> relayout,
		Fn<Plugins::ChatContext()> context,
		Fn<void(const QString &)> insertDraft);
	~PluginChatControls();

	void setAvailable(bool available);
	[[nodiscard]] int width(int chatWidth) const;
	void moveTo(int left, int top, int chatWidth);
	void closePanel();

private:
	void refresh();
	void movePanel();
	void invoke(
		const QString &owner,
		const QString &action,
		const QString &value);
	void showPanel(const QString &owner, const Plugins::ChatPanel &panel);

	QWidget *const _composer;
	QWidget *const _chat;
	const Fn<void()> _relayout;
	const Fn<Plugins::ChatContext()> _context;
	const Fn<void(const QString &)> _insertDraft;
	const std::unique_ptr<QWidget> _toolbar;
	std::vector<Plugins::ChatButton> _actions;
	std::vector<QToolButton*> _buttons;
	QToolButton *_overflow = nullptr;
	std::unique_ptr<QFrame> _panel;
	QString _panelOwner;
	bool _available = false;
	rpl::lifetime _lifetime;
};

} // namespace HistoryView
