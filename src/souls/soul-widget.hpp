#pragma once
void InstallSoulWidget();
void TickSoulWidget();
void RestoreSoulWidget();
bool SoulWidgetCleanupPending();
// True once InstallSoulWidget completed: its hook on the game's toggle buttons
// is the one that hands the party widgets (social/) their clicks.
bool SoulWidgetAvailable();
