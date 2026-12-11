/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "plugins/plugins_manager.h"

#include "plugins/plugins_native_api.h"
#include "plugins/plugins_sdk.h"

#ifdef TDESKTOP_PYTHON_PLUGINS
#define PY_SSIZE_T_CLEAN
#include <Python.h>
#endif // TDESKTOP_PYTHON_PLUGINS

#include "api/api_common.h"
#include "apiwrap.h"
#include "core/application.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "lang/lang_instance.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "settings.h"
#include "ui/text/text_entity.h"
#include "ui/toast/toast.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QLibrary>
#include <QtCore/QMap>
#include <QtCore/QRegularExpression>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtGui/QGuiApplication>
#include <QtGui/QWindow>
#include <QtWidgets/QDialog>
#include <QtWidgets/QTextBrowser>
#include <QtWidgets/QVBoxLayout>

#ifdef Q_OS_WIN
#include <windows.h>
#endif // Q_OS_WIN

#pragma warning(push, 0)
#include "../../ThirdParty/duktape/duktape.c"
#pragma warning(pop)

#include <algorithm>
#include <utility>

namespace Plugins {
namespace {

#ifdef TDESKTOP_PYTHON_PLUGINS
constexpr auto kVersion = "1.1";
#endif // TDESKTOP_PYTHON_PLUGINS

enum class Kind {
	Python,
	Js,
	Native,
};

struct Plugin {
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
	Kind kind = Kind::Python;
#ifdef TDESKTOP_PYTHON_PLUGINS
	QString moduleName;
	PyObject *module = nullptr;
	std::vector<ChatButton> chatButtons;
#endif
	duk_context *js = nullptr;
	QLibrary *library = nullptr;
	void (*nativeShutdown)() = nullptr;
	void (*nativeMessage)(const TdPluginMessage *) = nullptr;
};

struct MessageEvent {
	quint64 peerId = 0;
	quint64 msgId = 0;
	quint64 fromId = 0;
	qint64 date = 0;
	bool out = false;
	QString text;
	QString chat;
};

std::vector<Plugin> _plugins;
bool _started = false;
QString _initError;
rpl::event_stream<> _chatButtonsChanged;

#ifdef TDESKTOP_PYTHON_PLUGINS
PyObject *_tdesktopModule = nullptr;
int _moduleCounter = 0;
Plugin *_loadingPythonPlugin = nullptr;
QString _currentFile;
struct UiItem final {
	QString file;
	QString title;
};
std::vector<UiItem> _uiItems;
#endif // TDESKTOP_PYTHON_PLUGINS

bool LoadPlugin(Plugin &plugin);
bool LoadJsPlugin(Plugin &plugin);
bool LoadNativePlugin(Plugin &plugin);
void UnloadPlugin(Plugin &plugin);
void AddUiItem(const QString &title);
void ShowHtmlDialog(const QString &title, const QString &html);

#ifdef TDESKTOP_PYTHON_PLUGINS
void DeactivateCompat(PyObject *module);
#endif // TDESKTOP_PYTHON_PLUGINS

QString NormalizeLanguage(QString language) {
	return language.trimmed().toLower().replace(u'_', u'-');
}

QString StatePath() {
	return Folder() + "/plugins.json";
}

QString LogPath() {
	return Folder() + "/plugins.log";
}

void WriteLog(const QString &text) {
	QFile file(LogPath());
	if (!file.open(QIODevice::WriteOnly
		| QIODevice::Append
		| QIODevice::Text)) {
		return;
	}
	file.write(QDateTime::currentDateTime()
		.toString("[yyyy-MM-dd hh:mm:ss] ")
		.toUtf8());
	file.write(text.toUtf8());
	file.write("\n");
}

QMap<QString, bool> ReadStates() {
	auto result = QMap<QString, bool>();
	QFile file(StatePath());
	if (!file.open(QIODevice::ReadOnly)) {
		return result;
	}
	const auto document = QJsonDocument::fromJson(file.readAll());
	if (!document.isObject()) {
		return result;
	}
	const auto object = document.object();
	for (auto i = object.begin(); i != object.end(); ++i) {
		result.insert(i.key(), i.value().toBool());
	}
	return result;
}

void WriteStates(const QMap<QString, bool> &states) {
	auto object = QJsonObject();
	for (auto i = states.begin(); i != states.end(); ++i) {
		object.insert(i.key(), i.value());
	}
	QFile file(StatePath());
	if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		file.write(QJsonDocument(object).toJson(QJsonDocument::Indented));
	}
}

QString SystemPath() {
	return Folder() + "/system.json";
}

QJsonObject ReadSystem() {
	auto file = QFile(SystemPath());
	if (!file.open(QIODevice::ReadOnly)) {
		return QJsonObject();
	}
	const auto document = QJsonDocument::fromJson(file.readAll());
	return document.isObject() ? document.object() : QJsonObject();
}

void WriteSystem(const QJsonObject &object) {
	QFile file(SystemPath());
	if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		file.write(QJsonDocument(object).toJson(QJsonDocument::Indented));
	}
}

bool GlobalEnabledImpl() {
	const auto system = ReadSystem();
	const auto value = system.value("enabled");
	return value.isBool() ? value.toBool() : true;
}

void SetGlobalEnabledImpl(bool enabled) {
	auto system = ReadSystem();
	system.insert("enabled", enabled);
	WriteSystem(system);
	if (enabled) {
		Start();
	} else {
		Stop();
	}
}

bool FlagImpl(const QString &key, bool defaultValue) {
	const auto system = ReadSystem();
	const auto value = system.value(key);
	return value.isBool() ? value.toBool() : defaultValue;
}

void SetFlagImpl(const QString &key, bool value) {
	auto system = ReadSystem();
	system.insert(key, value);
	WriteSystem(system);
}

int IntFlagImpl(const QString &key, int defaultValue) {
	const auto system = ReadSystem();
	const auto value = system.value(key);
	return value.isDouble() ? int(value.toDouble()) : defaultValue;
}

void SetIntFlagImpl(const QString &key, int value) {
	auto system = ReadSystem();
	system.insert(key, value);
	WriteSystem(system);
}

QString ReadMeta(const QString &source, const QString &name) {
	const auto pattern = QRegularExpression(
		"^__" + name + "__\\s*=\\s*[\"'](.*)[\"']\\s*$",
		QRegularExpression::MultilineOption);
	const auto match = pattern.match(source);
	return match.hasMatch() ? match.captured(1).trimmed() : QString();
}

QStringList ReadRequirements(const QString &source) {
	const auto list = QRegularExpression(
		"^__requirements__\\s*=\\s*\\[([^\\]]*)\\]",
		QRegularExpression::MultilineOption).match(source);
	if (!list.hasMatch()) {
		return {};
	}
	const auto item = QRegularExpression("[\"']([^\"']+)[\"']");
	auto result = QStringList();
	auto i = item.globalMatch(list.captured(1));
	while (i.hasNext()) {
		result.push_back(i.next().captured(1));
	}
	return result;
}

