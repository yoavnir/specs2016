#ifndef SPECS2016__UTILS__TRACE__H
#define SPECS2016__UTILS__TRACE__H

#include <ostream>
#include "utils/SpecString.h"

extern bool g_bTraceAny;

#define SPECS_TRACE_LINE_LENGTH 92
#define INLINE_LITERAL_LENGTH   70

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

// Are any strings accumulated?
bool traceStringsAccumulated();

// Return the accumulated strings, clearing the buffer
std::string traceReturnAccumulatedStrings();

// Print out a PSpecString as markdown
std::string PS2MD(PSpecString ps, const char* title, const char* bullet = NULL);

// shortened form of a too long string
std::string traceShortenedForm(std::string& s);

#if CPP_STD_LEVEL >= 20

#define TRACE_RUN if (g_bDebugSpecsRun) [[unlikely]] traceStream()
#define TRACE_COMP if (g_bDebugSpecsCompile) [[unlikely]] traceStream()
#define TRACE_ALURUN if (g_bDebugAluRun) [[unlikely]] traceStream()
#define TRACE_ALUCOMP if (g_bDebugAluCompile) [[unlikely]] traceStream()
#define TRACE_ANY if (g_bTraceAny) [[unlikely]] traceStream()

#define TRACING_SPECS_RUN     (g_bDebugSpecsRun)      [[unlikely]]
#define TRACING_ALU_RUN       (g_bDebugAluRun)        [[unlikely]]
#define TRACING_SPECS_COMPILE (g_bDebugSpecsCompile)  [[unlikely]]
#define TRACING_ALU_COMPILE   (g_bDebugAluCompile)    [[unlikely]]

#else

#define TRACE_RUN if (g_bDebugSpecsRun) traceStream()
#define TRACE_COMP if (g_bDebugSpecsCompile) traceStream()
#define TRACE_ALURUN if (g_bDebugSpecsRun) traceStream()
#define TRACE_ALUCOMP if (g_bDebugSpecsCompile) traceStream()
#define TRACE_ANY if (g_bTraceAny) traceStream()

#define TRACING_SPECS_RUN     (__builtin_expect(g_bDebugSpecsRun, false))
#define TRACING_ALU_RUN       (__builtin_expect(g_bDebugAluRun, false))
#define TRACING_SPECS_COMPILE (__builtin_expect(g_bDebugSpecsCompile, false))
#define TRACING_ALU_COMPILE   (__builtin_expect(g_bDebugAluCompile, false))

#endif
// bullets for markdown

#define TRACE_BULLET_YELLOW_STAR   (reinterpret_cast<const char*>(u8"\U00002B50"))
#define TRACE_BULLET_BLUE_DIAMOND  (reinterpret_cast<const char*>(u8"\U0001F539"))
#define TRACE_BULLET_GREEN_CHECK   (reinterpret_cast<const char*>(u8"\U00002705"))
#define TRACE_BULLET_RED_FLAME     (reinterpret_cast<const char*>(u8"\U0001F525"))


#endif // SPECS2016__UTILS__TRACE__H
