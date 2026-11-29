#pragma once
#include "core/runtime.hpp"
void InstallSpousePartyMenu();
// True once InstallSpousePartyMenu completed: ReadPartySpouse and TeleportPartySpouse answer.
bool SpousePartyMenuAvailable();
void TickSpousePartyMenu();
void RestoreSpousePartyMenu();
bool HandleSpousePartyMenuCallback(managed::Obj callback, managed::Obj view);
bool ReadPartySpouse(managed::Obj member, std::string& distance, bool& online, const char** reason = nullptr);
bool TeleportPartySpouse(managed::Obj member);
