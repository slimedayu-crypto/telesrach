/*
Native (C++) plugin ABI for Telesrach / Telegram Desktop.

A native plugin is a Windows DLL placed into the plugins folder.
It may export these symbols (all optional except tdplugin_init):

  uint32_t tdplugin_api_version();      // must return TD_PLUGIN_API_VERSION
  uint32_t tdplugin_init(const TdPluginHost *host); // 0 = ok
  void     tdplugin_shutdown();
  void     tdplugin_on_message(const TdPluginMessage *msg);

  const char *tdplugin_name();
  const char *tdplugin_version();
  const char *tdplugin_author();
  const char *tdplugin_description();

All strings are UTF-8 and owned by the plugin.
*/

#pragma once

#include <cstdint>

#define TD_PLUGIN_API_VERSION 1

struct TdPluginMessage {
	const char *text;
	const char *chat;
	uint64_t peerId;
	uint64_t msgId;
	uint64_t fromId;
	int64_t date;
	bool out;
};

struct TdPluginHost {
	int version;
	void (*log)(const char *utf8);
	void (*notify)(const char *utf8);
	int (*sendMessage)(uint64_t peerId, const char *utf8);
	uint64_t (*meId)();
};
