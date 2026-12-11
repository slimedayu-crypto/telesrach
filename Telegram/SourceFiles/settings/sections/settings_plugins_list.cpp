/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "settings/sections/settings_plugins_list.h"

#include "core/file_utilities.h"
#include "lang/lang_keys.h"
#include "plugins/plugins_manager.h"
#include "ui/abstract_button.h"
#include "ui/boxes/confirm_box.h"
#include "ui/painter.h"
#include "ui/style/style_core_scale.h"
#include "ui/toast/toast.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtCore/QMimeData>
#include <QtCore/QUrl>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>

namespace Settings {
namespace {

[[nodiscard]] int Px(int value) {
	return style::ConvertScale(value);
}

[[nodiscard]] QString PinKey(const QString &file) {
	return u"pin:"_q + file;
}

class Switch final : public Ui::AbstractButton {
public:
	Switch(QWidget *parent, const style::Toggle &st, bool checked)
	: AbstractButton(parent)
	, _view(st, checked, [=] { update(); }) {
		resize(_view.getSize());
		setClickedCallback([=] {
			_view.setChecked(!_view.checked(), anim::type::normal);
			_changes.fire_copy(_view.checked());
		});
	}

	[[nodiscard]] rpl::producer<bool> changes() const {
		return _changes.events();
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		_view.paint(p, 0, 0, width());
	}

private:
	Ui::ToggleView _view;
	rpl::event_stream<bool> _changes;

};

// Green "enable the plugin system" pill.
class Banner final : public Ui::RpWidget {
public:
	explicit Banner(QWidget *parent)
	: RpWidget(parent)
	, _switch(
		this,
		st::pluginsBannerToggle,
		Plugins::GlobalEnabled()) {
	}

