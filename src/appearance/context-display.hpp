#pragma once

// The click dispatch of every row the mod adds to a native context menu: the
// display menu's own and the other features' (map travel, gauges, souls,
// spouse). Installed before them and apart from the display menu.
void InstallContextMenuCallbacks();
bool ContextMenuCallbacksAvailable();
void InstallContextDisplayMenu();
void TickContextDisplayMenu();
void RestoreContextDisplayMenu();
