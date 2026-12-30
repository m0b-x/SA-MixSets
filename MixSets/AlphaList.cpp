#include "AlphaList.h"
#include "MixSets.h"
#include <algorithm>
#include <vector>

namespace {
	// ---- Structures of the game which aren't in the SDK

	struct AlphaObject {
		void* object;
		void* renderFunction;
		float distance;
	};

	struct Link {
		AlphaObject data;
		Link* previous;
		Link* next;
	};
	static_assert(sizeof(Link) == 0x14);

	// CLinkList
	struct List {
		Link usedHead, usedTail; // From near to far
		Link freeHead, freeTail;
		Link* links;
	};
	static_assert(offsetof(List, freeHead) == 0x28 && sizeof(List) == 0x54);

	void Remove(Link* link) {
		link->previous->next = link->next;
		link->next->previous = link->previous;
	}

	void InsertBehind(Link* previous, Link* link) {
		link->previous = previous;
		link->next = previous->next;
		link->next->previous = link;
		previous->next = link;
	}

	// ---- Original functions

	using InsertFunction = Link*(__thiscall*)(List*, const AlphaObject*);
	using ScanFunction = void(__cdecl*)();

	InsertFunction originalInsert;
	ScanFunction originalScan;

	// ----

	bool isScanning = false;
	List* unsortedList = nullptr;

	// Added memory is never freed, the game keeps it in its list until it exits
	void AddFreeLinks(List* list) {
		constexpr int CHUNK = 256;
		if (auto* links = static_cast<Link*>(calloc(CHUNK, sizeof(Link)))) {
			for (int i = 0; i < CHUNK; ++i)
				InsertBehind(&list->freeHead, &links[i]);
		}
	}

	// CLinkList::InsertSorted, for the list of transparent objects. Puts each object in front of the ones which are as far away
	Link* __fastcall Insert(List* list, void*, const AlphaObject* object) {
		if (!isScanning)
			return originalInsert(list, object);

		if (list->freeHead.next == &list->freeTail)
			AddFreeLinks(list);
		Link* const link = list->freeHead.next;
		if (link == &list->freeTail)
			return nullptr;

		link->data = *object;
		Remove(link);
		InsertBehind(&list->usedHead, link);
		unsortedList = list;
		return link;
	}

	void Sort(List* list) {
		struct Entry {
			float distance;
			Link* link;
		};
		static std::vector<Entry> entries;

		entries.clear();
		for (Link* link = list->usedHead.next; link != &list->usedTail; link = link->next)
			entries.push_back({ link->data.distance, link });
		// Objects which are equally far away must keep their order, otherwise they could flicker
		std::ranges::stable_sort(entries, {}, &Entry::distance);

		Link* previous = &list->usedHead;
		for (const Entry& entry : entries) {
			previous->next = entry.link;
			entry.link->previous = previous;
			previous = entry.link;
		}
		previous->next = &list->usedTail;
		list->usedTail.previous = previous;
	}

	// CRenderer::ScanWorld. It clears the list, then it adds everything visible
	void __cdecl ScanWorld() {
		isScanning = MixSets::G_FastAlphaSort;
		originalScan();
		isScanning = false;

		if (unsortedList) {
			Sort(unsortedList);
			unsortedList = nullptr;
		}
	}
}

void AlphaList::Setup() {
	static bool installed = false;
	if (!MixSets::G_FastAlphaSort || installed)
		return;

	constexpr uintptr_t INSERT_CALL = 0x7345F2, SCAN_CALL = 0x5558DD;
	if (injector::ReadMemory<uint8_t>(INSERT_CALL, true) != 0xE8 || injector::ReadMemory<uint8_t>(SCAN_CALL, true) != 0xE8) {
		MixSets::lg << "FastAlphaSort is ignored, another mod already changes the list of transparent objects" << "\n";
		return;
	}
	installed = true;
	originalInsert = reinterpret_cast<InsertFunction>(injector::MakeCALL(INSERT_CALL, Insert, true).as_int());
	originalScan = reinterpret_cast<ScanFunction>(injector::MakeCALL(SCAN_CALL, ScanWorld, true).as_int());
}
