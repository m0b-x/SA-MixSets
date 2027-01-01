// For the tests without the game, tests/unit.bat builds and runs them
#pragma once
#include <cstdarg>
#include <cstdio>

inline int numChecks = 0, numFailed = 0;

// Only prints what went wrong
inline void Check(bool passed, const char* format, ...) {
	++numChecks;
	if (passed || ++numFailed > 20)
		return;
	va_list arguments;
	va_start(arguments, format);
	printf("  FAIL: ");
	vprintf(format, arguments);
	printf("\n");
	va_end(arguments);
}

// For the end of main
inline int Summary(const char* name) {
	printf("%s %s: %d checks, %d failed\n", numFailed ? "FAIL" : "PASS", name, numChecks, numFailed);
	return numFailed ? 1 : 0;
}