void FillMeta(Plugin &plugin) {
	auto file = QFile(Folder() + "/" + plugin.file);
	if (!file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto source = QString::fromUtf8(file.readAll());
	const auto name = ReadMeta(source, u"name"_q);
	if (!name.isEmpty()) {
		plugin.title = name;
	}
	plugin.id = ReadMeta(source, u"id"_q);
	plugin.version = ReadMeta(source, u"version"_q);
	plugin.author = ReadMeta(source, u"author"_q);
	plugin.description = ReadMeta(source, u"description"_q);
	plugin.sdk = ReadMeta(source, u"sdk_version"_q);
	plugin.requirements = ReadRequirements(source);
	if (plugin.id.isEmpty()) {
		plugin.id = QFileInfo(plugin.file).completeBaseName();
	}
}

bool WriteSdkFiles() {
	const auto root = Folder() + "/.sdk";
	const auto marker = QString("//===FILE: ");
	auto current = QString();
	auto buffer = QStringList();
	const auto flush = [&] {
		if (current.isEmpty()) {
			return;
		}
		const auto path = root + "/" + current;
		QDir().mkpath(QFileInfo(path).absolutePath());
		auto file = QFile(path);
		if (file.open(QIODevice::WriteOnly
			| QIODevice::Truncate
			| QIODevice::Text)) {
			file.write(buffer.join('\n').toUtf8());
			file.write("\n");
		}
		buffer.clear();
	};
	const auto lines = QString::fromUtf8(Sdk::kFiles).split('\n');
	for (const auto &line : lines) {
		if (line.startsWith(marker)) {
			flush();
			current = line.mid(marker.size()).trimmed();
			if (current.endsWith("===")) {
				current.chop(3);
			}
			current = current.trimmed();
		} else if (!current.isEmpty()) {
			buffer.push_back(line);
		}
	}
	flush();
	return true;
}

void Refresh() {
	_plugins.clear();
	const auto folder = QDir(Folder());
	const auto files = folder.entryList(
		{ "*.py", "*.plugin", "*.js", "*.dll" },
		QDir::Files,
		QDir::Name);
	const auto states = ReadStates();
	_plugins.reserve(files.size());
	for (const auto &file : files) {
		auto plugin = Plugin();
		plugin.file = file;
		plugin.title = QFileInfo(file).completeBaseName();
		plugin.enabled = states.value(file, false);
		FillMeta(plugin);
		_plugins.push_back(std::move(plugin));
	}
	if (_started) {
		for (auto &plugin : _plugins) {
			if (plugin.enabled) {
				LoadPlugin(plugin);
			}
		}
	}
}

#ifdef TDESKTOP_PYTHON_PLUGINS
QString FetchPythonError() {
	if (!PyErr_Occurred()) {
		return QString();
	}
	PyObject *type = nullptr;
	PyObject *value = nullptr;
	PyObject *traceback = nullptr;
	PyErr_Fetch(&type, &value, &traceback);
	PyErr_NormalizeException(&type, &value, &traceback);
	auto result = QString();
	const auto object = value ? value : type;
	if (object) {
		if (const auto string = PyObject_Str(object)) {
			if (const auto utf8 = PyUnicode_AsUTF8(string)) {
				result = QString::fromUtf8(utf8);
			}
			Py_DECREF(string);
		}
	}
	Py_XDECREF(type);
	Py_XDECREF(value);
	Py_XDECREF(traceback);
	PyErr_Clear();
	return result.isEmpty() ? u"Unknown Python error."_q : result;
}

QString ModuleName(const QString &file, int index) {
	auto base = QFileInfo(file).completeBaseName();
	base.replace(QRegularExpression("[^A-Za-z0-9_]"), "_");
	if (base.isEmpty() || base[0].isDigit()) {
		base.prepend("plugin_");
	}
	return "tdesktop_plugin_" + base + "_" + QString::number(index);
}

void UnloadPlugin(Plugin &plugin) {
	if (plugin.kind == Kind::Js) {
		if (plugin.js) {
			if (duk_get_global_string(plugin.js, "onUnload")) {
				if (duk_pcall(plugin.js, 0) != 0) {
					WriteLog(u"Plugin '"_q + plugin.file + u"' onUnload error: "_q
						+ QString::fromUtf8(duk_safe_to_string(plugin.js, -1)));
				}
				duk_pop(plugin.js);
			}
			duk_destroy_heap(plugin.js);
			plugin.js = nullptr;
		}
		plugin.loaded = false;
		return;
	}
	if (plugin.kind == Kind::Native) {
		if (plugin.nativeShutdown) {
			plugin.nativeShutdown();
		}
		if (plugin.library) {
			plugin.library->unload();
			delete plugin.library;
			plugin.library = nullptr;
		}
		plugin.nativeShutdown = nullptr;
		plugin.nativeMessage = nullptr;
		plugin.loaded = false;
		return;
	}
	if (!plugin.module) {
		return;
	}
	const auto hasOnUnload = PyObject_HasAttrString(plugin.module, "on_unload");
	const auto hasAyuUnload = PyObject_HasAttrString(
		plugin.module,
		"on_plugin_unload");
	if (hasOnUnload || hasAyuUnload) {
		const auto result = PyObject_CallMethod(
			plugin.module,
			hasOnUnload ? "on_unload" : "on_plugin_unload",
			nullptr);
		if (!result) {
			WriteLog(u"Plugin '"_q + plugin.file + u"' on_unload error: "_q
				+ FetchPythonError());
		} else {
			Py_DECREF(result);
		}
	} else {
		DeactivateCompat(plugin.module);
	}
	if (const auto modules = PyImport_GetModuleDict()) {
		const auto name = plugin.moduleName.toUtf8();
		PyDict_DelItemString(modules, name.constData());
		PyErr_Clear();
	}
	Py_DECREF(plugin.module);
	plugin.module = nullptr;
	plugin.moduleName.clear();
	plugin.loaded = false;
}

QString AttrString(PyObject *object, const char *name) {
	const auto value = PyObject_GetAttrString(object, name);
	auto result = QString();
	if (value && PyUnicode_Check(value)) {
		if (const auto utf8 = PyUnicode_AsUTF8(value)) {
			result = QString::fromUtf8(utf8).trimmed();
		}
	}
	Py_XDECREF(value);
	PyErr_Clear();
	return result;
}

bool ActivateCompat(Plugin &plugin, PyObject *module) {
	const auto compat = PyImport_ImportModule("tdesktop_compat");
	if (!compat) {
		plugin.error = FetchPythonError();
		WriteLog(u"Plugin '"_q + plugin.file
			+ u"' compat layer error: "_q + plugin.error);
		return false;
	}
	const auto id = plugin.id.toUtf8();
	const auto result = PyObject_CallMethod(
		compat,
		"activate",
		"Os",
		module,
		id.constData());
	Py_DECREF(compat);
	if (!result) {
		plugin.error = FetchPythonError();
		WriteLog(u"Plugin '"_q + plugin.file
			+ u"' on_plugin_load error: "_q + plugin.error);
		return false;
	}
	Py_DECREF(result);
	return true;
}

void DeactivateCompat(PyObject *module) {
	const auto compat = PyImport_ImportModule("tdesktop_compat");
	if (!compat) {
		PyErr_Clear();
		return;
	}
	const auto result = PyObject_CallMethod(compat, "deactivate", "O", module);
	if (!result) {
		PyErr_Clear();
	} else {
		Py_DECREF(result);
	}
	Py_DECREF(compat);
}

bool SendMessageSync(quint64 peerId, const QString &text);
Main::Session *ActiveSession();

duk_ret_t JsLog(duk_context *ctx) {
	const auto text = QString::fromUtf8(duk_require_string(ctx, 0));
	WriteLog(u"[js] "_q + text);
	return 0;
}

duk_ret_t JsNotify(duk_context *ctx) {
	const auto text = QString::fromUtf8(duk_require_string(ctx, 0));
	crl::on_main([=] { Ui::Toast::Show(text); });
	return 0;
}

duk_ret_t JsSend(duk_context *ctx) {
	const auto peer = quint64(duk_require_number(ctx, 0));
	const auto text = QString::fromUtf8(duk_require_string(ctx, 1));
	duk_push_boolean(ctx, SendMessageSync(peer, text) ? 1 : 0);
	return 1;
}

duk_ret_t JsMe(duk_context *ctx) {
	duk_push_object(ctx);
	if (const auto session = ActiveSession()) {
		const auto user = session->user();
		duk_push_number(ctx, double(user->id.value));
		duk_put_prop_string(ctx, -2, "id");
		duk_push_string(ctx, user->name().toUtf8().constData());
		duk_put_prop_string(ctx, -2, "name");
	}
	return 1;
}

void ShowHtmlDialog(const QString &title, const QString &html) {
	crl::on_main([=] {
		auto dialog = new QDialog;
		dialog->setWindowTitle(title);
		dialog->resize(720, 620);
		auto layout = new QVBoxLayout(dialog);
		auto view = new QTextBrowser(dialog);
		view->setOpenExternalLinks(true);
		view->setHtml(html);
		layout->addWidget(view);
		dialog->setAttribute(Qt::WA_DeleteOnClose);
		dialog->show();
		dialog->raise();
		dialog->activateWindow();
	});
}

duk_ret_t JsShowHtml(duk_context *ctx) {
	const auto title = QString::fromUtf8(duk_require_string(ctx, 0));
	const auto html = QString::fromUtf8(duk_require_string(ctx, 1));
	ShowHtmlDialog(title, html);
	return 0;
}

duk_ret_t JsUiAddItem(duk_context *ctx) {
	const auto title = duk_get_string(ctx, 0);
	if (title && !_currentFile.isEmpty()) {
		AddUiItem(QString::fromUtf8(title));
	}
	return 0;
}

duk_ret_t JsUiBanner(duk_context *ctx) {
	SetIntFlagImpl(
		u"custom_banner_preset"_q,
		duk_is_number(ctx, 0) ? int(duk_get_number(ctx, 0)) : 0);
	return 0;
}

void RegisterJsApi(duk_context *ctx) {
	duk_push_global_object(ctx);
	duk_push_object(ctx);
	duk_push_c_function(ctx, JsLog, 1);
	duk_put_prop_string(ctx, -2, "log");
	duk_push_c_function(ctx, JsNotify, 1);
	duk_put_prop_string(ctx, -2, "notify");
	duk_push_c_function(ctx, JsSend, 2);
	duk_put_prop_string(ctx, -2, "sendMessage");
	duk_push_c_function(ctx, JsMe, 0);
	duk_put_prop_string(ctx, -2, "me");
	duk_push_c_function(ctx, JsShowHtml, 2);
	duk_put_prop_string(ctx, -2, "showHtml");
	duk_push_object(ctx);
	duk_push_c_function(ctx, JsUiAddItem, 1);
	duk_put_prop_string(ctx, -2, "addSettingsItem");
	duk_push_c_function(ctx, JsUiBanner, 1);
	duk_put_prop_string(ctx, -2, "setBannerPreset");
	duk_push_c_function(ctx, JsShowHtml, 2);
	duk_put_prop_string(ctx, -2, "showHtml");
	duk_put_prop_string(ctx, -2, "ui");
	duk_push_string(ctx, Folder().toUtf8().constData());
	duk_put_prop_string(ctx, -2, "pluginDir");
	duk_put_prop_string(ctx, -2, "tdesktop");
	duk_pop(ctx);
}

QString JsGlobalString(duk_context *ctx, const char *name) {
	if (!duk_get_global_string(ctx, name)) {
		duk_pop(ctx);
		return QString();
	}
	auto result = QString();
	if (duk_is_string(ctx, -1)) {
		result = QString::fromUtf8(duk_to_string(ctx, -1));
	}
	duk_pop(ctx);
	return result;
}

bool LoadJsPlugin(Plugin &plugin) {
	const auto path = Folder() + "/" + plugin.file;
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		plugin.error = u"Could not read \""_q + path + u"\"."_q;
		WriteLog(plugin.error);
		return false;
	}
	const auto source = file.readAll();
	auto ctx = duk_create_heap_default();
	if (!ctx) {
		plugin.error = u"Could not create a JavaScript context."_q;
		WriteLog(plugin.error);
		return false;
	}
	RegisterJsApi(ctx);
	if (duk_peval_lstring(ctx, source.constData(), size_t(source.size())) != 0) {
		plugin.error = QString::fromUtf8(duk_safe_to_string(ctx, -1));
		duk_pop(ctx);
		WriteLog(u"Plugin '"_q + plugin.file + u"' js error: "_q + plugin.error);
		duk_destroy_heap(ctx);
		return false;
	}
	duk_pop(ctx);
	if (const auto value = JsGlobalString(ctx, "PLUGIN_NAME"); !value.isEmpty()) {
		plugin.title = value;
	}
	if (const auto value = JsGlobalString(ctx, "PLUGIN_VERSION"); !value.isEmpty()) {
		plugin.version = value;
	}
	if (const auto value = JsGlobalString(ctx, "PLUGIN_AUTHOR"); !value.isEmpty()) {
		plugin.author = value;
	}
	if (const auto value = JsGlobalString(ctx, "PLUGIN_DESCRIPTION"); !value.isEmpty()) {
		plugin.description = value;
	}
	if (duk_get_global_string(ctx, "onLoad")) {
		if (duk_pcall(ctx, 0) != 0) {
			plugin.error = QString::fromUtf8(duk_safe_to_string(ctx, -1));
			WriteLog(u"Plugin '"_q + plugin.file + u"' onLoad error: "_q + plugin.error);
		}
		duk_pop(ctx);
	}
	plugin.kind = Kind::Js;
	plugin.js = ctx;
	plugin.loaded = true;
	plugin.error.clear();
	WriteLog(u"Plugin '"_q + plugin.file + u"' (js) loaded."_q);
	return true;
}