	[[nodiscard]] rpl::producer<bool> changes() const {
		return _switch.changes();
	}

protected:
	int resizeGetHeight(int newWidth) override {
		const auto height = Px(56);
		_switch.move(
			newWidth - Px(20) - _switch.width(),
			(height - _switch.height()) / 2);
		return height;
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBgActive);
		p.drawRoundedRect(rect(), height() / 2., height() / 2.);
		p.setPen(st::activeButtonFg);
		p.setFont(st::semiboldFont);
		p.drawText(
			rect().marginsRemoved({ Px(22), 0, Px(80), 0 }),
			Qt::AlignLeft | Qt::AlignVCenter,
			tr::lng_settings_plugins_enable(tr::now));
	}

private:
	Switch _switch;

};

[[nodiscard]] bool Matches(
		const Plugins::PluginInfo &info,
		const QString &query) {
	return query.isEmpty()
		|| info.title.contains(query, Qt::CaseInsensitive)
		|| info.author.contains(query, Qt::CaseInsensitive)
		|| info.description.contains(query, Qt::CaseInsensitive);
}

class Card final : public Ui::RpWidget {
public:
	Card(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		Plugins::PluginInfo info,
		Fn<void()> rebuild)
	: RpWidget(parent)
	, _info(std::move(info))
	, _toggle(this, st::settingsButton.toggle, _info.enabled)
	, _share(this, st::pluginCardButton)
	, _open(this, st::pluginCardButton)
	, _pin(this, st::pluginCardButton)
	, _settings(this, st::pluginCardButton)
	, _delete(this, st::pluginCardButton) {
		const auto file = _info.file;
		const auto path = Plugins::Folder() + u"/"_q + file;
		const auto pinned = Plugins::Flag(PinKey(file), false);
		const auto icon = [](Ui::IconButton &button, const style::icon &i) {
			button.setIconOverride(&i, &i);
		};
		icon(_share, st::menuIconShare);
		icon(_open, st::menuIconShowInFolder);
		icon(_pin, pinned ? st::menuIconUnpin : st::menuIconPin);
		icon(_settings, st::menuIconSettings);
		icon(_delete, st::menuIconDeleteAttention);

		_share.setClickedCallback([=] {
			// The file lands in the clipboard, ready to paste into a chat.
			auto data = std::make_unique<QMimeData>();
			data->setUrls({ QUrl::fromLocalFile(path) });
			QGuiApplication::clipboard()->setMimeData(data.release());
			Ui::Toast::Show(u"Файл скопирован — вставьте его в чат"_q);
		});
		_open.setClickedCallback([=] {
			File::ShowInFolder(path);
		});
		_pin.setClickedCallback([=] {
			Plugins::SetFlag(PinKey(file), !pinned);
			rebuild();
		});
		_settings.setClickedCallback([=] {
			for (const auto &[owner, title] : Plugins::SettingsItems()) {
				if (owner == file) {
					Plugins::InvokeSettingsItem(file);
					break;
				}
			}
		});
		const auto title = _info.title;
		_delete.setClickedCallback([=] {
			controller->show(Ui::MakeConfirmBox({
				.text = u"Удалить плагин «"_q + title + u"»?"_q,
				.confirmed = crl::guard(this, [=](Fn<void()> close) {
					close();
					if (Plugins::Remove(file)) {
						Plugins::SetFlag(PinKey(file), false);
						rebuild();
					} else {
						Ui::Toast::Show(u"Не удалось удалить файл"_q);
					}
				}),
				.confirmText = u"Удалить"_q,
				.confirmStyle = &st::attentionBoxButton,
			}));
		});

		_toggle.changes() | rpl::on_next([=](bool enabled) {
			Plugins::SetEnabled(file, enabled);
			refresh();
		}, lifetime());

		updateSettingsVisibility();
	}

protected:
	int resizeGetHeight(int newWidth) override {
		const auto padding = Px(18);
		const auto inner = std::max(newWidth - 2 * padding, 1);
		_toggle.move(newWidth - padding - _toggle.width(), Px(26));

		auto top = padding + Px(56) + Px(12);
		_titleTop = top;
		top += st::semiboldFont->height + Px(4);
		_metaTop = top;
		top += st::normalFont->height;

		const auto text = body();
		_bodyRect = QRect();
		if (!text.isEmpty()) {
			top += Px(10);
			const auto bounds = QFontMetrics(st::normalFont->f).boundingRect(
				QRect(0, 0, inner, 100000),
				Qt::TextWordWrap,
				text);
			_bodyRect = QRect(padding, top, inner, bounds.height());
			top += bounds.height();
		}

		_chips.clear();
		if (!_info.requirements.isEmpty()) {
			top += Px(10);
			const auto height = st::normalFont->height + Px(8);
			auto left = padding;
			for (const auto &name : _info.requirements) {
				const auto width = std::min(
					st::normalFont->width(name) + Px(16),
					inner);
				if (left > padding && left + width > padding + inner) {
					left = padding;
					top += height + Px(6);
				}
				_chips.push_back({ QRect(left, top, width, height), name });
				left += width + Px(6);
			}
			top += height;
		}

		top += Px(12);
		_lineTop = top;
		top += st::lineWidth + Px(6);

		auto left = padding - Px(8);
		for (const auto button : { &_share, &_open, &_pin, &_settings }) {
			if (button != &_settings || _hasSettings) {
				button->move(left, top);
				left += button->width() + Px(10);
			}
		}
		_delete.move(newWidth - padding + Px(8) - _delete.width(), top);
		return top + _delete.height() + Px(6);
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		const auto padding = Px(18);
		const auto inner = width() - 2 * padding;
		const auto radius = Px(16);

		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBgOver);
		p.drawRoundedRect(rect(), radius, radius);

		const auto icon = QRect(padding, padding, Px(56), Px(56));
		p.setBrush(st::windowBgActive);
		p.drawRoundedRect(icon, Px(10), Px(10));
		p.setPen(st::activeButtonFg);
		p.setFont(st::semiboldFont);
		p.drawText(icon, Qt::AlignCenter, _info.title.left(2).toUpper());

		p.setPen(st::windowFg);
		p.drawText(
			QRect(padding, _titleTop, inner, st::semiboldFont->height),
			Qt::AlignLeft,
			st::semiboldFont->elided(_info.title, inner));

		p.setFont(st::normalFont);
		const auto version = _info.version.isEmpty()
			? _info.file
			: (u"Версия "_q + _info.version);
		const auto prefix = _info.author.isEmpty()
			? version
			: (version + u" • "_q);
		const auto prefixWidth = st::normalFont->width(prefix);
		const auto baseline = _metaTop + st::normalFont->ascent;
		p.setPen(st::windowSubTextFg);
		p.drawText(padding, baseline, prefix);
		p.setPen(st::windowActiveTextFg);
		p.drawText(
			padding + prefixWidth,
			baseline,
			st::normalFont->elided(
				_info.author,
				std::max(inner - prefixWidth, 0)));

		if (!_bodyRect.isEmpty()) {
			p.setPen(_info.error.isEmpty()
				? st::windowFg
				: st::attentionButtonFg);
			p.drawText(_bodyRect, Qt::TextWordWrap, body());
		}

