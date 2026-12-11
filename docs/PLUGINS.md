# Python plugins

Telegram Desktop can load Python plugins from the `plugins` folder in its
working directory (next to `tdata`). This is an optional feature: it is only
compiled in when CMake finds the Python 3 development files.

## Building with plugin support

Install Python 3.8 or newer with development headers and run CMake as usual.
The build automatically links Python when `find_package(Python3 COMPONENTS
Development)` succeeds and defines `TDESKTOP_PYTHON_PLUGINS`.

On Windows:

- Build against the same architecture as Telegram Desktop (64-bit).
- Copy `python3XX.dll` next to `Telegram.exe` (the CMake build tries to do
  this automatically).
- If Python cannot find its standard library, set the `TDESKTOP_PYTHON_HOME`
  environment variable to the Python installation directory before starting
  Telegram Desktop.
- Release-like configurations use the normal Python library. A Debug build
  needs a Python installation that includes `python3XX_d.lib`; otherwise it
  is built without plugin support.

If Python is not found, the application still builds and Settings > Plugins
explains that the feature is unavailable.

## Installing a plugin

1. Open Settings > Plugins and press **Open plugins folder**.
2. Copy a `.py` file into that folder.
3. Reopen Settings > Plugins to see the new file, then enable it with its
   switch. Use **Reload plugins** to apply edits to already enabled plugins.

The folder contains:

- `plugins.json` - enabled state for every plugin;
- `plugins.log` - plugin messages and errors.

New plugins are disabled by default. Plugin code runs inside the Telegram
Desktop process with the same permissions as the application, so only install
code you trust.

The example in `docs/plugins/hello.py` replies `pong` to messages containing
`!ping`.

## Карточки плагинов

Настройки → Плагины показывают для каждого файла карточку. Название, версия,
автор и описание берутся из `__name__`, `__version__`, `__author__`,
`__description__`; метки библиотек — из `__requirements__ = ["pyfiglet"]`
(в одну строку или списком в квадратных скобках).

## Plugin API

A plugin is a normal Python module. The following callbacks are optional:

```python
PLUGIN_NAME = "My plugin"   # shown in Settings

def on_load():
    ...

def on_message(message):
    # message is a dict:
    # peer_id, msg_id, from_id, date, out, text, chat
    ...

def on_unload():
    ...
```

The preinstalled `tdesktop` module provides:

```python
tdesktop.log(text)                    # append to plugins.log
tdesktop.notify(text)                 # show an in-app toast
tdesktop.send_message(peer_id, text)  # send a message, returns bool
tdesktop.me()                         # current user info or None
tdesktop.plugin_dir                   # plugins folder path
tdesktop.data_dir                     # Telegram working directory
tdesktop.__version__                  # plugin API version
```

`on_message` is called for new messages after they are added to the local
history. It is dispatched on the main thread, outside the message-adding call,
so plugins may safely call `send_message` and `notify`.

Keep callbacks fast: they run on the UI thread. Do not block, and do not use
Python threads to call the `tdesktop` API.

Errors from a plugin are written to `plugins.log` and shown in Settings when
the section is reopened.

## Совместимость с плагинами AyuGram (Android)

Файлы `*.plugin` от AyuGram загружаются: менеджер читает метаданные
(`__name__`, `__version__`, `__author__`, `__description__`, `__sdk_version__`)
и вызывает `on_plugin_load` / `on_plugin_unload` у класса-плагина.

Полностью работать на десктопе не могут (нужны внутренности Android-клиента):
AdBlock, exitfy, th3_proxy_tools, shareui_dkta, tg-streaks и DEX-ядро Custom Profile.

Перенесено на десктоп:
- Custom Profile — градиентная шапка профиля (Настройки → Плагины).
- Message Repeater — `repeater_pro.py`: `.spam N текст`, `.spamstop`.
- Auto Sender — `auto_sender.py`: `.auto N текст`, `.autostop`.
- exitfy — «Защита от скриншотов» в Настройках → Плагины.
## Plugin languages

- `.py`  - Python 3.10 (embedded CPython)
- `.js`  - JavaScript (Duktape, ES5.1)
- `.dll` - native C++ plugin via ABI in `plugins/plugins_native_api.h`
- HTML/CSS - for plugin windows: `show_html(title, html)` / JS `tdesktop.showHtml(title, html)`

JS API: `tdesktop.log`, `.notify`, `.sendMessage(peerId, text)`, `.me()`,
`.showHtml`, `.pluginDir`, `.dataDir`.
Callbacks: `onLoad()`, `onMessage(msg)`, `onUnload()`.
`msg` = `{ text, chat, peer_id, msg_id, from_id, date, out }`.

## Перехват отправки

Python: `def on_outgoing(text, peer_id): return True` — сообщение не уйдёт в чат
(удобно для команд вида `.spam`). JS: `function onOutgoing(text, peerId)`.

## API интерфейса

Python (`tdesktop.ui`):
- `add_settings_item(title)` — строка в Настройки → Плагины; клик вызывает
  `on_settings_item()`.
- `set_banner_preset(n)` — градиент шапки профиля (0 — выключено, 1..6).
- `show_html(title, html)` — окно с HTML/CSS.

JS: `tdesktop.ui.addSettingsItem(title)`, `tdesktop.ui.setBannerPreset(n)`,
`onSettingsItem()`.

## Безопасность

«Безопасный режим» не грузит плагины с сетью, процессами и ctypes.
DLL грузятся только при включённых «Неизвестных источниках».
`send_message` потокобезопасен, тяжёлые задачи можно делать в потоках.

## Кнопки и панели в чате

Начиная с API `tdesktop` 1.1, Python-плагин регистрирует кнопку в `on_load()` через
`tdesktop.ui.add_chat_button(id, label)`. Повторная регистрация того же
идентификатора в одном плагине обновляет кнопку. Кнопки появляются рядом с
полем ввода в обычных чатах и темах. Если места мало, остальные действия
доступны в меню с многоточием.

При нажатии клиент вызывает `on_chat_action(action, value, context)` в том же
плагине. У кнопки чата `action` равен её идентификатору, а `value` — пустая
строка. В `context` передаются `peer_id` чата и `topic_id` темы (0 для
обычного чата). Обработчик может вернуть `None` или словарь:

- `{"draft": text}` вставляет текст в текущий черновик в позиции курсора
  (или заменяет выделенный текст).
- `{"panel": {"title": label, "controls": [...]}}` открывает панель над
  полем ввода. Необязательная подпись `search` включает поиск по кнопкам и
  их значениям. Панель закрывается при смене чата или отключении плагина.

Панель принимает три вида элементов:

| `type` | Другие поля | Поведение |
| --- | --- | --- |
| `text` | `label` | Отображает текст. |
| `button` | `label`, `action`, необязательный `value` | Передаёт обработчику действие и значение. |
| `input` | `label`, `action`, необязательный начальный `value` | Передаёт введённый текст по Enter. |

Подпись задаётся строкой или словарём, например
`{"en": "Templates", "ru": "Шаблоны", "uz": "Andozalar"}`. Клиент ищет
точное совпадение с языком интерфейса, затем родительский код (`uz`
для `uz-latn`), базовый язык языкового пакета и английский. Если этих
переводов нет, используется первая непустая подпись. Через
`tdesktop.language()` обработчик может получить код языка, например чтобы
выбрать текст для черновика.

Пример [`reply_templates.py`](plugins/reply_templates.py) показывает поиск,
личные шаблоны и вставку в черновик. Скопируйте файл в папку плагинов и
включите его в настройках. Добавленные шаблоны сохраняются рядом с файлом
плагина в `reply_templates.json`.