void NativeLog(const char *utf8) {
	WriteLog(QString::fromUtf8(utf8));
}

void NativeNotify(const char *utf8) {
	const auto text = QString::fromUtf8(utf8);
	crl::on_main([=] { Ui::Toast::Show(text); });
}

int NativeSend(uint64_t peerId, const char *utf8) {
	return SendMessageSync(peerId, QString::fromUtf8(utf8)) ? 1 : 0;
}

uint64_t NativeMe() {
	const auto session = ActiveSession();
	return session ? uint64_t(session->user()->id.value) : 0;
}

bool LoadNativePlugin(Plugin &plugin) {
	const auto path = Folder() + "/" + plugin.file;
	auto library = new QLibrary(path);
	if (!library->load()) {
		plugin.error = library->errorString();
		WriteLog(u"Plugin '"_q + plugin.file + u"' load error: "_q + plugin.error);
		delete library;
		return false;
	}
	const auto apiVersion = reinterpret_cast<uint32_t(*)()>(
		library->resolve("tdplugin_api_version"));
	const auto init = reinterpret_cast<uint32_t(*)(const TdPluginHost *)>(
		library->resolve("tdplugin_init"));
	if (!init || (apiVersion && apiVersion() != TD_PLUGIN_API_VERSION)) {
		plugin.error = u"Unsupported native plugin ABI."_q;
		WriteLog(u"Plugin '"_q + plugin.file + u"': "_q + plugin.error);
		library->unload();
		delete library;
		return false;
	}
	auto host = TdPluginHost();
	host.version = TD_PLUGIN_API_VERSION;
	host.log = &NativeLog;
	host.notify = &NativeNotify;
	host.sendMessage = &NativeSend;
	host.meId = &NativeMe;
	if (init(&host) != 0) {
		plugin.error = u"tdplugin_init failed."_q;
		WriteLog(u"Plugin '"_q + plugin.file + u"': "_q + plugin.error);
		library->unload();
		delete library;
		return false;
	}
	const auto meta = [&](const char *symbol) -> QString {
		const auto fn = reinterpret_cast<const char*(*)()>(
			library->resolve(symbol));
		return fn ? QString::fromUtf8(fn()) : QString();
	};
	if (const auto value = meta("tdplugin_name"); !value.isEmpty()) {
		plugin.title = value;
	}
	if (const auto value = meta("tdplugin_version"); !value.isEmpty()) {
		plugin.version = value;
	}
	if (const auto value = meta("tdplugin_author"); !value.isEmpty()) {
		plugin.author = value;
	}
	if (const auto value = meta("tdplugin_description"); !value.isEmpty()) {
		plugin.description = value;
	}
	plugin.nativeShutdown = reinterpret_cast<void(*)()>(
		library->resolve("tdplugin_shutdown"));
	plugin.nativeMessage = reinterpret_cast<void(*)(const TdPluginMessage*)>(
		library->resolve("tdplugin_on_message"));
	plugin.library = library;
	plugin.kind = Kind::Native;
	plugin.loaded = true;
	plugin.error.clear();
	WriteLog(u"Plugin '"_q + plugin.file + u"' (native) loaded."_q);
	return true;
}

