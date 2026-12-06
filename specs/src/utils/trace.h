#ifndef SPECS2016__UTILS__TRACE__H
#define SPECS2016__UTILS__TRACE__H

#include <ostream>
#include "utils/SpecString.h"

extern bool g_bTraceAny;

// Destination stream for trace output (--trace-*).
std::ostream& traceStream();

// Redirect trace output to a file (--trace-file / -d). Returns false
// if the file could not be opened for writing.
bool openTraceStream(const std::string& filename);

// Redirect trace output temporarily to an internal 
// string buffer.
void pushTraceStream();

// End redirection to string buffer, returning the string
std::string popTraceStream();

// Accumulate strings into a large buffer
void traceAccumulateStrings(const std::string& s);

// Return the accumulated strings, clearing the buffer
std::string traceReturnAccumulatedStrings();

// Print out a PSpecString as markdown
std::string PS2MD(PSpecString ps, const char* title);

#define TRACE_RUN if (g_bDebugSpecsRun) traceStream()

#define TRACE_COMP if (g_bDebugSpecsCompile) traceStream()

#define TRACE_ANY if (g_bTraceAny) traceStream()

// bullets for markdown

#define TRACE_BULLET_YELLOW_STAR   (reinterpret_cast<const char*>(u8"\U00002B50"))
#define TRACE_BULLET_BLUE_DIAMOND  (reinterpret_cast<const char*>(u8"\U0001F539"))
#define TRACE_BULLET_GREEN_CHECK   (reinterpret_cast<const char*>(u8"\U00002705"))
#define TRACE_BULLET_RED_FLAME     (reinterpret_cast<const char*>(u8"\U0001F525"))


#endif // SPECS2016__UTILS__TRACE__H
