// Native (C++) plugin example.
// Build as a DLL and put it into the plugins folder.
//
//   cl /LD /EHsc hello_native.cpp user32.lib
//
// The DLL exports the ABI declared in plugins_native_api.h.

#include "plugins/plugins_native_api.h"

#include <cstring>

static TdPluginHost Host;

extern "C" __declspec(dllexport) uint32_t tdplugin_api_version() {
	return TD_PLUGIN_API_VERSION;
}

extern "C" __declspec(dllexport) const char *tdplugin_name() {
	return "Hello C++";
}

extern "C" __declspec(dllexport) const char *tdplugin_version() {
	return "1.0";
}

extern "C" __declspec(dllexport) const char *tdplugin_description() {
	return "Replies pong from C++ to !ping";
}

extern "C" __declspec(dllexport) uint32_t tdplugin_init(const TdPluginHost *host) {
	if (!host) {
		return 1;
	}
	Host = *host;
	Host.log("hello_native loaded");
	return 0;
}

extern "C" __declspec(dllexport) void tdplugin_shutdown() {
	Host.log("hello_native unloaded");
}

extern "C" __declspec(dllexport) void tdplugin_on_message(const TdPluginMessage *msg) {
	if (!msg || !msg->text) {
		return;
	}
	if (std::strstr(msg->text, "!ping")) {
		Host.sendMessage(msg->peerId, "pong from C++");
	}
}