bool LoadPythonPlugin(Plugin &plugin) {
	if (plugin.loaded || plugin.module) {
		return plugin.loaded;
	}
	const auto loading = QScopedValueRollback(_loadingPythonPlugin, &plugin);
	plugin.chatButtons.clear();
	const auto path = Folder() + "/" + plugin.file;
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		plugin.error = u"Could not read \""_q + path + u"\"."_q;
		WriteLog(plugin.error);
		return false;
	}
	const auto source = file.readAll();
	const auto pathUtf8 = path.toUtf8();
	const auto code = Py_CompileString(
		source.constData(),
		pathUtf8.constData(),
		Py_file_input);
	if (!code) {
		plugin.error = FetchPythonError();
		WriteLog(u"Plugin '"_q + plugin.file + u"' compile error: "_q
			+ plugin.error);
		return false;
	}
	plugin.moduleName = ModuleName(plugin.file, ++_moduleCounter);
	const auto nameUtf8 = plugin.moduleName.toUtf8();
	auto module = PyModule_New(nameUtf8.constData());
	if (!module) {
		plugin.error = FetchPythonError();
		WriteLog(u"Plugin '"_q + plugin.file + u"' module error: "_q
			+ plugin.error);
		Py_DECREF(code);
		plugin.moduleName.clear();
		return false;
	}
	PyModule_AddStringConstant(module, "__file__", pathUtf8.constData());
	const auto globals = PyModule_GetDict(module);
	PyDict_SetItemString(globals, "__builtins__", PyEval_GetBuiltins());
	const auto modules = PyImport_GetModuleDict();
	PyDict_SetItemString(modules, nameUtf8.constData(), module);

	const auto result = PyEval_EvalCode(code, globals, globals);
	Py_DECREF(code);
	if (!result) {
		plugin.error = FetchPythonError();
		WriteLog(u"Plugin '"_q + plugin.file + u"' load error: "_q
			+ plugin.error);
		PyDict_DelItemString(modules, nameUtf8.constData());
		PyErr_Clear();
		Py_DECREF(module);
		plugin.moduleName.clear();
		return false;
	}
	Py_DECREF(result);

	if (PyObject_HasAttrString(module, "PLUGIN_NAME")) {
		const auto value = PyObject_GetAttrString(module, "PLUGIN_NAME");
		if (value && PyUnicode_Check(value)) {
			if (const auto utf8 = PyUnicode_AsUTF8(value)) {
				const auto title = QString::fromUtf8(utf8).trimmed();
				if (!title.isEmpty()) {
					plugin.title = title;
				}
			}
		}
		Py_XDECREF(value);
		PyErr_Clear();
	}
	if (const auto name = AttrString(module, "__name__"); !name.isEmpty()) {
		plugin.title = name;
	}
	if (const auto value = AttrString(module, "__version__"); !value.isEmpty()) {
		plugin.version = value;
	}
	if (const auto value = AttrString(module, "__author__"); !value.isEmpty()) {
		plugin.author = value;
	}
	if (const auto value = AttrString(module, "__description__");
		!value.isEmpty()) {
		plugin.description = value;
	}
	if (const auto value = AttrString(module, "__sdk_version__");
		!value.isEmpty()) {
		plugin.sdk = value;
	}

	const auto hasOnLoad = PyObject_HasAttrString(module, "on_load");
	const auto hasAyuLoad = PyObject_HasAttrString(module, "on_plugin_load");
	if (hasOnLoad || hasAyuLoad) {
		const auto loaded = PyObject_CallMethod(
			module,
			hasOnLoad ? "on_load" : "on_plugin_load",
			nullptr);
		if (!loaded) {
			plugin.error = FetchPythonError();
			WriteLog(u"Plugin '"_q + plugin.file + u"' on_load error: "_q
				+ plugin.error);
			PyDict_DelItemString(modules, nameUtf8.constData());
			PyErr_Clear();
			Py_DECREF(module);
			plugin.moduleName.clear();
			return false;
		}
		Py_DECREF(loaded);
	} else if (!ActivateCompat(plugin, module)) {
		PyDict_DelItemString(modules, nameUtf8.constData());
		PyErr_Clear();
		Py_DECREF(module);
		plugin.moduleName.clear();
		return false;
	}

	plugin.module = module;
	plugin.loaded = true;
	plugin.error.clear();
	WriteLog(u"Plugin '"_q + plugin.file + u"' loaded."_q);
	return true;
}

QString ReadSourceText(const QString &path) {
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return QString();
	}
	return QString::fromUtf8(file.readAll());
}

QString DangerousPattern(const QString &source) {
	static const QString patterns[] = {
		u"socket"_q,
		u"subprocess"_q,
		u"ctypes"_q,
		u"urllib"_q,
		u"http.client"_q,
		u"requests"_q,
		u"os.system"_q,
		u"popen"_q,
	};
	for (const auto &pattern : patterns) {
		if (source.contains(pattern)) {
			return pattern;
		}
	}
	return QString();
}

bool LoadPlugin(Plugin &plugin) {
	if (plugin.loaded) {
		return true;
	}
	_currentFile = plugin.file;
	const auto suffix = QFileInfo(plugin.file).suffix().toLower();
	if (FlagImpl(u"safe"_q, true)) {
		const auto found = DangerousPattern(ReadSourceText(plugin.file));
		if (!found.isEmpty()) {
			plugin.error = u"заблокирован безопасным режимом ("_q
				+ found + u")"_q;
			WriteLog(u"Plugin '"_q + plugin.file + u"': "_q + plugin.error);
			return false;
		}
	}
	if ((suffix == u"dll"_q) && !FlagImpl(u"unknown"_q, false)) {
		plugin.error = u"нативные DLL отключены: включите "
			u"«Неизвестные источники»"_q;
		WriteLog(u"Plugin '"_q + plugin.file + u"': "_q + plugin.error);
		return false;
	}
	if (suffix == u"js"_q) {
		return LoadJsPlugin(plugin);
	} else if (suffix == u"dll"_q) {
		return LoadNativePlugin(plugin);
	}
#ifdef TDESKTOP_PYTHON_PLUGINS
	return LoadPythonPlugin(plugin);
#else // TDESKTOP_PYTHON_PLUGINS
	plugin.error = u"Python plugins are not supported in this build."_q;
	WriteLog(plugin.error);
	return false;
#endif // TDESKTOP_PYTHON_PLUGINS
}

void DispatchNative(Plugin &plugin, const MessageEvent &event) {
	if (!plugin.nativeMessage) {
		return;
	}
	const auto text = event.text.toUtf8();
	const auto chat = event.chat.toUtf8();
	auto message = TdPluginMessage();
	message.text = text.constData();
	message.chat = chat.constData();
	message.peerId = event.peerId;
	message.msgId = event.msgId;
	message.fromId = event.fromId;
	message.date = event.date;
	message.out = event.out;
	plugin.nativeMessage(&message);
}

