#pragma once

inline bool TestCheat(const char* cheat)
{
	char *c = (char *)0x00969110;
	char buf[30];
	if (strlen(cheat) >= sizeof(buf)) return false; // the game remembers only the last 29 characters
	strcpy(buf, cheat);
	char *s = _strrev(buf);
	if (_strnicmp(s, c, strlen(s))) return false;
	c[0] = 0;
	return true;
}
