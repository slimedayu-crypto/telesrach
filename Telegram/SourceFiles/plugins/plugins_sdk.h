/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

// Python sources written into "<plugins>/.sdk" on startup, so plugins
// written for Android clients (AyuGram / exteraGram style) can at least
// be imported and loaded on desktop.
//
// Format: sections separated by lines "//===FILE: <relative path>===".

namespace Plugins {
namespace Sdk {

inline constexpr auto kFiles = R"PYSDK(
//===FILE: _stub_finder.py===
import importlib.abc
import importlib.machinery
import sys
import types


class _Stub:
    def __init__(self, name):
        self._name = name

    def __call__(self, *args, **kwargs):
        import tdesktop
        tdesktop.log("Android API %s is not available on desktop" % self._name)
        return None

    def __getattr__(self, item):
        return _Stub(self._name + "." + item)


class _StubModule(types.ModuleType):
    def __getattr__(self, name):
        return _Stub(name)


class _Finder(importlib.abc.MetaPathFinder, importlib.abc.Loader):
    def __init__(self, prefixes):
        self.prefixes = tuple(prefixes)

    def find_spec(self, fullname, path=None, target=None):
        for prefix in self.prefixes:
            if fullname == prefix or fullname.startswith(prefix + "."):
                return importlib.machinery.ModuleSpec(
                    fullname, self, is_package=True)
        return None

    def create_module(self, spec):
        module = _StubModule(spec.name)
        module.__path__ = []
        module.__getattr__ = lambda name: _Stub(name)
        return module

    def exec_module(self, module):
        pass


_INSTALLED = []


def install(*prefixes):
    if _INSTALLED:
        return
    _INSTALLED.append(True)
    sys.meta_path.append(_Finder(prefixes))
//===FILE: base_plugin.py===
import json
import os

import tdesktop

_REGISTRY = []


class BasePlugin:
    def __init_subclass__(cls, **kwargs):
        super().__init_subclass__(**kwargs)
        _REGISTRY.append(cls)

    def __init__(self, *args, **kwargs):
        self._tdesktop_id = getattr(type(self), "_tdesktop_id", "")
        self._tdesktop_module = None

    def _settings_path(self):
        return os.path.join(tdesktop.plugin_dir, "settings.json")

    def _load_settings(self):
        try:
            with open(self._settings_path(), "r", encoding="utf-8") as f:
                data = json.load(f)
            return data if isinstance(data, dict) else {}
        except Exception:
            return {}

    def get_setting(self, key, default=None):
        return self._load_settings().get(key, default)

    def set_setting(self, key, value):
        data = self._load_settings()
        data[str(key)] = value
        try:
            with open(self._settings_path(), "w", encoding="utf-8") as f:
                json.dump(data, f, ensure_ascii=False, indent=2)
        except Exception as e:
            tdesktop.log("set_setting error: %s" % e)

    def log(self, text):
        name = self._tdesktop_id or type(self).__name__
        tdesktop.log("[%s] %s" % (name, text))

    def create_settings(self):
        return []

    def on_plugin_load(self):
        pass

    def on_plugin_unload(self):
        pass

    def __getattr__(self, item):
        def _stub(*args, **kwargs):
            tdesktop.log("BasePlugin.%s is not supported on desktop" % item)
            return None
        return _stub


class _AnyValue:
    def __getattr__(self, item):
        return _AnyValue()

    def __call__(self, *args, **kwargs):
        return _AnyValue()

    def __iter__(self):
        return iter(())

    def __bool__(self):
        return False

    def __int__(self):
        return 0

    def __str__(self):
        return ""

    def __eq__(self, other):
        return isinstance(other, _AnyValue)

    def __hash__(self):
        return 0


class _AnyMeta(type):
    def __getattr__(cls, item):
        return _AnyValue()

    def __call__(cls, *args, **kwargs):
        return cls.__new__(cls)


class _AnyBase(metaclass=_AnyMeta):
    def __init__(self, *args, **kwargs):
        pass

