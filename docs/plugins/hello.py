# Example Telegram Desktop plugin.
# Copy this file into the "plugins" folder in the Telegram Desktop
# working directory, then enable it in Settings > Plugins.

import tdesktop

PLUGIN_NAME = "Hello plugin"


def on_load():
    tdesktop.log("Hello plugin loaded")


def on_message(message):
    if message["out"]:
        return
    text = message.get("text", "")
    if "!ping" in text:
        if tdesktop.send_message(message["peer_id"], "pong"):
            tdesktop.log("Replied to !ping in " + message["chat"])


def on_unload():
    tdesktop.log("Hello plugin unloaded")
