#include <iostream>
#include <fstream>
#include <sstream>
#include "ErrorReporting.h"
#include "trace.h"

// Destination for ALU debug output (--trace-alu-comp / --trace-alu-run).
// Defaults to std::cerr; redirected to a file by --trace-file / -d.
static std::ofstream g_traceFile;
std::ostream* g_pTraceStream = &std::cerr;
bool g_bTraceAny = false;

std::ostream& traceStream()
{
	return *g_pTraceStream;
}

bool openTraceStream(const std::string& filename)
{
	g_traceFile.open(filename, std::ios::out | std::ios::trunc);
	if (!g_traceFile.is_open()) {
		return false;
	}
	g_pTraceStream = &g_traceFile;
	return true;
}

static std::ostream* pSavedStream = nullptr;

void pushTraceStream()
{
	MYASSERT(pSavedStream==nullptr);
	static std::ostringstream oss;
	oss.str("");
	oss.clear();
	pSavedStream = g_pTraceStream;
	g_pTraceStream = &oss;
}

std::string popTraceStream()
{
	MYASSERT_NOT_NULL(pSavedStream);
	std::ostringstream* pOSS = dynamic_cast<std::ostringstream*>(g_pTraceStream);
	MYASSERT_NOT_NULL(pOSS);
	auto ret = pOSS->str();
	g_pTraceStream = pSavedStream;
	pSavedStream = nullptr;
	return ret;
}

static std::string g_accumulatedString;

// Accumulate strings into a large buffer
void traceAccumulateStrings(const std::string& s)
{
	g_accumulatedString += s;
}

// Were any trace strings accumulated?
bool traceStringsAccumulated()
{
	return !g_accumulatedString.empty();
}

// Return the accumulated strings, clearing the buffer
std::string traceReturnAccumulatedStrings()
{
	auto ret = g_accumulatedString;
	g_accumulatedString.clear();
	return ret;
}

std::string PS2MD(PSpecString ps, const char* title, const char* bullet)
{
	if (0==ps->length()) {
		std::string ret("**[");
		ret += title;
		ret += "]**: (empty)\n";
		return ret;
	}
	if (std::string::npos!=ps->find("\n") || ps->length() > SPECS_TRACE_LINE_LENGTH) {
		std::string ret;
		if (bullet) ret += bullet;
		ret += " **[";
		ret += title;
		ret += "]**\n```\n";
		ret += *ps;
		if (ps->back()=='\n') 
			ret += "```\n";
		else ret += "\n```\n";
		return ret;
	} else {
		std::string ret;
		if (bullet) ret += bullet;
		ret += " **[";
		ret += title;
		ret += "]**: `";
		ret += *ps;
		ret += "`\n";
		return ret;
	}
}

std::string traceShortenedForm(std::string& s)
{
	if (s.length() <= INLINE_LITERAL_LENGTH) return s;

	size_t fragLen = (INLINE_LITERAL_LENGTH - 30) / 2; // 30 is the size of the "...[111 characters elided]..." string

	return s.substr(0,fragLen) + "...[" + std::to_string(s.length()-2*fragLen) + 
			" characters elided]..." + s.substr(s.length()-fragLen, fragLen);
}