void DispatchJs(Plugin &plugin, const MessageEvent &event) {
	auto ctx = plugin.js;
	if (!ctx || !duk_get_global_string(ctx, "onMessage")) {
		if (ctx) {
			duk_pop(ctx);
		}
		return;
	}
	const auto push = [&](const char *name, double value) {
		duk_push_number(ctx, value);
		duk_put_prop_string(ctx, -2, name);
	};
	const auto pushText = [&](const char *name, const QString &value) {
		duk_push_string(ctx, value.toUtf8().constData());
		duk_put_prop_string(ctx, -2, name);
	};
	duk_push_object(ctx);
	pushText("text", event.text);
	pushText("chat", event.chat);
	push("peer_id", double(event.peerId));
	push("msg_id", double(event.msgId));
	push("from_id", double(event.fromId));
	push("date", double(event.date));
	duk_push_boolean(ctx, event.out ? 1 : 0);
	duk_put_prop_string(ctx, -2, "out");
	if (duk_pcall(ctx, 1) != 0) {
		plugin.error = QString::fromUtf8(duk_safe_to_string(ctx, -1));
		WriteLog(u"Plugin '"_q + plugin.file + u"' onMessage error: "_q
			+ plugin.error);
	}
	duk_pop(ctx);
}

void DispatchMessage(const MessageEvent &event) {
	if (!_started) {
		return;
	}
	if (FlagImpl(u"developer"_q, false)) {
		WriteLog(u"dispatch: from="_q + QString::number(event.fromId)
			+ u" out="_q + (event.out ? u"1"_q : u"0"_q)
			+ u" text="_q + event.text.left(120));
	}
	const auto dict = PyDict_New();
	if (!dict) {
		FetchPythonError();
		return;
	}
	const auto setInt = [&](const char *name, quint64 value) {
		const auto object = PyLong_FromUnsignedLongLong(value);
		if (object) {
			PyDict_SetItemString(dict, name, object);
			Py_DECREF(object);
		}
	};
	const auto setString = [&](const char *name, const QString &value) {
		const auto utf8 = value.toUtf8();
		const auto object = PyUnicode_FromStringAndSize(
			utf8.constData(),
			utf8.size());
		if (object) {
			PyDict_SetItemString(dict, name, object);
			Py_DECREF(object);
		}
	};
	setInt("peer_id", event.peerId);
	setInt("msg_id", event.msgId);
	setInt("from_id", event.fromId);
	setInt("date", quint64(event.date));
	PyDict_SetItemString(
		dict,
		"out",
		event.out ? Py_True : Py_False);
	setString("text", event.text);
	setString("chat", event.chat);

	for (auto &plugin : _plugins) {
		if (!plugin.loaded) {
			continue;
		}
		_currentFile = plugin.file;
		if (plugin.kind == Kind::Js) {
			DispatchJs(plugin, event);
			continue;
		} else if (plugin.kind == Kind::Native) {
			DispatchNative(plugin, event);
			continue;
		}
		if (!plugin.module
			|| !PyObject_HasAttrString(plugin.module, "on_message")) {
			continue;
		}
		const auto result = PyObject_CallMethod(
			plugin.module,
			"on_message",
			"O",
			dict);
		if (!result) {
			plugin.error = FetchPythonError();
			WriteLog(u"Plugin '"_q + plugin.file + u"' on_message error: "_q
				+ plugin.error);
		} else {
			Py_DECREF(result);
		}
	}
	Py_DECREF(dict);
}

void AddUiItem(const QString &title) {
	for (const auto &item : _uiItems) {
		if (item.file == _currentFile && item.title == title) {
			return;
		}
	}
	_uiItems.push_back({ _currentFile, title });
}

bool InterceptOutgoingImpl(const QString &text, quint64 peerId) {
	if (!_started || text.isEmpty()) {
		return false;
	}
	const auto utf8 = text.toUtf8();
	const auto peer = double(peerId);
	auto blocked = false;
	for (auto &plugin : _plugins) {
		if (!plugin.loaded) {
			continue;
		}
		if (plugin.kind == Kind::Js) {
			auto ctx = plugin.js;
			if (!ctx || !duk_get_global_string(ctx, "onOutgoing")) {
				if (ctx) {
					duk_pop(ctx);
				}
				continue;
			}
			duk_push_string(ctx, utf8.constData());
			duk_push_number(ctx, peer);
			if (duk_pcall(ctx, 2) != 0) {
				plugin.error = QString::fromUtf8(duk_safe_to_string(ctx, -1));
				WriteLog(u"Plugin '"_q + plugin.file
					+ u"' onOutgoing error: "_q + plugin.error);
			} else if (duk_get_boolean(ctx, -1)) {
				blocked = true;
			}
			duk_pop(ctx);
			continue;
		} else if (plugin.kind == Kind::Native) {
			continue;
		}
		if (!plugin.module
			|| !PyObject_HasAttrString(plugin.module, "on_outgoing")) {
			continue;
		}
		const auto result = PyObject_CallMethod(
			plugin.module,
			"on_outgoing",
			"sK",
			utf8.constData(),
			static_cast<unsigned long long>(peerId));
		if (!result) {
			plugin.error = FetchPythonError();
			WriteLog(u"Plugin '"_q + plugin.file
				+ u"' on_outgoing error: "_q + plugin.error);
		} else {
			if (PyObject_IsTrue(result) == 1) {
				blocked = true;
			}
			Py_DECREF(result);
		}
	}
	return blocked;
}

void InvokeSettingsItemImpl(const QString &file) {
	auto index = -1;
	for (auto i = 0, count = int(_plugins.size()); i != count; ++i) {
		if (_plugins[i].file == file) {
			index = i;
			break;
		}
	}
	if (index < 0) {
		return;
	}
	auto &plugin = _plugins[index];
	_currentFile = plugin.file;
	if (plugin.kind == Kind::Js) {
		auto ctx = plugin.js;
		if (!ctx || !duk_get_global_string(ctx, "onSettingsItem")) {
			if (ctx) {
				duk_pop(ctx);
			}
			return;
		}
		if (duk_pcall(ctx, 0) != 0) {
			plugin.error = QString::fromUtf8(duk_safe_to_string(ctx, -1));
			WriteLog(u"Plugin '"_q + plugin.file
				+ u"' onSettingsItem error: "_q + plugin.error);
		}
		duk_pop(ctx);
		return;
	}
	if (!plugin.module
		|| !PyObject_HasAttrString(plugin.module, "on_settings_item")) {
		return;
	}
	const auto result = PyObject_CallMethod(
		plugin.module,
		"on_settings_item",
		"");
	if (!result) {
		plugin.error = FetchPythonError();
		WriteLog(u"Plugin '"_q + plugin.file
			+ u"' on_settings_item error: "_q + plugin.error);
	} else {
		Py_DECREF(result);
	}
}

std::vector<std::pair<QString, QString>> SettingsItemsImpl() {
	auto result = std::vector<std::pair<QString, QString>>();
	result.reserve(_uiItems.size());
	for (const auto &item : _uiItems) {
		result.push_back({ item.file, item.title });
	}
	return result;
}

PyObject *TdUiAddItem(PyObject *, PyObject *args) {
	const char *title = nullptr;
	if (!PyArg_ParseTuple(args, "s", &title)) {
		return nullptr;
	}
	AddUiItem(QString::fromUtf8(title));
	Py_RETURN_NONE;
}

PyObject *TdUiBanner(PyObject *, PyObject *args) {
	int preset = 0;
	if (!PyArg_ParseTuple(args, "i", &preset)) {
		return nullptr;
	}
	SetIntFlagImpl(u"custom_banner_preset"_q, preset);
	Py_RETURN_NONE;
}

bool ReadChatString(PyObject *object, QString &result) {
	if (!object || !PyUnicode_Check(object)) {
		PyErr_SetString(PyExc_TypeError, "Expected a string.");
		return false;
	}
	auto size = Py_ssize_t(0);
	const auto utf8 = PyUnicode_AsUTF8AndSize(object, &size);
	if (!utf8) {
		return false;
	}
	result = QString::fromUtf8(utf8, size);
	return true;
}

