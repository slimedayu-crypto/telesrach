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
#include "settings/settings_builder.h"
#include "settings/settings_common_session.h"
#include "ui/toast/toast.h"
#include "ui/ui_utility.h"
#include "ui/widgets/buttons.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"

#include <QtCore/QDir>

namespace Settings {
namespace {

using namespace Builder;

class Plugins final : public Section<Plugins> {
public:
	Plugins(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

const auto kMeta = BuildHelper({
	.id = Plugins::Id(),
	.parentId = MainId(),
	.title = &tr::lng_settings_plugins,
	.icon = &st::menuIconManage,
}, [](SectionBuilder &builder) {
	const auto folder = ::Plugins::Folder();

	builder.addButton({
		.id = u"plugins/open_folder"_q,
		.title = tr::lng_settings_plugins_open_folder(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [folder] {
			QDir().mkpath(folder);
			File::Launch(folder);
		},
		.keywords = { u"folder"_q, u"open"_q, u"directory"_q },
	});
	builder.addButton({
		.id = u"plugins/reload"_q,
		.title = tr::lng_settings_plugins_reload(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [] {
			::Plugins::Reload();
			Ui::Toast::Show(tr::lng_settings_plugins_reloaded(tr::now));
		},
		.keywords = { u"reload"_q, u"refresh"_q, u"rescan"_q },
	});

	builder.addSkip();
	builder.addDividerText(tr::lng_settings_plugins_description());

	if (!::Plugins::CompiledIn()) {
		builder.addDividerText(tr::lng_settings_plugins_unavailable());
		return;
	} else if (const auto error = ::Plugins::UnavailableReason();
		!error.isEmpty()) {
		builder.addDividerText(rpl::single(error));
	}

	const auto list = ::Plugins::List();
	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"plugins/installed"_q,
		.title = tr::lng_settings_plugins_installed(),
		.keywords = { u"plugins"_q, u"python"_q },
	});

	if (list.empty()) {
		builder.addDividerText(tr::lng_settings_plugins_empty());
		return;
	}

	for (const auto &info : list) {
		const auto button = builder.addButton({
			.id = u"plugins/"_q + info.file,
			.title = rpl::single(info.title),
			.st = &st::settingsButtonNoIcon,
			.toggled = rpl::single(info.enabled),
			.keywords = { u"plugin"_q, u"python"_q, info.file },
		});
		if (button) {
			const auto file = info.file;
			button->toggledValue(
			) | rpl::on_next([=](bool enabled) {
				::Plugins::SetEnabled(file, enabled);
			}, button->lifetime());
		}
		if (!info.error.isEmpty()) {
			builder.addDividerText(rpl::single(info.error));
		}
	}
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