    def __getattr__(self, item):
        return _AnyValue()


def __getattr__(name):
    return _AnyMeta(name, (_AnyBase,), {})
//===FILE: tdesktop_compat.py===
import tdesktop


def _call(instance, name, *args):
    fn = getattr(instance, name, None)
    if not fn:
        return None
    try:
        return fn(*args)
    except Exception:
        import traceback
        tdesktop.log("%s error: %s" % (name, traceback.format_exc()))
        return None


def activate(module, plugin_id=""):
    from base_plugin import _REGISTRY
    for cls in _REGISTRY:
        if cls.__module__ != module.__name__:
            continue
        cls._tdesktop_id = plugin_id
        try:
            instance = cls()
        except Exception:
            import traceback
            tdesktop.log("cannot create %s: %s" % (
                cls.__name__, traceback.format_exc()))
            continue
        instance._tdesktop_module = module
        module._tdesktop_instance = instance
        _call(instance, "on_plugin_load")
        tdesktop.log("activated %s" % cls.__name__)
        return True
    return False


def deactivate(module):
    instance = getattr(module, "_tdesktop_instance", None)
    if instance is not None:
        _call(instance, "on_plugin_unload")
//===FILE: client_utils.py===
import tdesktop

GLOBAL_QUEUE = []


def run_on_queue(fn, *args, **kwargs):
    try:
        return fn(*args, **kwargs)
    except Exception:
        import traceback
        tdesktop.log("queue error: %s" % traceback.format_exc())
        return None


def send_text(peer, text):
    return tdesktop.send_message(peer, text)


def __getattr__(name):
    def _stub(*args, **kwargs):
        tdesktop.log("client_utils.%s is not supported on desktop" % name)
        return None
    return _stub
//===FILE: android_utils.py===
import tdesktop


def run_on_ui_thread(fn, *args, **kwargs):
    try:
        return fn(*args, **kwargs)
    except Exception:
        import traceback
        tdesktop.log("ui thread error: %s" % traceback.format_exc())
        return None


def get_application_context():
    return None


def __getattr__(name):
    def _stub(*args, **kwargs):
        return None
    return _stub
//===FILE: ui/__init__.py===
import _stub_finder

_stub_finder.install("ui", "android", "org", "java", "com", "dalvik")
//===FILE: ui/settings.py===
class Base:
    def __init__(self, **kwargs):
        self.__dict__.update(kwargs)

    def __repr__(self):
        return "%s(%r)" % (type(self).__name__, self.__dict__)


class Header(Base):
    pass


class Divider(Base):
    pass


class Text(Base):
    pass


class Switch(Base):
    pass


class Input(Base):
    pass


class Selector(Base):
    pass


class Button(Base):
    pass


class Custom(Base):
    pass


class Cell(Base):
    pass


def __getattr__(name):
    cls = type(name, (Base,), {})
    globals()[name] = cls
    return cls
//===FILE: hook_utils.py===
import tdesktop


def __getattr__(name):
    def _stub(*args, **kwargs):
        tdesktop.log("hook_utils.%s is not supported on desktop" % name)
        return None
    return _stub
//===FILE: fcntl.py===
LOCK_EX = 2
LOCK_SH = 1
LOCK_UN = 8
LOCK_NB = 4


def flock(*args, **kwargs):
    return 0


def __getattr__(name):
    return lambda *args, **kwargs: 0
//===FILE: markdown_utils.py===
import tdesktop


def to_html(text):
    return str(text or "")


def __getattr__(name):
    def _stub(*args, **kwargs):
        tdesktop.log("markdown_utils.%s is not supported on desktop" % name)
        return None
    return _stub
//===FILE: file_utils.py===
import tdesktop


def __getattr__(name):
    def _stub(*args, **kwargs):
        tdesktop.log("file_utils.%s is not supported on desktop" % name)
        return None
    return _stub
//===FILE: android/__init__.py===
import _stub_finder

_stub_finder.install("ui", "android", "org", "java", "com", "dalvik")
//===FILE: java/__init__.py===
def dynamic_proxy(base=None):
    return base if isinstance(base, type) else object


class _Unsupported:
    def __init__(self, name):
        self._name = name

    def __call__(self, *args, **kwargs):
        import tdesktop
        tdesktop.log("java.%s is not available on desktop" % self._name)
        return None

    def __getattr__(self, item):
        return _Unsupported(self._name + "." + item)


def __getattr__(name):
    return _Unsupported(name)
//===FILE: java/util/__init__.py===
class Locale:
    @staticmethod
    def getISOLanguages():
        return ["en", "ru", "uk", "de", "fr", "es", "it",
                "pt", "pl", "tr", "ar", "fa", "hi", "zh",
                "ja", "ko"]

    @staticmethod
    def getDefault():
        return Locale()

    def getLanguage(self):
        return "en"

    def getCountry(self):
        return "US"

    def toString(self):
        return "en_US"


//===FILE: java/chaquopy.py===
def dynamic_proxy(base=None):
    return base if isinstance(base, type) else object


class DynamicProxy(object):
    def __init__(self, *args, **kwargs):
        pass

    def __getattr__(self, item):
        return None
//===FILE: java/lang.py===
class _Bool(int):
    def __new__(cls, value):
        return int.__new__(cls, 1 if value else 0)


TRUE = _Bool(True)
FALSE = _Bool(False)


def Boolean(value=False):
    return _Bool(value)


def String(value=""):
    return str(value)


def Integer(value=0):
    return int(value)


def __getattr__(name):
    def _stub(*args, **kwargs):
        return None
    return _stub
//===FILE: org/__init__.py===
import _stub_finder

_stub_finder.install("ui", "android", "org", "java", "com", "dalvik")
//===FILE: org/telegram/__init__.py===
import _stub_finder  # noqa: F401
)PYSDK";

} // namespace Sdk
} // namespace Plugins
