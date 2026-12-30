#pragma once
#include "plugin.h"

// g_fx.Update call in CGame::Process. Entities have already moved in this frame, particles haven't
inline plugin::ThiscallEvent<plugin::AddressList<0x53C1F0, plugin::H_CALL>, plugin::PRIORITY_BEFORE, plugin::ArgPickNone, void(void*, RwCamera*, float)> fxUpdateEvent;
