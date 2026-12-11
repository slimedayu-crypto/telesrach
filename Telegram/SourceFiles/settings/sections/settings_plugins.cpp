/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "settings/sections/settings_plugins.h"

#include "core/file_utilities.h"
#include "lang/lang_keys.h"
#include "plugins/plugins_manager.h"
#include "settings/sections/settings_main.h"
#include "settings/sections/settings_plugins_list.h"
#include "settings/settings_builder.h"
#include "settings/settings_common_session.h"
#include "ui/toast/toast.h"
#include "ui/ui_utility.h"
#include "ui/widgets/buttons.h"
#include "ui/vertical_list.h"
#include "ui/wrap/vertical_layout.h"

#include "rpl/variable.h"

#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"

namespace Settings {
namespace {

using namespace Builder;

void AddToggle(
		SectionBuilder &builder,
		rpl::producer<QString> title,
		bool value,
		Fn<void(bool)> changed) {
	auto state = std::make_shared<rpl::variable<bool>>(value);
	builder.addButton({
		.title = std::move(title),
		.toggled = state->value(),
		.onClick = [state, changed = std::move(changed)] {
			const auto next = !state->current();
			*state = next;
			changed(next);
		},
	});
}

void Build(SectionBuilder &builder) {
	if (!Plugins::CompiledIn()) {
		builder.addDivider();
		builder.addButton({
			.title = tr::lng_settings_plugins_unavailable(),
			.st = &st::settingsButtonNoIcon,
			.onClick = [] {},
		});
		return;
	}

	const auto reloaded = std::make_shared<rpl::event_stream<>>();
	builder.add([=](const WidgetContext &ctx) {
		return SectionBuilder::WidgetToAdd{
			.widget = CreatePluginsList(
				ctx.container,
				ctx.controller,
				reloaded->events()),
		};
	});
	builder.addDivider();

	AddToggle(
		builder,
		rpl::single(u"Защита от скриншотов (exitfy)"_q),
		Plugins::ScreenshotProtectionEnabled(),
		[](bool enabled) {
			Plugins::SetScreenshotProtection(enabled);
			Ui::Toast::Show(enabled
				? u"Скриншоты окна заблокированы"_q
				: u"Скриншоты окна разрешены"_q);
		});
	builder.addDivider();

	AddToggle(builder, rpl::single(u"Режим разработчика"_q),
		Plugins::Flag(u"developer"_q, false), [](bool value) {
			Plugins::SetFlag(u"developer"_q, value);
			Ui::Toast::Show(value
				? u"Подробный лог плагинов включён"_q
				: u"Подробный лог плагинов выключен"_q);
		});
	AddToggle(builder, rpl::single(u"Компактный вид"_q),
		Plugins::Flag(u"compact"_q, false), [=](bool value) {
			Plugins::SetFlag(u"compact"_q, value);
			reloaded->fire({});
		});
	AddToggle(builder, rpl::single(u"Безопасный режим"_q),
		Plugins::Flag(u"safe"_q, true), [=](bool value) {
			Plugins::SetFlag(u"safe"_q, value);
			Plugins::Reload();
			reloaded->fire({});
		});
	AddToggle(builder, rpl::single(u"Неизвестные источники (DLL)"_q),
		Plugins::Flag(u"unknown"_q, false), [=](bool value) {
			Plugins::SetFlag(u"unknown"_q, value);
			Plugins::Reload();
			reloaded->fire({});
		});
	builder.addDividerText(rpl::single(
		u"Безопасный режим не даёт загрузить плагины, использующие сеть, "
		u"запуск процессов и ctypes. Нативные DLL загружаются только при "
		u"включённых «Неизвестных источниках»."_q));
	builder.addDivider();

	const auto uiItems = Plugins::SettingsItems();
	if (!uiItems.empty()) {
		builder.addSubsectionTitle(rpl::single(u"От плагинов"_q));
		for (const auto &[file, title] : uiItems) {
			builder.addButton({
				.title = rpl::single(title),
				.onClick = [file] {
					Plugins::InvokeSettingsItem(file);
				},
			});
		}
		builder.addDivider();
	}

	builder.addDividerText(rpl::single(
		u"Форматы: .py (Python), .js (JavaScript), .dll (C++), "
		u"HTML/CSS — для окон плагинов."_q));
	builder.addDivider();
	builder.addSubsectionTitle(rpl::single(u"Custom Profile"_q));
	builder.addDividerText(rpl::single(
		u"Градиентная шапка профиля — облегчённая версия плагина Custom Profile для десктопа."_q));

	auto bannerState = std::make_shared<rpl::variable<int>>(
		Plugins::IntFlag(u"custom_banner_preset"_q, 0));
	const auto presets = std::vector<std::pair<int, QString>>{
		{ 0, u"Выключено"_q },
		{ 1, u"Океан"_q },
		{ 2, u"Закат"_q },
		{ 3, u"Фиолет"_q },
		{ 4, u"Изумруд"_q },
		{ 5, u"Роза"_q },
		{ 6, u"Золото"_q },
	};
	for (const auto &[index, name] : presets) {
		builder.addButton({
			.title = rpl::single(name),
			.label = bannerState->value() | rpl::map([=](int value) {
				return (value == index) ? u"включён"_q : QString();
			}),
			.onClick = [=] {
				*bannerState = index;
				Plugins::SetIntFlag(u"custom_banner_preset"_q, index);
				Ui::Toast::Show(u"Шапка профиля обновлена"_q);
			},
		});
	}

	builder.addDivider();

	builder.addButton({
		.title = tr::lng_settings_plugins_open_folder(),
		.onClick = [] {
			File::ShowInFolder(Plugins::Folder());
		},
	});
	builder.addButton({
		.title = tr::lng_settings_plugins_reload(),
		.onClick = [=] {
			Plugins::Reload();
			reloaded->fire({});
			Ui::Toast::Show(tr::lng_settings_plugins_reloaded(tr::now));
		},
	});
	builder.addButton({
		.title = tr::lng_settings_plugins_docs(),
		.onClick = [] {
			File::OpenUrl(cWorkingDir() + u"PLUGINS.md"_q);
		},
	});
	builder.addButton({
		.title = tr::lng_settings_plugins_sources(),
		.onClick = [] {
			File::OpenUrl(u"https://github.com/slimedayu-crypto/telesrach"_q);
		},
	});
	builder.addButton({
		.title = tr::lng_settings_plugins_sdk(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [] {},
	});
}

class Plugins final : public Section<Plugins> {
public:
	Plugins(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;
	[[nodiscard]] base::weak_qptr<Ui::RpWidget> createPinnedToBottom(
		not_null<Ui::RpWidget*> parent) override;

private:
	void setupContent();

};

const auto kMeta = BuildHelper({
	.id = Plugins::Id(),
	.parentId = MainId(),
	.title = &tr::lng_settings_plugins,
	.icon = &st::menuIconManage,
}, [](SectionBuilder &builder) {
	Build(builder);
});

const SectionBuildMethod kPluginsSection = kMeta.build;

Plugins::Plugins(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

rpl::producer<QString> Plugins::title() {
	return tr::lng_settings_plugins();
}

base::weak_qptr<Ui::RpWidget> Plugins::createPinnedToBottom(
		not_null<Ui::RpWidget*> parent) {
	const auto content = Ui::CreateChild<Ui::RpWidget>(parent.get());
	const auto button = Ui::CreateChild<Ui::RoundButton>(
		content,
		rpl::single(u"Каталог плагинов"_q),
		st::defaultActiveButton);
	button->setFullRadius(true);
	button->setClickedCallback([] {
		File::OpenUrl(u"https://github.com/slimedayu-crypto/"
			"telesrach-plugins/tree/main/plugins-sdk/plugins"_q);
	});
	parent->widthValue() | rpl::on_next([=](int width) {
		const auto skip = st::boxRadius * 2;
		content->resize(width, button->height() + 2 * skip);
		button->moveToLeft((width - button->width()) / 2, skip, width);
	}, content->lifetime());
	return base::make_weak(not_null<Ui::RpWidget*>{ content });
}

void Plugins::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	build(content, kPluginsSection);
	Ui::ResizeFitChild(this, content);
}

} // namespace

Type PluginsId() {
	return Plugins::Id();
}

} // namespace Settings