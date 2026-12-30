#include "AnimNameViewer.h"
#include "MixSets.h"
#include "game_sa\common.h"
#include "game_sa\CAnimBlendAssociation.h"
#include "game_sa\CAnimBlendHierarchy.h"
#include "game_sa\CFont.h"
#include "game_sa\CKeyGen.h"
#include "game_sa\CSprite2d.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>

using namespace plugin;

namespace {
	// Layout in pixels at 1080p. LEFT and RIGHT are distances from the right edge of the screen
	constexpr float PANEL_LEFT = 310.0f;
	constexpr float PANEL_RIGHT = 40.0f;
	constexpr float PANEL_TOP = 265.0f;
	constexpr float ROW_LEFT = 300.0f;
	constexpr float ROW_RIGHT = 50.0f;
	constexpr float ROW_WIDTH = ROW_LEFT - ROW_RIGHT;
	constexpr float ROW_HEIGHT = 50.0f;
	constexpr float FIRST_ROW_TOP = 275.0f;
	constexpr float BAR_OFFSET = 25.0f; // From the top of the row
	constexpr float BAR_HEIGHT = 8.0f;
	constexpr float BAR_FILL_HEIGHT = 6.0f;
	constexpr float TEXT_WIDTH_SCALE = 0.6f;
	constexpr float TEXT_HEIGHT_SCALE = 1.2f;

	// As many as fit on the screen
	constexpr size_t MAX_ROWS = static_cast<size_t>((1080.0f - FIRST_ROW_TOP) / ROW_HEIGHT);

	// Animation files have room for 23 characters, the old ANPK format for more.
	// The game's font code queues text in a 512 byte buffer, so this also has to stay well below that.
	constexpr size_t MAX_NAME_LENGTH = 63;

	// The game has room for 2500 animations, limit adjusters raise that
	constexpr size_t EXPECTED_NAMES = 4096;

	// 0 to 1. The length can be 0, for example for an empty animation
	float GetProgress(const CAnimBlendAssociation& anim) {
		const float totalTime = anim.m_pHierarchy->m_fTotalTime;
		if (!(totalTime > 0.0f))
			return 0.0f;

		const float progress = anim.m_fCurrentTime / totalTime;
		return progress > 0.0f ? std::min(progress, 1.0f) : 0.0f; // NaN gives 0 too
	}

	void SetupFont() {
		CFont::SetOrientation(ALIGN_LEFT);
		CFont::SetColor(CRGBA(255, 255, 255, 255));
		CFont::SetDropShadowPosition(0);
		CFont::SetFontStyle(FONT_MENU);
		CFont::SetProportional(true);
		CFont::SetWrapx(SCREEN_COORD_MAX_X * 2.0f); // Never wrap, long names are squeezed instead
		CFont::SetBackground(false, false);
	}

	// Prints one line, squeezed horizontally if it is wider than the row
	void PrintRowText(float top, const char* text) {
		const float scaleX = SCREEN_MULTIPLIER(TEXT_WIDTH_SCALE);
		const float scaleY = SCREEN_MULTIPLIER(TEXT_HEIGHT_SCALE);
		const float maxWidth = SCREEN_COORD(ROW_WIDTH);

		CFont::SetScale(scaleX, scaleY);
		const float width = CFont::GetStringWidth(text, true, false);
		if (width > maxWidth)
			CFont::SetScale(scaleX * maxWidth / width, scaleY);

		CFont::PrintString(SCREEN_COORD_RIGHT(ROW_LEFT), SCREEN_COORD(top), text);
	}

	void DrawProgressBar(float top, float progress) {
		CSprite2d::DrawRect(
			SCREEN_RECT_RIGHT(ROW_LEFT, top, ROW_RIGHT, top + BAR_HEIGHT),
			CRGBA(130, 130, 130, 255));
		CSprite2d::DrawRect(
			SCREEN_RECT_RIGHT(ROW_LEFT, top, ROW_LEFT - ROW_WIDTH * progress, top + BAR_FILL_HEIGHT),
			CRGBA(210, 210, 210, 255));
	}
}

AnimNameViewer& AnimNameViewer::GetInstance() {
	static AnimNameViewer instance;
	return instance;
}

AnimNameViewer::AnimNameViewer() {
	namesByHash.reserve(EXPECTED_NAMES);

	// CKeyGen::GetUppercaseKey call in CAnimBlendHierarchy::SetName, used by all animation file loaders
	static CdeclEvent<AddressList<0x4CF2D8, H_CALL>, PRIORITY_AFTER, ArgPickN<const char*, 0>, unsigned int(const char*)> setAnimNameEvent;

	setAnimNameEvent += [this](const char* name) {
		StoreName(name);
	};

	Events::drawingEvent += [this] {
		if (MixSets::G_ShowAnimNameViewer)
			Draw();
	};
}

void AnimNameViewer::StoreName(const char* name) {
	const auto [entry, isNew] = namesByHash.try_emplace(CKeyGen::GetUppercaseKey(name));
	if (!isNew)
		return; // Loaded before, animation files are streamed in and out

	std::string& stored = entry->second;
	stored.assign(name, strnlen(name, MAX_NAME_LENGTH));

	// CFont takes ~ as the start of a token, and reads past the end of the text if there is no second one.
	// Anything that isn't printable ASCII can only come from a damaged file.
	std::replace_if(stored.begin(), stored.end(), [](char c) { return c < ' ' || c > '}'; }, '-');
}

void AnimNameViewer::Draw() const {
	CPed* player = FindPlayerPed();
	if (!player || !player->m_pRwClump)
		return;

	// Don't use RpAnimBlendClumpGetNumAssociations to count them, it crashes on a clump without animation data
	std::array<const CAnimBlendAssociation*, MAX_ROWS> anims;
	size_t numAnims = 0;
	for (CAnimBlendAssociation* anim = RpAnimBlendClumpGetFirstAssociation(player->m_pRwClump);
		anim && numAnims < anims.size();
		anim = RpAnimBlendGetNextAssociation(anim))
	{
		if (anim->m_pHierarchy)
			anims[numAnims++] = anim;
	}
	if (numAnims == 0)
		return;

	CSprite2d::DrawRect(
		SCREEN_RECT_RIGHT(PANEL_LEFT, PANEL_TOP, PANEL_RIGHT, FIRST_ROW_TOP + ROW_HEIGHT * numAnims),
		CRGBA(30, 30, 30, 255));

	SetupFont();

	for (size_t i = 0; i < numAnims; ++i) {
		const CAnimBlendAssociation& anim = *anims[i];
		const float top = FIRST_ROW_TOP + ROW_HEIGHT * i;

		const auto entry = namesByHash.find(anim.m_pHierarchy->m_hashKey);
		const char* name = entry != namesByHash.end() ? entry->second.c_str() : "Unknown";
		const char* suffix = (anim.m_nFlags & ANIMATION_PARTIAL) ? " (P)" : "";

		char text[MAX_NAME_LENGTH + 16];
		snprintf(text, sizeof(text), "%u. %s%s", static_cast<unsigned int>(i + 1), name, suffix);

		PrintRowText(top, text);
		DrawProgressBar(top + BAR_OFFSET, GetProgress(anim));
	}

	// The text is only queued so far. Draw it now, before something else changes the font state
	CFont::DrawFonts();
}