bool ReadChatLabel(PyObject *object, ChatLabel &result) {
	if (!object || !PyDict_Check(object)) {
		auto label = QString();
		if (!ReadChatString(object, label)) {
			return false;
		}
		result.insert(u"en"_q, label);
		return true;
	}
	auto position = Py_ssize_t(0);
	auto key = static_cast<PyObject*>(nullptr);
	auto value = static_cast<PyObject*>(nullptr);
	while (PyDict_Next(object, &position, &key, &value)) {
		auto code = QString();
		auto label = QString();
		if (!ReadChatString(key, code) || !ReadChatString(value, label)) {
			return false;
		}
		result.insert(NormalizeLanguage(std::move(code)), label);
	}
	return true;
}

PyObject *TdUiAddChatButton(PyObject *, PyObject *args) {
	auto id = static_cast<PyObject*>(nullptr);
	auto label = static_cast<PyObject*>(nullptr);
	if (!PyArg_ParseTuple(args, "UO:add_chat_button", &id, &label)) {
		return nullptr;
	}
	if (QThread::currentThread() != QCoreApplication::instance()->thread()
		|| !_loadingPythonPlugin) {
		PyErr_SetString(PyExc_RuntimeError, "Register buttons during plugin load.");
		return nullptr;
	}
	auto button = ChatButton{ .owner = _loadingPythonPlugin->moduleName };
	if (!ReadChatString(id, button.id) || !ReadChatLabel(label, button.label)) {
		return nullptr;
	}
	if (button.id.isEmpty() || button.label.isEmpty()) {
		PyErr_SetString(PyExc_ValueError, "A button needs an id and a label.");
		return nullptr;
	}
	auto &buttons = _loadingPythonPlugin->chatButtons;
	const auto existing = std::find_if(
		buttons.begin(),
		buttons.end(),
		[&](const ChatButton &item) { return item.id == button.id; });
	if (existing == buttons.end()) {
		buttons.push_back(std::move(button));
	} else {
		*existing = std::move(button);
	}
	Py_RETURN_NONE;
}

PyObject *TdLanguage(PyObject *, PyObject *) {
	if (QThread::currentThread() != QCoreApplication::instance()->thread()) {
		PyErr_SetString(PyExc_RuntimeError, "Read the language on the UI thread.");
		return nullptr;
	}
	const auto &pack = Lang::GetInstance();
	const auto code = NormalizeLanguage(pack.isCustom() ? pack.baseId() : pack.id());
	const auto utf8 = (code.isEmpty() ? u"en"_q : code).toUtf8();
	return PyUnicode_FromStringAndSize(utf8.constData(), utf8.size());
}

bool ReadChatPanel(PyObject *object, ChatPanel &panel) {
	if (!PyDict_Check(object)) {
		PyErr_SetString(PyExc_TypeError, "A panel must be a dict.");
		return false;
	}
	if (!ReadChatLabel(PyDict_GetItemString(object, "title"), panel.title)) {
		return false;
	}
	if (const auto search = PyDict_GetItemString(object, "search")) {
		if (!ReadChatLabel(search, panel.search)) {
			return false;
		}
	}
	const auto controls = PyDict_GetItemString(object, "controls");
	if (!controls || !PyList_Check(controls)) {
		PyErr_SetString(PyExc_TypeError, "Panel controls must be a list.");
		return false;
	}
	for (auto index = Py_ssize_t(0), count = PyList_GET_SIZE(controls);
			index != count;
			++index) {
		const auto item = PyList_GET_ITEM(controls, index);
		if (!PyDict_Check(item)) {
			PyErr_SetString(PyExc_TypeError, "A panel control must be a dict.");
			return false;
		}
		auto control = ChatControl();
		auto type = QString();
		if (!ReadChatString(PyDict_GetItemString(item, "type"), type)
			|| !ReadChatLabel(PyDict_GetItemString(item, "label"), control.label)) {
			return false;
		}
		if (type == u"button"_q) {
			control.type = ChatControlType::Button;
		} else if (type == u"input"_q) {
			control.type = ChatControlType::Input;
		} else if (type != u"text"_q) {
			PyErr_SetString(PyExc_ValueError, "Unknown panel control type.");
			return false;
		}
		if (control.type != ChatControlType::Text
			&& !ReadChatString(PyDict_GetItemString(item, "action"), control.action)) {
			return false;
		}
		if (const auto value = PyDict_GetItemString(item, "value")) {
			if (!ReadChatString(value, control.value)) {
				return false;
			}
		}
		panel.controls.push_back(std::move(control));
	}
	return true;
}

bool ReadChatResult(PyObject *object, ChatResult &result) {
	if (object == Py_None) {
		return true;
	}
	if (!PyDict_Check(object)) {
		PyErr_SetString(PyExc_TypeError, "A chat action must return None or a dict.");
		return false;
	}
	if (const auto draft = PyDict_GetItemString(object, "draft")) {
		if (!ReadChatString(draft, result.draft)) {
			return false;
		}
	}
	if (const auto panel = PyDict_GetItemString(object, "panel")) {
		return ReadChatPanel(panel, result.panel.emplace());
	}
	return true;
}

PyMethodDef TdesktopUiMethods[] = {
	{ "add_chat_button", TdUiAddChatButton, METH_VARARGS,
		"Register a chat button during plugin load." },
	{ "add_settings_item", TdUiAddItem, METH_VARARGS,
		"Add a row to Settings > Plugins: ui.add_settings_item(title)." },
	{ "set_banner_preset", TdUiBanner, METH_VARARGS,
		"Set the profile banner gradient preset: ui.set_banner_preset(0..6)." },
	{ nullptr, nullptr, 0, nullptr },
};

PyObject *TdLog(PyObject *, PyObject *args) {
	const char *text = nullptr;
	if (!PyArg_ParseTuple(args, "s", &text)) {
		return nullptr;
	}
	WriteLog(QString::fromUtf8(text));
	Py_RETURN_NONE;
}

PyObject *TdNotify(PyObject *, PyObject *args) {
	const char *text = nullptr;
	if (!PyArg_ParseTuple(args, "s", &text)) {
		return nullptr;
	}
	if (!_started) {
		Py_RETURN_NONE;
	}
	Ui::Toast::Show(QString::fromUtf8(text));
	Py_RETURN_NONE;
}

Main::Session *ActiveSession() {
	auto &domain = Core::App().domain();
	if (!domain.started() || !domain.active().sessionExists()) {
		return nullptr;
	}
	return &domain.active().session();
}

bool SendMessageSync(quint64 peerId, const QString &text) {
	const auto session = ActiveSession();
	if (!_started || !session || text.isEmpty()) {
		return false;
	}
	const auto id = PeerId(peerId);
	if (!session->data().peerLoaded(id)) {
		return false;
	}
	const auto history = session->data().history(id);
	auto message = Api::MessageToSend(Api::SendAction(history));
	message.textWithTags = {
		text,
		TextWithTags::Tags(),
	};
	session->api().sendMessage(std::move(message));
	return true;
}

PyObject *TdSendMessage(PyObject *, PyObject *args) {
	unsigned long long peerId = 0;
	const char *text = nullptr;
	if (!PyArg_ParseTuple(args, "Ks", &peerId, &text)) {
		return nullptr;
	}
	const auto value = QString::fromUtf8(text ? text : "");
	const auto app = QCoreApplication::instance();
	if (app && (QThread::currentThread() != app->thread())) {
		QMetaObject::invokeMethod(app, [=] {
			SendMessageSync(peerId, value);
		}, Qt::QueuedConnection);
		Py_RETURN_TRUE;
	}
	if (SendMessageSync(peerId, value)) {
		Py_RETURN_TRUE;
	}
	Py_RETURN_FALSE;
}

