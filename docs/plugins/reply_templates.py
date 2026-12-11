import json
from pathlib import Path

import tdesktop

__id__ = "reply_templates"
__name__ = "Reply templates"
__description__ = "Search and insert reusable replies into the current draft."
__version__ = "1.0"

TITLE = {"en": "Reply templates", "ru": "Шаблоны ответов", "uz": "Javob andozalari"}
BUTTON = {"en": "Replies", "ru": "Ответы", "uz": "Javoblar"}
SEARCH = {"en": "Find a reply", "ru": "Найти ответ", "uz": "Javobni topish"}
EDIT = {"en": "Manage templates", "ru": "Настроить шаблоны", "uz": "Andozalarni boshqarish"}
BACK = {"en": "Back to templates", "ru": "К списку шаблонов", "uz": "Andozalarga qaytish"}
ADD = {
    "en": "Type a new reply and press Enter",
    "ru": "Введите новый ответ и нажмите Enter",
    "uz": "Yangi javobni yozing va Enter tugmasini bosing",
}
READ_ERROR = {
    "en": "Could not read reply_templates.json.",
    "ru": "Не удалось прочитать reply_templates.json.",
    "uz": "reply_templates.json faylini o‘qib bo‘lmadi.",
}
DELETE = {
    "en": "Delete {text}",
    "ru": "Удалить «{text}»",
    "uz": "«{text}»ni o‘chirish",
}
DEFAULTS = [
    {
        "en": "Thanks! I’ll get back to you shortly.",
        "ru": "Спасибо! Скоро отвечу.",
        "uz": "Rahmat! Tez orada javob yozaman.",
    },
    {
        "en": "Could you send a few more details?",
        "ru": "Можете прислать чуть больше подробностей?",
        "uz": "Batafsilroq ma’lumot yubora olasizmi?",
    },
    {
        "en": "Got it, thank you!",
        "ru": "Понял, спасибо!",
        "uz": "Tushunarli, rahmat!",
    },
]
STORE = Path(__file__).with_suffix(".json")


def on_load():
    tdesktop.ui.add_chat_button("open", BUTTON)


def read_custom():
    try:
        data = json.loads(STORE.read_text(encoding="utf-8"))
    except FileNotFoundError:
        return []
    except (ValueError, OSError) as error:
        tdesktop.log(f"Could not read reply templates: {error}")
        return None
    if not isinstance(data, list) or not all(isinstance(row, str) for row in data):
        tdesktop.log("Reply templates must be stored as a list of strings.")
        return None
    return data


def save_custom(values):
    pending = STORE.with_suffix(".json.tmp")
    pending.write_text(json.dumps(values, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    pending.replace(STORE)


def localize(labels):
    language = tdesktop.language()
    while language:
        if language in labels:
            return labels[language]
        language = language.rpartition("-")[0]
    return labels["en"]


def button(label, action, value=""):
    return {"type": "button", "label": label, "action": action, "value": value}


def template_panel(custom):
    controls = [button(EDIT, "manage")]
    controls.extend(
        button(labels, "insert", localize(labels))
        for labels in DEFAULTS
    )
    controls.extend(button(text, "insert", text) for text in custom)
    return {"panel": {"title": TITLE, "search": SEARCH, "controls": controls}}


def management_panel(custom):
    controls = [
        button(BACK, "open"),
        {"type": "input", "label": ADD, "action": "add"},
    ]
    controls.extend(
        button({code: label.format(text=text) for code, label in DELETE.items()}, "delete", text)
        for text in custom
    )
    return {"panel": {"title": EDIT, "controls": controls}}


def on_chat_action(action, value, _context):
    if action == "insert":
        return {"draft": value}
    custom = read_custom()
    if action == "open":
        return template_panel(custom or [])
    if custom is None:
        tdesktop.notify(localize(READ_ERROR))
        return None
    if action == "add" and value.strip() and value.strip() not in custom:
        custom.append(value.strip())
        save_custom(custom)
    if action == "delete" and value in custom:
        custom.remove(value)
        save_custom(custom)
    if action in {"manage", "add", "delete"}:
        return management_panel(custom)
    return None
