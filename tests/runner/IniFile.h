// Changes single lines of MixSets.ini, and keeps everything else as it is. Its path is in MIXSETS_TEST_INI
#pragma once
#include <windows.h>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

class IniFile {
public:
	IniFile() {
		char buffer[MAX_PATH] = "";
		GetEnvironmentVariableA("MIXSETS_TEST_INI", buffer, MAX_PATH);
		path = buffer;
		std::stringstream content;
		content << std::ifstream(path, std::ios::binary).rdbuf();
		text = content.str();
	}

	void Save() const {
		std::ofstream(path, std::ios::binary) << text;
	}

	std::string Get(const std::string& key) const {
		const Line line = Find(key);
		return line.exists ? text.substr(line.value, line.valueEnd - line.value) : "";
	}

	// KEY=VALUE, and !KEY removes the line. SECTION/KEY=VALUE also adds a line. Returns false if that isn't possible
	bool Change(const std::string& change) {
		const bool isRemoved = change[0] == '!';
		const size_t equals = change.find('=');
		const std::string key = isRemoved ? change.substr(1) : change.substr(0, equals);
		const Line line = Find(key);
		if (!line.exists)
			return isRemoved || Add(key, change.substr(equals + 1));
		if (isRemoved)
			text.erase(line.begin, (std::min)(text.find_first_not_of("\r\n", line.end), text.size()) - line.begin);
		else
			text.replace(line.value, line.valueEnd - line.value, change.substr(equals + 1));
		return true;
	}

private:
	std::string path, text;

	bool Add(const std::string& key, const std::string& value) {
		const size_t slash = key.find('/');
		// At the start of a line, comments also mention sections
		const size_t section = slash == std::string::npos ? slash : text.find("\n[" + key.substr(0, slash) + "]");
		if (section == std::string::npos)
			return false;
		text.insert((std::min)(text.find_first_of("\r\n", section + 1), text.size()), "\r\n" + key.substr(slash + 1) + " = " + value);
		return true;
	}

	struct Line {
		bool exists = false;
		size_t begin = 0, value = 0, valueEnd = 0, end = 0;
	};

	Line Find(std::string key) const {
		std::string wantedSection, section;
		if (const size_t slash = key.find('/'); slash != std::string::npos) {
			wantedSection = key.substr(0, slash);
			key = key.substr(slash + 1);
		}
		for (size_t begin = 0, end; begin < text.size(); begin = (std::min)(text.find_first_not_of("\r\n", end), text.size())) {
			end = (std::min)(text.find_first_of("\r\n", begin), text.size());
			if (text[begin] == '[')
				section = text.substr(begin + 1, text.find(']', begin) - begin - 1);
			const size_t equals = text.find('=', begin);
			if (equals == std::string::npos || equals >= end)
				continue;
			const size_t keyEnd = text.find_last_not_of(" \t", equals - 1) + 1;
			if (keyEnd - begin != key.size() || _strnicmp(&text[begin], key.c_str(), key.size()) != 0 || (!wantedSection.empty() && wantedSection != section))
				continue;
			const size_t comment = (std::min)(text.find_first_of("#;", equals), end);
			const size_t value = (std::min)(text.find_first_not_of(" \t", equals + 1), comment);
			const size_t valueEnd = (std::max)(text.find_last_not_of(" \t", comment - 1) + 1, value);
			return { true, begin, value, valueEnd, end };
		}
		return {};
	}
};
