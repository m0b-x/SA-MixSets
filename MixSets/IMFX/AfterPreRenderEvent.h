#pragma once
#include "plugin.h"

// CWorld::ProcessPedsAfterPreRender call in Idle. The bones of all peds have their final pose, nothing of this frame is drawn yet
inline plugin::CdeclEvent<plugin::AddressList<0x53EA03, plugin::H_CALL>, plugin::PRIORITY_AFTER, plugin::ArgPickNone, void()> afterPreRenderEvent;
