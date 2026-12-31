#include "WeaponAnims.h"
#include "MixSets.h"
#include "CAnimManager.h"
#include "CModelInfo.h"
#include "CStreaming.h"
#include "CWeaponInfo.h"
#include <set>

namespace {
	// Returns -1 if the weapon needs nothing else than what its model loads
	int GetMissingBlock(const CWeaponInfo& info) {
		// The game loads the animations of melee weapons in its own way. Skill levels that don't exist have no model
		if (info.m_nWeaponFire == WEAPON_FIRE_MELEE || info.m_nModelId <= 0)
			return -1;

		// For an unknown name in weapon.dat, the game uses the number of styles
		const int style = static_cast<int>(info.m_nAnimToPlay);
		if (style < 0 || style >= CAnimManager::ms_numAnimAssocDefinitions)
			return -1;

		// ped.ifp is always loaded, and not by the streaming
		const char* blockName = CAnimManager::GetAnimBlockName(style);
		if (_stricmp(blockName, "ped") == 0)
			return -1;

		CBaseModelInfo* model = CModelInfo::GetModelInfo(info.m_nModelId);
		const int block = CAnimManager::GetAnimationBlockIndex(blockName);
		return model && model->GetAnimFileIndex() != block ? block : -1;
	}
}

void WeaponAnims::Load() {
	std::set<int> blocks;
	for (int type = WEAPONTYPE_UNARMED; type <= WEAPONTYPE_PARACHUTE; ++type) {
		const bool hasSkills = type >= WEAPONTYPE_PISTOL && type <= WEAPONTYPE_TEC9;
		for (int skill = hasSkills ? WEAPSKILL_POOR : WEAPSKILL_STD; skill <= (hasSkills ? WEAPSKILL_COP : WEAPSKILL_STD); ++skill) {
			const int block = GetMissingBlock(*CWeaponInfo::GetWeaponInfo(static_cast<eWeaponType>(type), static_cast<unsigned char>(skill)));
			if (block >= 0)
				blocks.insert(block);
		}
	}
	if (blocks.empty())
		return;

	// Limit adjusters can move it, so it's read from CStreaming::SetMissionDoesntRequireAnim
	const int firstBlockModel = injector::ReadMemory<int>(0x48B575, true);

	MixSets::lg << "LoadWeaponAnims:";
	for (int block : blocks) {
		// GAME_REQUIRED isn't removed by the streaming, by scripts which release the block, or when a savegame is loaded
		CStreaming::RequestModel(firstBlockModel + block, GAME_REQUIRED | PRIORITY_REQUEST);
		MixSets::lg << " " << CAnimManager::ms_aAnimBlocks[block].szName;
	}
	MixSets::lg << "\n";

	// Now, before a ped can use one of the weapons
	CStreaming::LoadAllRequestedModels(true);
}
