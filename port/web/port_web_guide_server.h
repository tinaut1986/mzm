#pragma once
// The web guide: a page served by the console with the map and Samus on it, read only
// (docs/web-guide.md). OPTIONS > WEB GUIDE turns it on (web_guide in the settings file, off by default).
#include <stdbool.h>

enum { WEB_GUIDE_PORT = 8080 };

// Starts and stops the server as the option says. Every frame, on the logic thread.
void WebGuide_Tick(void);
// Stops it and waits for its thread, before the program ends.
void WebGuide_Shutdown(void);
// "192.168.1.50:8080" and true while it serves; otherwise the reason it does not, and false.
bool WebGuide_Address(char* out, unsigned cap);