PyObject *TdMe(PyObject *, PyObject *) {
	const auto session = ActiveSession();
	if (!_started || !session) {
		Py_RETURN_NONE;
	}
	const auto user = session->user();
	const auto dict = PyDict_New();
	if (!dict) {
		return nullptr;
	}
	const auto id = PyLong_FromUnsignedLongLong(user->id.value);
	if (id) {
		PyDict_SetItemString(dict, "id", id);
		Py_DECREF(id);
	}
	const auto name = user->name().toUtf8();
	const auto nameObject = PyUnicode_FromStringAndSize(
		name.constData(),
		name.size());
	if (nameObject) {
		PyDict_SetItemString(dict, "name", nameObject);
		Py_DECREF(nameObject);
	}
	return dict;
}

PyObject *TdShowHtml(PyObject *, PyObject *args) {
	const char *title = nullptr;
	const char *html = nullptr;
	if (!PyArg_ParseTuple(args, "ss", &title, &html)) {
		return nullptr;
	}
	ShowHtmlDialog(QString::fromUtf8(title), QString::fromUtf8(html));
	Py_RETURN_NONE;
}

PyMethodDef TdesktopMethods[] = {
	{ "language", TdLanguage, METH_NOARGS, "Return the client language code." },
	{ "log", TdLog, METH_VARARGS, "Write a line to plugins.log." },
	{ "notify", TdNotify, METH_VARARGS, "Show an in-app toast notification." },
	{ "show_html", TdShowHtml, METH_VARARGS,
		"Show an HTML/CSS window: show_html(title, html)." },
	{ "send_message", TdSendMessage, METH_VARARGS,
		"Send a text message to a peer id. Returns True on success." },
	{ "me", TdMe, METH_NOARGS, "Return the current user as a dict." },
	{ nullptr, nullptr, 0, nullptr },
};

PyModuleDef TdesktopModule = {
	PyModuleDef_HEAD_INIT,
	"tdesktop",
	"Telegram Desktop plugin API.",
	-1,
	TdesktopMethods,
};

bool SetupModule() {
	_tdesktopModule = PyModule_Create(&TdesktopModule);
	if (!_tdesktopModule) {
		_initError = FetchPythonError();
		return false;
	}
	const auto modules = PyImport_GetModuleDict();
	if (!modules
		|| PyDict_SetItemString(modules, "tdesktop", _tdesktopModule) != 0) {
		_initError = FetchPythonError();
		return false;
	}
	PyModule_AddStringConstant(_tdesktopModule, "__version__", kVersion);
	const auto folder = Folder().toUtf8();
	const auto dataFolder = cWorkingDir().toUtf8();
	PyModule_AddStringConstant(
		_tdesktopModule,
		"plugin_dir",
		folder.constData());
	PyModule_AddStringConstant(
		_tdesktopModule,
		"data_dir",
		dataFolder.constData());
	if (const auto ui = PyModule_New("tdesktop.ui")) {
		PyModule_AddFunctions(ui, TdesktopUiMethods);
		if (PyModule_AddObject(_tdesktopModule, "ui", ui) != 0) {
			Py_DECREF(ui);
		}
	}
	return true;
}

bool SetupPath() {
	const auto path = PySys_GetObject("path");
	if (!path) {
		_initError = FetchPythonError();
		return false;
	}
	const auto insert = [&](const QString &folder) {
		const auto utf8 = folder.toUtf8();
		const auto object = PyUnicode_FromString(utf8.constData());
		if (!object) {
			return false;
		}
		const auto result = PyList_Insert(path, 0, object);
		Py_DECREF(object);
		return (result == 0);
	};
	if (!insert(Folder()) || !insert(Folder() + "/.sdk")) {
		_initError = FetchPythonError();
		return false;
	}
	return true;
}
#endif // TDESKTOP_PYTHON_PLUGINS

} // namespace

bool InterceptOutgoing(const QString &text, quint64 peerId) {
	return InterceptOutgoingImpl(text, peerId);
}

std::vector<std::pair<QString, QString>> SettingsItems() {
	return SettingsItemsImpl();
}

void InvokeSettingsItem(const QString &file) {
	InvokeSettingsItemImpl(file);
}

std::vector<ChatButton> ChatButtons() {
	auto result = std::vector<ChatButton>();
#ifdef TDESKTOP_PYTHON_PLUGINS
	for (const auto &plugin : _plugins) {
		if (plugin.loaded) {
			result.insert(
				result.end(), plugin.chatButtons.begin(), plugin.chatButtons.end());
		}
	}
#endif // TDESKTOP_PYTHON_PLUGINS
	return result;
}

rpl::producer<> ChatButtonsChanged() {
	return _chatButtonsChanged.events();
}

QString ChatText(const ChatLabel &label) {
	const auto &pack = Lang::GetInstance();
	const auto localized = [&](QString code) {
		code = NormalizeLanguage(std::move(code));
		while (!code.isEmpty()) {
			if (const auto value = label.value(code); !value.isEmpty()) {
				return value;
			}
			const auto separator = code.lastIndexOf(u'-');
			if (separator < 0) {
				break;
			}
			code.truncate(separator);
		}
		return QString();
	};
	if (const auto current = localized(pack.id()); !current.isEmpty()) {
		return current;
	}
	if (const auto base = localized(pack.baseId()); !base.isEmpty()) {
		return base;
	}
	if (const auto english = label.value(u"en"_q); !english.isEmpty()) {
		return english;
	}
	for (const auto &text : label) {
		if (!text.isEmpty()) {
			return text;
		}
	}
	return {};
}

ChatResult InvokeChatAction(
	const QString &owner,
	const QString &action,
	const QString &value,
	ChatContext context) {
#ifdef TDESKTOP_PYTHON_PLUGINS
	const auto plugin = std::find_if(
		_plugins.begin(),
		_plugins.end(),
		[&](const Plugin &entry) {
			return entry.loaded && entry.module && entry.moduleName == owner;
		});
	if (plugin != _plugins.end()) {
		const auto actionUtf8 = action.toUtf8();
		const auto valueUtf8 = value.toUtf8();
		const auto instance = !PyObject_HasAttrString(
			plugin->module,
			"on_chat_action")
			? PyObject_GetAttrString(plugin->module, "_tdesktop_instance")
			: nullptr;
		PyErr_Clear();
		const auto result = PyObject_CallMethod(
			instance ? instance : plugin->module,
			"on_chat_action",
			"s#s#{s:K,s:L}",
			actionUtf8.constData(),
			Py_ssize_t(actionUtf8.size()),
			valueUtf8.constData(),
			Py_ssize_t(valueUtf8.size()),
			"peer_id",
			static_cast<unsigned long long>(context.peerId),
			"topic_id",
			static_cast<long long>(context.topicId));
		Py_XDECREF(instance);
		auto parsed = ChatResult();
		const auto success = result && ReadChatResult(result, parsed);
		Py_XDECREF(result);
		if (success) {
			return parsed;
		}
		plugin->error = FetchPythonError();
		WriteLog(u"Plugin '"_q + plugin->file
			+ u"' on_chat_action error: "_q + plugin->error);
		Ui::Toast::Show(plugin->error);
	}
#endif // TDESKTOP_PYTHON_PLUGINS
	return {};
}

bool GlobalEnabled() {
	return GlobalEnabledImpl();
}

void SetGlobalEnabled(bool enabled) {
	SetGlobalEnabledImpl(enabled);
}

bool Flag(const QString &key, bool defaultValue) {
	return FlagImpl(key, defaultValue);
}

void SetFlag(const QString &key, bool value) {
	SetFlagImpl(key, value);
}

int IntFlag(const QString &key, int defaultValue) {
	return IntFlagImpl(key, defaultValue);
}

void SetIntFlag(const QString &key, int value) {
	SetIntFlagImpl(key, value);
}

