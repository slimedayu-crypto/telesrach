# Example Telegram Desktop plugin.
# Copy this file into the "plugins" folder in the Telegram Desktop
# working directory, then enable it in Settings > Plugins.

import os

import tdesktop

PLUGIN_NAME = "Hello plugin"


def on_load():
    tdesktop.log("Hello plugin loaded")
    marker = os.path.join(tdesktop.plugin_dir, ".hello_sent")
    if os.path.exists(marker):
        return
    me = tdesktop.me()
    if me and tdesktop.send_message(me["id"], "Hi! hello.py plugin works."):
        tdesktop.log("Sent hello message to Saved Messages")
        try:
            with open(marker, "w", encoding="utf-8") as f:
                f.write("1")
        except OSError as e:
            tdesktop.log("Marker error: %s" % e)


def on_message(message):
    text = message.get("text", "") or ""
    if "!ping" in text:
        if tdesktop.send_message(message["peer_id"], "pong"):
            tdesktop.log("Replied to !ping in " + message["chat"])


def on_unload():
    tdesktop.log("Hello plugin unloaded")
