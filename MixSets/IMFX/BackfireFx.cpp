#include "BackfireFx.h"
#include "FxUpdateEvent.h"
#include "WeaponFx.h"
#include "game_sa\FxManager_c.h"
#include "game_sa\FxSystemBP_c.h"
#include <algorithm>
#include <vector>

namespace {
	struct ActiveFx {
		const FxSystem_c* fx;
		const RwMatrix* vehicleMatrix;
		RwMatrix pose; // Copy of the vehicle matrix, as of the last update
	};

	std::vector<ActiveFx> activeFxs;
	std::vector<ActiveFx> lastActiveFxs; // Of the previous frame

	const FxSystemBP_c* FindBlueprint(const char* name) {
		return g_fxMan.FindFxSystemBP(const_cast<char*>(name)); // Doesn't modify it
	}

	void BeforeFxUpdate() {
		std::swap(activeFxs, lastActiveFxs);
		activeFxs.clear();
		if (!BackfireFx::enabled)
			return;

		const FxSystemBP_c* const blueprints[] = { FindBlueprint("backfire"), FindBlueprint("backfire_high"), FindBlueprint("gunflash") };

		auto& list = g_fxMan.m_fxSystemList;
		for (FxSystem_c* fx = list.GetHead(); fx; fx = list.GetNext(fx)) {
			if (std::ranges::find(blueprints, fx->m_pBlueprint) == std::end(blueprints))
				continue;
			// Gunshots own a copy of their matrix, only VehFuncs uses the one of the vehicle.
			// It might be deleted already if the effect is killed
			if (!fx->m_pParentMatrix || fx->m_nFlags.bOwnedParentMatrix || fx->m_nKillStatus >= FX_KILLED)
				continue;

			const RwMatrix& pose = *fx->m_pParentMatrix;
			const auto last = std::ranges::find_if(lastActiveFxs, [fx](const ActiveFx& active) {
				return active.fx == fx && active.vehicleMatrix == fx->m_pParentMatrix;
			});
			const bool hasParticles = last != lastActiveFxs.end() && WeaponFx::MoveParticles(fx, last->pose, pose) > 0;

			if (fx->m_nPlayStatus == FX_PLAYING || hasParticles)
				activeFxs.push_back({ fx, fx->m_pParentMatrix, pose });
		}
	}
}

void BackfireFx::Setup() {
	static bool installed = false;
	if (installed)
		return;
	installed = true;
	fxUpdateEvent.before += BeforeFxUpdate;
}
