#pragma once

namespace network {
// -1 is reserved for the browser renderer, which owns its own network UI.
enum Status { NeedsSetup=0, Connecting=1, Connected=2, Failed=3 };
void begin(const char* defaultSsid,const char* defaultPassword);
bool configured();
Status status();
void open();
bool active();
// Called every keyboard scan, including while the editor is closed.
bool update();
void render();
}
