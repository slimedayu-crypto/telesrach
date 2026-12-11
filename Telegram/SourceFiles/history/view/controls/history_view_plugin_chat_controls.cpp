/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "history/view/controls/history_view_plugin_chat_controls.h"

#include "lang/lang_instance.h"
#include "lang/lang_keys.h"
#include "styles/style_chat_helpers.h"
#include "styles/palette.h"
#include "ui/style/style_core.h"
#include "ui/style/style_core_direction.h"

#include <QtGui/QAction>
#include <QtGui/QKeySequence>
#include <QtGui/QShortcut>
#include <QtGui/QPalette>
#include <QtWidgets/QFrame>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMenu>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QStyle>
#include <QtWidgets/QToolButton>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>

namespace HistoryView {
namespace {

QString ButtonText(QString text) {
	return text.replace(u"&"_q, u"&&"_q);
}

void ApplyPalette(QWidget *widget) {
	auto palette = widget->palette();
	palette.setColor(QPalette::Window, st::windowBg->c);
	palette.setColor(QPalette::WindowText, st::windowFg->c);
	palette.setColor(QPalette::Base, st::windowBg->c);
	palette.setColor(QPalette::Text, st::windowFg->c);
	palette.setColor(QPalette::Button, st::windowBgOver->c);
	palette.setColor(QPalette::ButtonText, st::windowFg->c);
	widget->setPalette(palette);
}

} // namespace

PluginChatControls::PluginChatControls(
	QWidget *composer,
	QWidget *chat,
	Fn<void()> relayout,
	Fn<Plugins::ChatContext()> context,
	Fn<void(const QString &)> insertDraft)
: _composer(composer)
, _chat(chat)
, _relayout(std::move(relayout))
, _context(std::move(context))
, _insertDraft(std::move(insertDraft))
, _toolbar(std::make_unique<QWidget>(composer)) {
	_toolbar->hide();
	_actions = Plugins::ChatButtons();
	Plugins::ChatButtonsChanged() | rpl::on_next([=] {
		const auto restoreLayout = !_actions.empty();
		_actions = Plugins::ChatButtons();
		if (_panel && std::none_of(
				_actions.begin(),
				_actions.end(),
				[&](const Plugins::ChatButton &button) {
					return button.owner == _panelOwner;
				})) {
			closePanel();
		}
		refresh();
		if (_available && (restoreLayout || !_actions.empty())) {
			_relayout();
		}
	}, _lifetime);
	Lang::GetInstance().idChanges() | rpl::on_next([=] {
		closePanel();
		refresh();
		if (_available && !_actions.empty()) {
			_relayout();
		}
	}, _lifetime);
	style::PaletteChanged() | rpl::on_next([=] {
		ApplyPalette(_toolbar.get());
		if (_panel) {
			ApplyPalette(_panel.get());
		}
	}, _lifetime);
	refresh();
}

PluginChatControls::~PluginChatControls() = default;

void PluginChatControls::refresh() {
	for (const auto button : _buttons) {
		button->hide();
		button->deleteLater();
	}
	_buttons.clear();
	if (_overflow) {
		_overflow->menu()->close();
		_overflow->hide();
		_overflow->deleteLater();
		_overflow = nullptr;
	}
	ApplyPalette(_toolbar.get());
	if (_actions.empty()) {
		_toolbar->hide();
		return;
	}
	const auto count = std::min(2, int(_actions.size()));
	for (auto i = 0; i != count; ++i) {
		const auto &action = _actions[i];
		const auto button = new QToolButton(_toolbar.get());
		const auto label = Plugins::ChatText(action.label);
		button->setToolTip(label);
		button->setAccessibleName(label);
		button->setToolButtonStyle(Qt::ToolButtonTextOnly);
		button->setAutoRaise(true);
		button->setFocusPolicy(Qt::StrongFocus);
		QObject::connect(button, &QToolButton::clicked, button, [
			this, owner = action.owner, id = action.id
		] {
			invoke(owner, id, {});
		});
		_buttons.push_back(button);
	}
	_overflow = new QToolButton(_toolbar.get());
	_overflow->setToolButtonStyle(Qt::ToolButtonTextOnly);
	_overflow->setText(u"…"_q);
	_overflow->setToolTip(tr::lng_settings_plugins(tr::now));
	_overflow->setAccessibleName(tr::lng_settings_plugins(tr::now));
	_overflow->setAutoRaise(true);
	auto menu = new QMenu(_overflow);
	_overflow->setMenu(menu);
	_overflow->setPopupMode(QToolButton::InstantPopup);
	for (const auto &action : _actions) {
		QObject::connect(
			menu->addAction(ButtonText(Plugins::ChatText(action.label))),
			&QAction::triggered,
			menu,
			[this, owner = action.owner, id = action.id] {
				invoke(owner, id, {});
			});
	}
	menu->actions().front()->setVisible(false);
}

void PluginChatControls::setAvailable(bool available) {
	_available = available;
	if (!available) {
		closePanel();
		_toolbar->hide();
	}
}

int PluginChatControls::width(int chatWidth) const {
	const auto unit = st::historySendSize.width();
	return (!_available || _actions.empty())
		? 0
		: std::min(2 * unit * std::min(2, int(_actions.size())), chatWidth / 4);
}

void PluginChatControls::moveTo(int left, int top, int chatWidth) {
	const auto useWidth = width(chatWidth);
	if (!useWidth) {
		_toolbar->hide();
		return;
	}
	const auto rtl = style::RightToLeft();
	_toolbar->setGeometry(
		rtl ? chatWidth - left - useWidth : left,
		top,
		useWidth,
		st::historySendSize.height());
	const auto useOverflow = (_actions.size() > 2)
		|| (_actions.size() == 2 && useWidth < 2 * st::historySendSize.width());
	const auto buttons = (useOverflow ? 1 : int(_buttons.size()));
	const auto overflowWidth = useOverflow
		? std::min(useWidth / 3, st::historySendSize.width())
		: 0;
	const auto cellWidth = (useWidth - overflowWidth) / buttons;
	const auto geometry = [&](QToolButton *button, int x, int width) {
		button->setGeometry(
			rtl ? useWidth - x - width : x,
			0,
			width,
			_toolbar->height());
	};
	for (auto i = 0, count = int(_buttons.size()); i != count; ++i) {
		const auto button = _buttons[i];
		button->setVisible(i < buttons);
		if (i < buttons) {
			const auto padding = button->style()->pixelMetric(
				QStyle::PM_ButtonMargin, nullptr, button);
			button->setText(ButtonText(button->fontMetrics().elidedText(
				button->accessibleName(), Qt::ElideRight,
				std::max(cellWidth - 2 * padding, 0))));
			geometry(button, i * cellWidth, cellWidth);
		}
	}
	_overflow->setVisible(useOverflow);
	if (useOverflow) {
		geometry(_overflow, useWidth - overflowWidth, overflowWidth);
	}
	_toolbar->show();
	_toolbar->raise();
	movePanel();
}

void PluginChatControls::closePanel() {
	if (const auto panel = _panel.release()) {
		panel->hide();
		panel->deleteLater();
	}
	_panelOwner.clear();
}

void PluginChatControls::movePanel() {
	if (!_panel) {
		return;
	}
	const auto origin = _chat->mapFromGlobal(_toolbar->mapToGlobal(QPoint()));
	const auto availableHeight = std::clamp(origin.y(), 0, _chat->height());
	const auto width = std::min(_panel->sizeHint().width(), _chat->width());
	const auto height = std::min(_panel->sizeHint().height(), availableHeight);
	const auto rtl = style::RightToLeft();
	_panel->setGeometry(
		rtl ? 0 : _chat->width() - width,
		availableHeight - height,
		width,
		height);
	_panel->raise();
}

void PluginChatControls::invoke(
	const QString &owner,
	const QString &action,
	const QString &value) {
	if (!_available || !_composer->isVisible()) {
		return;
	}
	const auto result = Plugins::InvokeChatAction(owner, action, value, _context());
	if (!result.draft.isEmpty()) {
		closePanel();
		_insertDraft(result.draft);
	}
	if (result.panel) {
		showPanel(owner, *result.panel);
	}
}

void PluginChatControls::showPanel(
	const QString &owner,
	const Plugins::ChatPanel &panel) {
	closePanel();
	_panel = std::make_unique<QFrame>(_chat);
	_panelOwner = owner;
	_panel->setLayoutDirection(
		style::LayoutDirection());
	ApplyPalette(_panel.get());
	_panel->setAutoFillBackground(true);
	_panel->setFrameShape(QFrame::StyledPanel);
	const auto escape = new QShortcut(QKeySequence(Qt::Key_Escape), _panel.get());
	escape->setContext(Qt::WidgetWithChildrenShortcut);
	QObject::connect(escape, &QShortcut::activated, _panel.get(), [=] {
		closePanel();
	});
	const auto layout = new QVBoxLayout(_panel.get());
	const auto header = new QHBoxLayout();
	const auto title = new QLabel(Plugins::ChatText(panel.title), _panel.get());
	title->setTextFormat(Qt::PlainText);
	header->addWidget(title, 1);
	const auto close = new QToolButton(_panel.get());
	close->setText(u"×"_q);
	close->setToolTip(tr::lng_close(tr::now));
	close->setAccessibleName(tr::lng_close(tr::now));
	QObject::connect(close, &QToolButton::clicked, _panel.get(), [=] {
		closePanel();
	});
	header->addWidget(close);
	layout->addLayout(header);
	auto search = static_cast<QLineEdit*>(nullptr);
	if (!panel.search.isEmpty()) {
		search = new QLineEdit(_panel.get());
		search->setPlaceholderText(Plugins::ChatText(panel.search));
		search->setAccessibleName(search->placeholderText());
		layout->addWidget(search);
	}
	const auto scroll = new QScrollArea(_panel.get());
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	const auto body = new QWidget(scroll);
	const auto rows = new QVBoxLayout(body);
	rows->setContentsMargins(0, 0, 0, 0);
	auto searchable = std::vector<std::pair<QWidget*, QString>>();
	for (const auto &control : panel.controls) {
		const auto label = Plugins::ChatText(control.label);
		if (control.type == Plugins::ChatControlType::Button) {
			const auto button = new QPushButton(ButtonText(label), body);
			QObject::connect(button, &QPushButton::clicked, button, [
				this, owner, action = control.action, value = control.value
			] {
				invoke(owner, action, value);
			});
			rows->addWidget(button);
			searchable.emplace_back(button, label + u' ' + control.value);
		} else if (control.type == Plugins::ChatControlType::Input) {
			const auto input = new QLineEdit(control.value, body);
			input->setPlaceholderText(label);
			input->setAccessibleName(label);
			QObject::connect(input, &QLineEdit::returnPressed, input, [
				this, owner, action = control.action, input
			] {
				invoke(owner, action, input->text());
			});
			rows->addWidget(input);
		} else {
			const auto text = new QLabel(label, body);
			text->setTextFormat(Qt::PlainText);
			text->setWordWrap(true);
			rows->addWidget(text);
		}
	}
	rows->addStretch();
	scroll->setWidget(body);
	layout->addWidget(scroll);
	if (search) {
		QObject::connect(search, &QLineEdit::textChanged, search, [
			rows = std::move(searchable)
		](const QString &query) {
			for (const auto &[widget, text] : rows) {
				widget->setVisible(text.contains(query.trimmed(), Qt::CaseInsensitive));
			}
		});
	}
	movePanel();
	_panel->show();
	if (search) {
		search->setFocus();
	}
}

} // namespace HistoryView