		for (const auto &[chip, name] : _chips) {
			p.setPen(Qt::NoPen);
			p.setBrush(st::windowBg);
			p.drawRoundedRect(chip, Px(6), Px(6));
			p.setPen(st::windowActiveTextFg);
			p.drawText(
				chip,
				Qt::AlignCenter,
				st::normalFont->elided(name, chip.width() - Px(8)));
		}

		p.fillRect(padding, _lineTop, inner, st::lineWidth, st::shadowFg);
	}

private:
	[[nodiscard]] QString body() const {
		return !_info.error.isEmpty()
			? _info.error
			: Plugins::Flag(u"compact"_q, false)
			? QString()
			: _info.description;
	}

	void updateSettingsVisibility() {
		auto found = false;
		for (const auto &[owner, title] : Plugins::SettingsItems()) {
			found = found || (owner == _info.file);
		}
		_hasSettings = found && _info.enabled;
		_settings.setVisible(_hasSettings);
	}

	void refresh() {
		for (auto &info : Plugins::List()) {
			if (info.file == _info.file) {
				_info = std::move(info);
				break;
			}
		}
		updateSettingsVisibility();
		resizeToWidth(width());
		update();
	}

	Plugins::PluginInfo _info;
	Switch _toggle;
	Ui::IconButton _share;
	Ui::IconButton _open;
	Ui::IconButton _pin;
	Ui::IconButton _settings;
	Ui::IconButton _delete;

	std::vector<std::pair<QRect, QString>> _chips;
	QRect _bodyRect;
	int _titleTop = 0;
	int _metaTop = 0;
	int _lineTop = 0;
	bool _hasSettings = false;

};

class PluginCardList final : public Ui::VerticalLayout {
public:
	PluginCardList(QWidget *parent, not_null<Window::SessionController*> controller)
	: VerticalLayout(parent)
	, _controller(controller) {
		const auto banner = add(
			object_ptr<Banner>(this),
			QMargins(Px(12), Px(8), Px(12), 0));
		const auto search = add(
			object_ptr<Ui::InputField>(
				this,
				st::defaultInputField,
				rpl::single(u"Поиск плагинов"_q)),
			QMargins(Px(22), 0, Px(22), Px(4)));
		_cards = add(object_ptr<Ui::VerticalLayout>(this));

		banner->changes() | rpl::on_next([=](bool enabled) {
			Plugins::SetGlobalEnabled(enabled);
			Plugins::Reload();
			rebuildDelayed();
			Ui::Toast::Show(enabled
				? tr::lng_settings_plugins_enabled(tr::now)
				: tr::lng_settings_plugins_disabled(tr::now));
		}, lifetime());

		search->changes() | rpl::on_next([=] {
			_query = search->getLastText().trimmed();
			rebuild();
		}, lifetime());

		rebuild();
	}

	// Safe to call from a click handler of a card that gets destroyed.
	void rebuildDelayed() {
		crl::on_main(this, [=] { rebuild(); });
	}

private:
	void rebuild() {
		_cards->clear();
		auto list = Plugins::List();
		std::stable_partition(
			list.begin(),
			list.end(),
			[](const Plugins::PluginInfo &info) {
				return Plugins::Flag(PinKey(info.file), false);
			});
		for (auto &info : list) {
			if (!Matches(info, _query)) {
				continue;
			}
			_cards->add(
				object_ptr<Card>(
					_cards,
					_controller,
					std::move(info),
					crl::guard(this, [=] { rebuildDelayed(); })),
				QMargins(Px(12), Px(8), Px(12), 0));
		}
		if (!_cards->count()) {
			_cards->add(
				object_ptr<Ui::SettingsButton>(
					_cards,
					tr::lng_settings_plugins_empty(),
					st::settingsButtonNoIcon));
		}
		if (width() > 0) {
			_cards->resizeToWidth(width());
		}
	}

	const not_null<Window::SessionController*> _controller;
	Ui::VerticalLayout *_cards = nullptr;
	QString _query;

};

} // namespace

object_ptr<Ui::RpWidget> CreatePluginsList(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		rpl::producer<> reloaded) {
	auto result = object_ptr<PluginCardList>(parent, controller);
	const auto raw = result.data();
	std::move(reloaded) | rpl::on_next([=] {
		raw->rebuildDelayed();
	}, raw->lifetime());
	return result;
}

} // namespace Settings
