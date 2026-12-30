#pragma once

#include <string>
#include <unordered_map>

/*
	Lists the animations playing on the player, with their progress (ini: AnimNameViewer).

	The game only keeps a hash of each animation's name, so the names are stored while the
	animation files load. This is done even while the viewer is off: the ini can be reloaded
	during the game, and by then it is too late to get them.
*/
class AnimNameViewer {
public:
	// The first call installs the hooks, so make it after the game version check
	static AnimNameViewer& GetInstance();

	AnimNameViewer(const AnimNameViewer&) = delete;
	AnimNameViewer& operator=(const AnimNameViewer&) = delete;

private:
	AnimNameViewer();

	void StoreName(const char* name);
	void Draw() const;

	std::unordered_map<unsigned int, std::string> namesByHash;
};
