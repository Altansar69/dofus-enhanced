#pragma once
#include "travel/chat-tp-links.hpp"
#include <cstdint>
#include <string>
void InstallChatTravel();
// False when InstallChatTravel did not complete: no trip can be planned.
bool ChatTravelAvailable();
// Throws when chat travel is not installed (the callers show or log the
// message); in any other state where no trip can start, does nothing.
void StartChatTravel(ChatTpTarget target);
// Explicit map-menu selection: use this exact zaap, with no onward route.
void StartHavenbagZaap(int64_t map);
void TickChatTravel();
void TickChatTravelPlanning();
void RestoreChatTravel();
// A line in the native local chat history (no send, no network action), with
// its own prefix ("TP : ", "Metamob : "); same text within 2 s is shown once.
void PostChatNotice(const std::string& text);
