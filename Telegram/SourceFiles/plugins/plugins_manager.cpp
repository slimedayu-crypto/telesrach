/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "plugins/plugins_manager.h"

#ifdef TDESKTOP_PYTHON_PLUGINS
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
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "settings.h"
#include "ui/text/text_entity.h"
#include "ui/toast/toast.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMap>
#include <QtCore/QRegularExpression>
#include <QtCore/QTimer>

#include <algorithm>
#include <utility>

namespace Plugins {
namespace {

#ifdef TDESKTOP_PYTHON_PLUGINS
constexpr auto kVersion = "1.0";
#endif // TDESKTOP_PYTHON_PLUGINS

struct Plugin {
	QString file;
	QString title;
	bool enabled = false;
	bool loaded = false;
	QString error;
#ifdef TDESKTOP_PYTHON_PLUGINS
	QString moduleName;
	PyObject *module = nullptr;
#endif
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

#ifdef TDESKTOP_PYTHON_PLUGINS
PyObject *_tdesktopModule = nullptr;
int _moduleCounter = 0;

bool LoadPlugin(Plugin &plugin);
#endif // TDESKTOP_PYTHON_PLUGINS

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

void Refresh() {
	_plugins.clear();
	const auto folder = QDir(Folder());
	const auto files = folder.entryList(
		{ "*.py" },
		QDir::Files,
		QDir::Name);
	const auto states = ReadStates();
	_plugins.reserve(files.size());
	for (const auto &file : files) {
		auto plugin = Plugin();
		plugin.file = file;
		plugin.title = QFileInfo(file).completeBaseName();
		plugin.enabled = states.value(file, false);
		_plugins.push_back(std::move(plugin));
	}
#ifdef TDESKTOP_PYTHON_PLUGINS
	if (_started) {
		for (auto &plugin : _plugins) {
			if (plugin.enabled) {
				LoadPlugin(plugin);
			}
		}
	}
#endif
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
	if (!plugin.module) {
		return;
	}
	if (PyObject_HasAttrString(plugin.module, "on_unload")) {
		const auto result = PyObject_CallMethod(
			plugin.module,
			"on_unload",
			nullptr);
		if (!result) {
			WriteLog(u"Plugin '"_q + plugin.file + u"' on_unload error: "_q
				+ FetchPythonError());
		} else {
			Py_DECREF(result);
		}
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

bool LoadPlugin(Plugin &plugin) {
	if (plugin.loaded || plugin.module) {
		return plugin.loaded;
	}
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

	if (PyObject_HasAttrString(module, "on_load")) {
		const auto loaded = PyObject_CallMethod(
			module,
			"on_load",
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
	}

	plugin.module = module;
	plugin.loaded = true;
	plugin.error.clear();
	WriteLog(u"Plugin '"_q + plugin.file + u"' loaded."_q);
	return true;
}

void DispatchMessage(const MessageEvent &event) {
	if (!_started) {
		return;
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
		if (!plugin.loaded || !plugin.module) {
			continue;
		}
		if (!PyObject_HasAttrString(plugin.module, "on_message")) {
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

PyObject *TdSendMessage(PyObject *, PyObject *args) {
	unsigned long long peerId = 0;
	const char *text = nullptr;
	if (!PyArg_ParseTuple(args, "Ks", &peerId, &text)) {
		return nullptr;
	}
	const auto session = ActiveSession();
	if (!_started || !session || !text || !*text) {
		Py_RETURN_FALSE;
	}
	const auto id = PeerId(peerId);
	if (!session->data().peerLoaded(id)) {
		Py_RETURN_FALSE;
	}
	const auto history = session->data().history(id);
	auto message = Api::MessageToSend(Api::SendAction(history));
	message.textWithTags = {
		QString::fromUtf8(text),
		TextWithTags::Tags(),
	};
	session->api().sendMessage(std::move(message));
	Py_RETURN_TRUE;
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

PyMethodDef TdesktopMethods[] = {
	{ "log", TdLog, METH_VARARGS, "Write a line to plugins.log." },
	{ "notify", TdNotify, METH_VARARGS, "Show an in-app toast notification." },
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
	return true;
}

bool SetupPath() {
	const auto path = PySys_GetObject("path");
	if (!path) {
		_initError = FetchPythonError();
		return false;
	}
	const auto folder = Folder().toUtf8();
	const auto object = PyUnicode_FromString(folder.constData());
	if (!object) {
		_initError = FetchPythonError();
		return false;
	}
	const auto result = PyList_Insert(path, 0, object);
	Py_DECREF(object);
	if (result != 0) {
		_initError = FetchPythonError();
		return false;
	}
	return true;
}
#endif // TDESKTOP_PYTHON_PLUGINS

} // namespace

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
			.title = plugin.title,
			.enabled = plugin.enabled,
			.loaded = plugin.loaded,
			.error = plugin.error,
		});
	}
	return result;
}

void Start() {
#ifdef TDESKTOP_PYTHON_PLUGINS
	if (_started) {
		return;
	}
	QDir().mkpath(Folder());
	_initError.clear();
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
}

void Reload() {
#ifdef TDESKTOP_PYTHON_PLUGINS
	for (auto &plugin : _plugins) {
		UnloadPlugin(plugin);
	}
#endif // TDESKTOP_PYTHON_PLUGINS
	Refresh();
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
#endif // TDESKTOP_PYTHON_PLUGINS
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