namespace {
#ifdef Q_OS_WIN
constexpr auto kExcludeFromCapture = DWORD(0x00000011);
#endif // Q_OS_WIN

void ApplyScreenshotProtection(bool enabled) {
#ifdef Q_OS_WIN
	const auto flag = enabled ? kExcludeFromCapture : DWORD(0);
	for (const auto window : QGuiApplication::topLevelWindows()) {
		if (window->isVisible()) {
			SetWindowDisplayAffinity(HWND(window->winId()), flag);
		}
	}
#endif // Q_OS_WIN
}

} // namespace

bool ScreenshotProtectionEnabled() {
	return Flag(u"screenshot_protection"_q, false);
}

void SetScreenshotProtection(bool enabled) {
	SetFlag(u"screenshot_protection"_q, enabled);
	ApplyScreenshotProtection(enabled);
}

bool CompiledIn() {
#ifdef TDESKTOP_PYTHON_PLUGINS
	return true;
#else // TDESKTOP_PYTHON_PLUGINS
	return false;
#endif // TDESKTOP_PYTHON_PLUGINS
}

QString UnavailableReason() {
#ifndef TDESKTOP_PYTHON_PLUGINS
	return u"This build has no Python support. Install Python 3 development "
		"files and rebuild Telegram Desktop to enable plugins."_q;
#else // TDESKTOP_PYTHON_PLUGINS
	return _initError;
#endif // TDESKTOP_PYTHON_PLUGINS
}

QString Folder() {
	return cWorkingDir() + "plugins";
}

std::vector<PluginInfo> List() {
	auto result = std::vector<PluginInfo>();
	result.reserve(_plugins.size());
	for (const auto &plugin : _plugins) {
		result.push_back({
			.file = plugin.file,
			.id = plugin.id,
			.title = plugin.title,
			.version = plugin.version,
			.author = plugin.author,
			.description = plugin.description,
			.sdk = plugin.sdk,
			.requirements = plugin.requirements,
			.enabled = plugin.enabled,
			.loaded = plugin.loaded,
			.error = plugin.error,
		});
	}
	return result;
}

void Start() {
	if (ScreenshotProtectionEnabled()) {
		QTimer::singleShot(3000, [] {
			ApplyScreenshotProtection(true);
		});
	}
#ifdef TDESKTOP_PYTHON_PLUGINS
	if (_started) {
		return;
	}
	QDir().mkpath(Folder());
	_initError.clear();
	WriteSdkFiles();
	if (!GlobalEnabledImpl()) {
		Refresh();
		return;
	}
	WriteLog(u"Starting the Python plugin system."_q);

	auto config = PyConfig();
	PyConfig_InitPythonConfig(&config);
	config.install_signal_handlers = 0;
	config.parse_argv = 0;
	auto failed = false;
	if (const auto home = qEnvironmentVariable("TDESKTOP_PYTHON_HOME");
		!home.isEmpty()) {
		const auto utf8 = home.toUtf8();
		const auto status = PyConfig_SetBytesString(
			&config,
			&config.home,
			utf8.constData());
		if (PyStatus_Exception(status)) {
			_initError = status.err_msg
				? QString::fromUtf8(status.err_msg)
				: u"Could not set TDESKTOP_PYTHON_HOME."_q;
			failed = true;
		}
	}
	if (!failed) {
		const auto status = Py_InitializeFromConfig(&config);
		if (PyStatus_Exception(status)) {
			_initError = status.err_msg
				? QString::fromUtf8(status.err_msg)
				: u"Could not initialize Python."_q;
			failed = true;
		}
	}
	PyConfig_Clear(&config);
	if (failed) {
		WriteLog(u"Python initialization failed: "_q + _initError);
		Refresh();
		return;
	}
	_started = true;
	if (!SetupModule() || !SetupPath()) {
		WriteLog(u"Python API setup failed: "_q + _initError);
		_started = false;
		if (_tdesktopModule) {
			if (const auto modules = PyImport_GetModuleDict()) {
				PyDict_DelItemString(modules, "tdesktop");
				PyErr_Clear();
			}
			Py_DECREF(_tdesktopModule);
			_tdesktopModule = nullptr;
		}
		Py_FinalizeEx();
		Refresh();
		return;
	}
	Refresh();
	_chatButtonsChanged.fire({});
	WriteLog(u"Python plugin system started."_q);
#endif // TDESKTOP_PYTHON_PLUGINS
}

void Stop() {
#ifdef TDESKTOP_PYTHON_PLUGINS
	if (!_started) {
		return;
	}
	_started = false;
	WriteLog(u"Stopping the Python plugin system."_q);
	for (auto &plugin : _plugins) {
		UnloadPlugin(plugin);
	}
	_plugins.clear();
	_chatButtonsChanged.fire({});
	if (_tdesktopModule) {
		if (const auto modules = PyImport_GetModuleDict()) {
			PyDict_DelItemString(modules, "tdesktop");
			PyErr_Clear();
		}
		Py_DECREF(_tdesktopModule);
		_tdesktopModule = nullptr;
	}
	Py_FinalizeEx();
#endif // TDESKTOP_PYTHON_PLUGINS
	Refresh();
}

void Reload() {
#ifdef TDESKTOP_PYTHON_PLUGINS
	for (auto &plugin : _plugins) {
		UnloadPlugin(plugin);
	}
#endif // TDESKTOP_PYTHON_PLUGINS
	Refresh();
	_chatButtonsChanged.fire({});
}

void SetEnabled(const QString &file, bool enabled) {
	auto states = ReadStates();
	states[file] = enabled;
	WriteStates(states);
	const auto i = std::find_if(
		_plugins.begin(),
		_plugins.end(),
		[&](const Plugin &plugin) {
			return (plugin.file == file);
		});
	if (i == _plugins.end()) {
		return;
	}
	if (i->enabled == enabled) {
		return;
	}
	i->enabled = enabled;
#ifdef TDESKTOP_PYTHON_PLUGINS
	if (enabled) {
		if (_started) {
			LoadPlugin(*i);
			if (!i->loaded && !i->error.isEmpty()) {
				Ui::Toast::Show(i->error);
			}
		}
	} else {
		UnloadPlugin(*i);
		i->error.clear();
	}
	_chatButtonsChanged.fire({});
#endif // TDESKTOP_PYTHON_PLUGINS
}

bool Remove(const QString &file) {
	const auto i = std::find_if(
		_plugins.begin(),
		_plugins.end(),
		[&](const Plugin &plugin) { return (plugin.file == file); });
	if (i == _plugins.end()) {
		return false;
	}
	SetEnabled(file, false);
	const auto path = Folder() + "/" + i->file;
	if (!QFile::moveToTrash(path) && !QFile::remove(path)) {
		return false;
	}
	auto states = ReadStates();
	states.remove(file);
	WriteStates(states);
#ifdef TDESKTOP_PYTHON_PLUGINS
	_uiItems.erase(
		std::remove_if(
			_uiItems.begin(),
			_uiItems.end(),
			[&](const UiItem &item) { return (item.file == file); }),
		_uiItems.end());
#endif // TDESKTOP_PYTHON_PLUGINS
	_plugins.erase(i);
	return true;
}

#ifdef TDESKTOP_PYTHON_PLUGINS
void NotifyMessage(HistoryItem *item) {
	if (!_started || _plugins.empty()) {
		return;
	}
	auto event = MessageEvent();
	event.peerId = item->fullId().peer.value;
	event.msgId = item->fullId().msg.bare;
	if (const auto from = item->from()) {
		event.fromId = from->id.value;
	}
	event.date = item->date();
	event.out = item->out();
	event.text = item->originalText().text;
	event.chat = item->history()->peer->name();
	QTimer::singleShot(0, [event = std::move(event)]() mutable {
		DispatchMessage(event);
	});
}
#else // TDESKTOP_PYTHON_PLUGINS
void NotifyMessage(HistoryItem *) {
}
#endif // TDESKTOP_PYTHON_PLUGINS

} // namespace Plugins
