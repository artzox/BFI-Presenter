# Window test

Draws the DX add-on's settings window (`dx/bfi_window.h`) without a game and clicks through it: the whole add-on is compiled
into a test program with the real Dear ImGui behind ReShade's function table (functions that return `ImVec2` the way MSVC does).
It checks the tabs, saving, undo, the caps, the shortcut keys, the log and the status box, and writes pictures.

    IMGUI=/path/to/imgui-1.91.8-docking ./run.sh [font size]

Needs MinGW-w64 and Wine. The pictures (`.ppm`) are in `/tmp/bfi-window-test/out` (`BUILD` changes the folder).
