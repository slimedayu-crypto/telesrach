// Telesrach JavaScript plugin example.
// Put this file into the plugins folder as "hello.js" and enable it.

var PLUGIN_NAME = "Hello JS";
var PLUGIN_VERSION = "1.0";
var PLUGIN_AUTHOR = "example";
var PLUGIN_DESCRIPTION = "Replies pong to !ping and shows an HTML window on !about";

function onLoad() {
	tdesktop.log("hello.js loaded");
}

function onMessage(msg) {
	if (msg.text.indexOf("!ping") >= 0) {
		tdesktop.sendMessage(msg.peer_id, "pong from JS");
	} else if (msg.text.indexOf("!about") >= 0) {
		tdesktop.showHtml(
			"About",
			"<h2>Hello JS</h2><p style='color:#e91e63'>HTML and CSS work here.</p>");
	}
}

function onUnload() {
	tdesktop.log("hello.js unloaded");
}
