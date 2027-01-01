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

	// KEY=VALUE or SECTION/KEY=VALUE, and !KEY removes the line. Returns false if there is no such line
	bool Change(const std::string& change) {
		const bool isRemoved = change[0] == '!';
		const size_t equals = change.find('=');
		const Line line = Find(isRemoved ? change.substr(1) : change.substr(0, equals));
		if (!line.exists)
			return isRemoved;
		if (isRemoved)
			text.erase(line.begin, (std::min)(text.find_first_not_of("\r\n", line.end), text.size()) - line.begin);
		else
			text.replace(line.value, line.valueEnd - line.value, change.substr(equals + 1));
		return true;
	}

private:
	std::string path, text;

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
