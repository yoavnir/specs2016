#include "utils/ErrorReporting.h"
#include "utils/aluFunctions.h"
#include "utils/TimeUtils.h"
#include "utils/aluRand.h"
#include "utils/aluRegex.h"
#include "processing/Config.h"
#include "processing/persistent.h"
#include "processing/ProcessingState.h"
#include "processing/Reader.h"
#include "utils/utf8.h"
#include <cstring>
#include <cmath>
#include <functional>
#include <set>
#include <sstream>
#include <iomanip>
#include <algorithm> // for std::reverse
#include <cstdlib>   // for std::getenv
#include <cstdio>    // for popen/_popen
#include <array>     // for the shell command read buffer
#if CPP_STD_LEVEL >= 20
#include <numbers>   // for e_v and pi_v
#endif
#ifndef WIN64
#include <sys/wait.h>  // for WIFEXITED/WEXITSTATUS
#include <unistd.h>    // for mkstemp and close
#endif

#define PAD_CHAR ' '

/*
 * In UTF8 mode, the string functions count graphemes rather than bytes, in
 * both lengths and positions. A string that is all ASCII gives the same count
 * either way, so the grapheme versions are only used when one of the
 * strings involved is not.
 *
 * Functions that need it are written as templates over the string type:
 * std::string for bytes, and utf8::GraphemeString for grapheme clusters.
 */

static size_t strLength(const std::string& s)
{
	if (UTF8_STRING_IS_ASCII(s))
		return s.length();
	return utf8::charCount(s);
}

// Like std::string::substr, but pos and count are characters
static std::string strSubstr(const std::string& s, size_t pos, size_t count = std::string::npos)
{
	if (UTF8_STRING_IS_ASCII(s))
		return s.substr(pos, count);
	return utf8::substr(s, pos, count);
}

#define PERCENTS (ALUFloat(100.0))

stateQueryAgent* g_pStateQueryAgent = nullptr;
outputAgent* g_pOutputAgent = nullptr;

void setStateQueryAgent(stateQueryAgent* qa)
{
	g_pStateQueryAgent = qa;
}

void setOutputAgent(outputAgent* pAgent)
{
	g_pOutputAgent = pAgent;
}

static bool g_localeSpecified = false;
static std::string g_localeName;
void specPrettySetLocale(std::string& value)
{
	bool bVerbose = g_bVerbose;
#ifdef DEBUG
	bVerbose = true;
#endif
	try {
		auto locale = std::locale(value);
		if (bVerbose) {
			auto pNumPunct = new std::numpunct_byname<char>(value);
			std::cerr << "Locale <" << value <<"> uses <" << pNumPunct->decimal_point()
				<< "> as decimal point, <" << pNumPunct->thousands_sep()
				<< "> as separator in a <";
			for (size_t i=0 ; i<pNumPunct->grouping().length(); i++) {
				if (i>0) std::cerr << '/';
				auto c = pNumPunct->grouping()[i];
				if (CHAR_MAX==c) std::cerr << "unlimited";
				else std::cerr << int(c);
			}
			std::cerr << "> grouping." << std::endl;
		} 
		g_localeName = value;
		g_localeSpecified = true;
	} catch(std::runtime_error&) {
		std::string err = "Invalid locale <" + value + ">";
		std::cerr << err << std::endl;
	}
}

static void throw_argument_issue(const char* _funcName, unsigned int argIdx, const char* argName, const char* message)
{
	std::string err(_funcName);

	// Remove the AluFunc_ prefix
	err = err.substr(8) + ": " + message;

	if (argIdx>0) {
		err += ": #" + std::to_string(argIdx);
		if (argName) {
			err = err + " (" + argName + ")";
		}
	}

	MYTHROW(err);
}

#define ASSERT_NOT_ELIDED(arg,idx,name)     \
	if (nullptr == (arg)) { throw_argument_issue(__func__,idx,#name,"Argument must not be elided"); }

#define ASSERT_ARG_OR_RECORD(arg,idx,name)   \
	if ((nullptr == (arg)) && (nullptr == g_pStateQueryAgent->currRecord())) {  \
		throw_argument_issue(__func__,idx,#name,"Missing --force-read-input switch. Argument elided with no forced read"); \
	}

#define THROW_ARG_ISSUE(idx,name,msg)       \
		throw_argument_issue(__func__,idx,#name,msg.c_str());

#define ARG_INT_WITH_DEFAULT(arg,def)       \
		((nullptr == (arg)) ? def : (arg)->getInt())

#define ARG_STR_WITH_DEFAULT(arg,def)       \
		((nullptr == (arg)) ? def : (arg)->getStr())

#define ARG_SINGLECHAR_WITH_DEFAULT(s,arg,def,fn)	\
		std::string s;					\
		if ((nullptr!=(arg))) {			\
			s = (arg)->getStr();		\
			if (1 != strLength(s)) {	\
				std::string err = #fn ": Pad argument should be 1 char. Got <" + s + ">"; \
				MYTHROW(err);			\
			}							\
		} else s = def;

#define ARG_FLOAT_WITH_DEFAULT(arg,def)       \
		((nullptr == (arg)) ? def : (arg)->getFloat())

/*
 *
 * HELP command support
 * ====================
 */

size_t g_help_padding = 40;
static void aluFunc_help_builtin_func(std::string name, unsigned int argc, std::string sshort, std::string slong, bool bLong)
{
	size_t lengthSoFar;
	std::cout << "* " << name;
	lengthSoFar = name.length();
	if (sshort.length() > 0) {
		if (bLong) {
			std::cout << sshort << "\n";
		} else {
			size_t pos = sshort.find(")");
			lengthSoFar += pos;
			std::cout << sshort.substr(0,pos+2);
			static std::string dashes = "..........................................";
			std::cout << dashes.substr(0,g_help_padding-lengthSoFar)
						<< sshort .substr(pos+3) << "\n";
		}
	} else {
		static std::string default_args = "x,y,x,w,t";
		std::cout << "(" << default_args.substr(0,argc*2-1) << ")\n";
	}
	if (bLong) {
		if (slong.length() > 0) {
			std::cout << "\n" << slong << "\n\n";
		} else {
			std::cout << "\n";
		}
	}
}

static void aluFunc_help_builtin_header(const std::string& shdr)
{
	static std::string dashes("----------------------------------------");
	std::cout << "\n" << shdr << "\n" << dashes.substr(0,shdr.length()) << "\n";
}

#define X(fn,argc,flags,rl,shorthelp,longhelp) aluFunc_help_builtin_func(#fn,argc,shorthelp,longhelp,false);
#define H(hdr,len)  aluFunc_help_builtin_header(#hdr); g_help_padding = len;
void aluFunc_help_builtin()
{
	ALU_FUNCTION_LIST
}
#undef X
#undef H

#define X(fn,argc,flags,rl,shorthelp,longhelp) if (funcName==#fn) {              \
				std::cout << "\n";                                               \
				aluFunc_help_builtin_func(#fn, argc, shorthelp, longhelp, true); \
				return true;                                                     \
			}
#define H(hdr,len)
bool aluFunc_help_one_builtin(std::string& funcName)
{
	ALU_FUNCTION_LIST
	return false;
}
#undef X
#undef H

/*
 *
 *
 * ALU FUNCTIONS
 * =============
 *
 *
 */

PValue AluFunc_abs(PValue op)
{
	ASSERT_NOT_ELIDED(op,1,op);
	if (op->getType()==counterType__Int) {
		ALUInt i = op->getInt();
		if (i<0) i = -i;
		return mkValueE(i, op->isExact());
	} else {
		ALUFloat f = op->getFloat();
		if (f<0) f = -f;
		return mkValueE(f, op->isExact());
	}
}

PValue AluFunc_pow(PValue op1, PValue op2)
{
	ASSERT_NOT_ELIDED(op1,1,base);
	ASSERT_NOT_ELIDED(op2,2,exponent);
	// x^0 = 1 exactly, if the exponent is an exact zero
	if (IS_EXACT_ZERO(op2)) {
		return mkValue(ALUInt(1));
	}
	if (counterType__Float==op1->getType() || counterType__Float==op2->getType()) {
		return mkValueE(std::pow(op1->getFloat(), op2->getFloat()), false);
	}
	if (counterType__Int==op1->getType() && counterType__Int==op2->getType()) {
		return mkValue(ALUInt(std::pow(op1->getInt(), op2->getInt())));
	}
	if (op1->isWholeNumber() && op2->isWholeNumber()) {
		return mkValue(ALUInt(std::pow(op1->getInt(), op2->getInt())));
	}
	return mkValueE(std::pow(op1->getFloat(), op2->getFloat()), false);
}

PValue AluFunc_sqrt(PValue op)
{
	ASSERT_NOT_ELIDED(op,1,square);

	ALUFloat f = op->getFloat();
	if (op->isWholeNumber()) {
		ALUFloat sq = std::sqrt(f);
		if (sq==std::floor(sq)) {
			return mkValueE(ALUInt(sq), true);
		}
	}

	return mkValueE(std::sqrt(f), false);
}

// Both of the following functions assume little-endian architecture
// The mainframe version and Solaris version will need some work...
static uint64_t binary2uint64(PValue op, unsigned char *pNumBits = nullptr)
{
	std::string str = op->getStr();
	uint64_t value = 0;

	switch (str.length()) {
	case 1: {
		value = ALUInt((unsigned char)(str[0]));
		if (pNumBits) *pNumBits = 1;
		break;
	}
	case 2: {
		uint16_t tmp;
		memcpy(&tmp, str.c_str(), sizeof(tmp));
		value = tmp;
		if (pNumBits) *pNumBits = 2;
		break;
	}
	case 3: {
		uint32_t tmp = 0;
		memcpy((char*)&tmp, str.c_str(), str.length());
		str = std::string((char*)&tmp, sizeof(tmp));
		/* intentional fall-through */
	}
	case 4: {
		uint32_t tmp;
		memcpy(&tmp, str.c_str(), sizeof(tmp));
		value = tmp;
		if (pNumBits) *pNumBits = 4;
		break;
	}
	case 5:
	case 6:
	case 7: {
		uint64_t tmp = 0;
		memcpy((char*)&tmp, str.c_str(), str.length());
		str = std::string((char*)&tmp, sizeof(tmp));
		/* intentional fall-through */
	}
	case 8: {
		uint64_t tmp;
		memcpy(&tmp, str.c_str(), sizeof(tmp));
		value = tmp;
		if (pNumBits) *pNumBits = 8;
		break;
	}
	default: {
		std::string err = "c2u/c2d: Invalid input length: " + std::to_string(str.length());
		MYTHROW(err);
	}
	}

	return value;
}

PValue AluFunc_c2u(PValue op)
{
	ASSERT_NOT_ELIDED(op,1,op);
	uint64_t value = binary2uint64(op);
	MYASSERT_WITH_MSG(value <= MAX_ALUInt, "c2u: Binary value exceeds limit");
	return mkValue(ALUInt(value));
}

PValue AluFunc_c2d(PValue op)
{
	ASSERT_NOT_ELIDED(op,1,op);
	unsigned char numBytes;
	uint64_t uvalue = binary2uint64(op, &numBytes);
	switch (numBytes) {
	case 1: {
		char *pvalue = (char*)(&uvalue);
		return mkValue(ALUInt(*pvalue));
	}
	case 2: {
		int16_t *pvalue = (int16_t*)(&uvalue);
		return mkValue(ALUInt(*pvalue));
	}
	case 4: {
		int32_t *pvalue = (int32_t*)(&uvalue);
		return mkValue(ALUInt(*pvalue));
	}
	case 8: {
		int64_t *pvalue = (int64_t*)(&uvalue);
		return mkValue(ALUInt(*pvalue));
	}
	default: {
		std::string err = "Invalid number of bytes: " + std::to_string(numBytes);
		MYTHROW(err);
	}
	}

	return nullptr;
}

PValue AluFunc_c2f(PValue op)
{
	ASSERT_NOT_ELIDED(op,1,op);
	std::string str = op->getStr();

	if (str.length() == sizeof(float)) {
		float f;
		memcpy(&f, str.c_str(), sizeof(float));
		return mkValue(ALUFloat(f));
	} else if (str.length() == sizeof(double)) {
		double d;
		memcpy(&d, str.c_str(), sizeof(double));
		return mkValue(ALUFloat(d));
	} else if (str.length() == sizeof(long double)) {
		long double ld;
		memcpy(&ld, str.c_str(), sizeof(long double));
		return mkValue(ALUFloat(ld));
	} else {
		std::string err = "c2f: Invalid floating point length: " + std::to_string(str.length()) +
				". Supported lengths: " + std::to_string(sizeof(float));
		if (sizeof(float) < sizeof(double)) {
			err += ", " + std::to_string(sizeof(double));
		}
		if (sizeof(double) < sizeof(long double)) {
			err += ", " + std::to_string(sizeof(long double));
		}
		MYTHROW(err);
	}
}



PValue AluFunc_frombin(PValue op)
{
	ASSERT_NOT_ELIDED(op,1,op);
	uint64_t value = binary2uint64(op);
	return mkValue(ALUInt(value));
}

PValue AluFunc_tobine(PValue op, PValue _bits)
{
	ASSERT_NOT_ELIDED(op,1,op);
	ASSERT_NOT_ELIDED(_bits,2,bits);
	if (!op->isWholeNumber()) {
		std::string err = "Out of range trying to convert " + op->getStr() + " to Int";
		MYTHROW(err);
	}
	ALUInt value = op->getInt();
	int    bits = int(_bits->getInt());
	switch (bits) {
	case 8:
	case 16:
	case 32:
	case 64:
		return mkValue2((char*)&value, bits/8);
	default: {
		std::string err = "Invalid bit length " + _bits->getStr();
		MYTHROW(err);
	}
	}
}

PValue AluFunc_tobin(PValue op)
{
	ASSERT_NOT_ELIDED(op,1,op);
	static PValue ppbit8 = std::make_shared<ALUValue>(ALUInt(8));
	static PValue ppbit16 = std::make_shared<ALUValue>(ALUInt(16));
	static PValue ppbit32 = std::make_shared<ALUValue>(ALUInt(32));
	static PValue ppbit64 = std::make_shared<ALUValue>(ALUInt(64));
	ALUInt value = op->getInt();

	if (0 == (value >> 8)) return AluFunc_tobine(op,ppbit8);
	if (0 == (value >> 16)) return AluFunc_tobine(op,ppbit16);
	if (0 == (value >> 32)) return AluFunc_tobine(op,ppbit32);
	return AluFunc_tobine(op,ppbit64);
}

PValue AluFunc_length(PValue op)
{
	ASSERT_NOT_ELIDED(op,1,op);
	auto s = op->getStr();
	if (UTF8_STRING_IS_ASCII(s))
		return mkValue(ALUInt(s.length()));
	return mkValue(ALUInt(utf8::charCount(s)));
}

PValue AluFunc_bytelength(PValue op)
{
	ASSERT_NOT_ELIDED(op,1,op);
	return mkValue(ALUInt(op->getStr().length()));
}

PValue AluFunc_first()
{
	bool isFirst = g_pStateQueryAgent->isRunIn();
	return mkValue(ALUInt(isFirst ? 1 : 0));
}

PValue AluFunc_number()
{
	return mkValue(g_pStateQueryAgent->getIterationCount());
}

PValue AluFunc_recno()
{
	return mkValue(g_pStateQueryAgent->getRecordCount());
}

PValue AluFunc_ctxrecno()
{
	return mkValue(g_pStateQueryAgent->getRecordCount() + g_pStateQueryAgent->getContextOffset());
}

PValue AluFunc_ctxoffset()
{
	return mkValue(g_pStateQueryAgent->getContextOffset());
}

PValue AluFunc_ctxoob(PValue pArg)
{
	if (nullptr == pArg) {
		return mkValue(ALUInt(Reader::isOOBRecord(g_pStateQueryAgent->currRecord()) ? 1 : 0));
	} else {
		return mkValue(ALUInt(isOOBValue(pArg) ? 1 : 0));
	}
}

PValue AluFunc_eof()
{
	bool isRunOut = g_pStateQueryAgent->isEOF();
	return mkValue(ALUInt(isRunOut ? 1 : 0));
}

PValue AluFunc_wordcount(PValue pStr, PValue pSep)
{
	ASSERT_ARG_OR_RECORD(pStr,1,string);

	if (!pStr && !pSep) {
		return mkValue(ALUInt(g_pStateQueryAgent->getWordCount()));
	}

	std::string sep;
	if (pSep && pSep->getStrSptr()->length() > 0) {
		sep = pSep->getStr();
	} else {
		sep = DEFAULT_WORDSEPARATOR;
	}

	PSpecString str;
	if (pStr) {
		str = pStr->getStrSptr();
	} else {
		str = g_pStateQueryAgent->currRecord();
	}

	ProcessingState ps;
	ps.setString(str);
	ps.alterWordSeparator(sep);

	return mkValue(ALUInt(ps.getWordCount()));
}

PValue AluFunc_fieldcount(PValue pStr, PValue pSep)
{
	ASSERT_ARG_OR_RECORD(pStr,1,string);

	if (!pStr && !pSep) {
		return mkValue(ALUInt(g_pStateQueryAgent->getFieldCount()));
	}

	std::string sep;
	if (pSep && pSep->getStrSptr()->length() > 0) {
		sep = pSep->getStr();
	} else {
		sep = DEFAULT_FIELDSEPARATOR;
	}

	PSpecString str;
	if (pStr) {
		str = pStr->getStrSptr();
	} else {
		str = g_pStateQueryAgent->currRecord();
	}

	ProcessingState ps;
	ps.setString(str);
	ps.alterFieldSeparator(sep);

	return mkValue(ALUInt(ps.getFieldCount()));
}

// Helper function
static PValue AluFunc_range(ALUInt start, ALUInt end)
{
	// If the current record is out-of-bounds, preserve that status
	if (Reader::isOOBRecord(g_pStateQueryAgent->currRecord())) {
		return g_pOOBValue;
	}
	PSpecString pRange = g_pStateQueryAgent->getFromTo(start, end);
	if (pRange) {
		PValue pRet = mkValue(pRange->data());
		return pRet;
	} else {
		return mkValue("");
	}
}

PValue AluFunc_record()
{
	return AluFunc_range(1,-1);
}

PValue AluFunc_outrec()
{
	if (!g_pOutputAgent) {
		return mkValue("");
	}
	PSpecString ps = g_pOutputAgent->outputRecord();
	return mkValue2(ps->data(), int(ps->length()));
}

PValue AluFunc_cfrecord()
{
	PSpecString ps = g_pStateQueryAgent->inputRecord();
	if (ps) {
		return mkValue(ps->data());
	} else {
		return mkValue("");
	}
}

PValue AluFunc_range(PValue pStart, PValue pEnd)
{
	ALUInt start = ARG_INT_WITH_DEFAULT(pStart,1);
	ALUInt end = ARG_INT_WITH_DEFAULT(pEnd, -1);
	return AluFunc_range(start, end);
}

PValue AluFunc_word(PValue pIdx)
{
	ASSERT_NOT_ELIDED(pIdx,1,index);
	ALUInt idx = pIdx->getInt();
	ALUInt start = g_pStateQueryAgent->getWordStart(idx);
	ALUInt end = g_pStateQueryAgent->getWordEnd(idx);
	return AluFunc_range(start, end);
}

PValue AluFunc_field(PValue pIdx)
{
	ASSERT_NOT_ELIDED(pIdx,1,index);
	ALUInt idx = pIdx->getInt();
	ALUInt start = g_pStateQueryAgent->getFieldStart(idx);
	ALUInt end = g_pStateQueryAgent->getFieldEnd(idx);
	return AluFunc_range(start, end);
}

PValue AluFunc_wordrange(PValue pStart, PValue pEnd)
{
	ALUInt startIdx = ARG_INT_WITH_DEFAULT(pStart, 1);
	ALUInt endIdx = ARG_INT_WITH_DEFAULT(pEnd, -1);
	ALUInt start = g_pStateQueryAgent->getWordStart(startIdx);
	ALUInt end = g_pStateQueryAgent->getWordEnd(endIdx);
	return AluFunc_range(start, end);
}

PValue AluFunc_fieldrange(PValue pStart, PValue pEnd)
{
	ALUInt startIdx = ARG_INT_WITH_DEFAULT(pStart, 1);
	ALUInt endIdx = ARG_INT_WITH_DEFAULT(pEnd, -1);
	ALUInt start = g_pStateQueryAgent->getFieldStart(startIdx);
	ALUInt end = g_pStateQueryAgent->getFieldEnd(endIdx);
	return AluFunc_range(start, end);
}

PValue AluFunc_fieldindex(PValue pIdx)
{
	ASSERT_NOT_ELIDED(pIdx,1,index);
	return mkValue(ALUInt(g_pStateQueryAgent->getFieldStart(pIdx->getInt())));
}

PValue AluFunc_fieldend(PValue pIdx)
{
	ASSERT_NOT_ELIDED(pIdx,1,index);
	return mkValue(ALUInt(g_pStateQueryAgent->getFieldEnd(pIdx->getInt())));
}

PValue AluFunc_fieldlength(PValue pIdx)
{
	ASSERT_NOT_ELIDED(pIdx,1,index);
	auto idx = pIdx->getInt();
	auto len = g_pStateQueryAgent->getFieldEnd(idx) - g_pStateQueryAgent->getFieldStart(idx) + 1;
	return mkValue(ALUInt(len));
}

PValue AluFunc_wordstart(PValue pIdx)
{
	ASSERT_NOT_ELIDED(pIdx,1,index);
	return mkValue(ALUInt(g_pStateQueryAgent->getWordStart(pIdx->getInt())));
}

PValue AluFunc_wordend(PValue pIdx)
{
	ASSERT_NOT_ELIDED(pIdx,1,index);
	return mkValue(ALUInt(g_pStateQueryAgent->getWordEnd(pIdx->getInt())));
}

PValue AluFunc_wordlen(PValue pIdx)
{
	ASSERT_NOT_ELIDED(pIdx,1,index);
	auto idx = pIdx->getInt();
	auto len = g_pStateQueryAgent->getWordEnd(idx) - g_pStateQueryAgent->getWordStart(idx) + 1;
	return mkValue(ALUInt(len));
}

PValue AluFunc_tf2mcs(PValue pTimeFormatted, PValue pFormat)
{
	ASSERT_NOT_ELIDED(pTimeFormatted,1,formatted_time);
	ASSERT_NOT_ELIDED(pFormat,2,format);
	int64_t tm = specTimeConvertFromPrintable(pTimeFormatted->getStr(), pFormat->getStr());
	return mkValue(ALUInt(tm));
}

PValue AluFunc_mcs2tf(PValue pValue, PValue pFormat)
{
	ASSERT_NOT_ELIDED(pValue,1,time_value);
	ASSERT_NOT_ELIDED(pFormat,2,format);
	int64_t microseconds = pValue->getInt();
	PSpecString printable = specTimeConvertToPrintable(microseconds, pFormat->getStr());
	PValue ret = mkValue2(printable->data(), int(printable->length()));
	return ret;
}

PValue AluFunc_tf2s(PValue pTimeFormatted, PValue pFormat)
{
	ASSERT_NOT_ELIDED(pTimeFormatted,1,formatted_time);
	ASSERT_NOT_ELIDED(pFormat,2,format);
	int64_t tm = specTimeConvertFromPrintable(pTimeFormatted->getStr(), pFormat->getStr());
        ALUFloat seconds = ALUFloat(tm/MICROSECONDS_PER_SECOND);
        ALUFloat microseconds = (ALUFloat)(tm%MICROSECONDS_PER_SECOND)/MICROSECONDS_PER_SECOND;
        return mkValue(ALUFloat(seconds+microseconds));
}

PValue AluFunc_s2tf(PValue pValue, PValue pFormat)
{
	ASSERT_NOT_ELIDED(pValue,1,time_value);
	ASSERT_NOT_ELIDED(pFormat,2,format);
        ALUFloat seconds = pValue->getFloat();
        int64_t microseconds = (int64_t)(seconds * MICROSECONDS_PER_SECOND);
        PSpecString printable = specTimeConvertToPrintable(microseconds, pFormat->getStr());
        PValue ret = mkValue2(printable->data(), int(printable->length()));
        return ret;
}

// Substring functions

// start must not be zero
template <class S>
static S substring_do(const S& str, ALUInt start, ALUInt length)
{
	ALUInt strLen = ALUInt(str.length());

	// handle start
	if (start > strLen) {
		return S();
	} else if (start < 0) {
		start += strLen + 1;
		if (start < 1) {
			return S();
		}
	}

	// handle length
	if (length < 0) {
		length += strLen + 1; // length=-1 means the length of the string
		if (length < 0) {
			return S();
		}
	}
	if (start + length - 1 > strLen) {
		length = strLen - start + 1;
	}

	// Finally:
	return str.substr(start-1,length);
}

static PValue AluFunc_substring_do(std::string* pStr, ALUInt start, ALUInt length)
{
	if (start==0) {    // invalid string index in specs
		return mkValue0();  // NaN
	}
	if (UTF8_STRING_NOT_ASCII(*pStr)) {
		return mkValue(utf8::fromGraphemes(substring_do(utf8::toGraphemes(*pStr), start, length)));
	}
	return mkValue(substring_do(*pStr, start, length));
}

// The substring of length len at the start, end or middle of str, padded with
// blanks if str is shorter. A negative len counts from the length of str.
enum class strAlign { left, right, center };

template <class S>
static S align_do(const S& str, ALUInt len, strAlign how)
{
	ALUInt bigLength = ALUInt(str.length());
	if (len < 0) len = len + bigLength + 1;
	if (len <= 0) return S();
	if (len > bigLength) {
		ALUInt padding = len - bigLength;
		ALUInt before = (how==strAlign::right) ? padding : (how==strAlign::center) ? padding / 2 : 0;
		return S(size_t(before), PAD_CHAR) + str + S(size_t(padding - before), PAD_CHAR);
	}
	ALUInt start = (how==strAlign::right) ? bigLength-len+1 : (how==strAlign::center) ? (bigLength - len) / 2 + 1 : 1;
	return substring_do(str, start, len);
}

static PValue AluFunc_align(PValue pBigString, PValue pLength, strAlign how)
{
	std::string* pBigStr = (pBigString) ? pBigString->getStrPtr() : g_pStateQueryAgent->currRecord().get();
	ALUInt len = pLength->getInt();
	if (UTF8_STRING_NOT_ASCII(*pBigStr)) {
		return mkValue(utf8::fromGraphemes(align_do(utf8::toGraphemes(*pBigStr), len, how)));
	}
	return mkValue(align_do(*pBigStr, len, how));
}

PValue AluFunc_substr(PValue pBigString, PValue pStart, PValue pLength)
{
	ASSERT_ARG_OR_RECORD(pBigString,1,str);
	// If no argument provided and current record is OOB, preserve OOB status
	if (!pBigString && Reader::isOOBRecord(g_pStateQueryAgent->currRecord())) {
		return g_pOOBValue;
	}
	std::string* pBigStr = (pBigString) ? pBigString->getStrPtr() : g_pStateQueryAgent->currRecord().get();
	ALUInt start = ARG_INT_WITH_DEFAULT(pStart,1);
	ALUInt length = ARG_INT_WITH_DEFAULT(pLength,-1);
	return AluFunc_substring_do(pBigStr, start, length);
}

static inline int unitWidth(char c)
{
	unsigned char u = (unsigned char)c;
	return (u < 0x20 || u == 0x7F) ? 0 : 1;
}

static inline int unitWidth(const std::string& g)
{
	return utf8::graphemeWidth(g);
}

// S is std::string for bytes, and utf8::GraphemeString for grapheme clusters
template <class S>
static ALUInt totalWidth(const S& str)
{
	ALUInt ret = 0;
	for (size_t i = 0; i < str.length(); i++) ret += unitWidth(str[i]);
	return ret;
}

static ALUInt stringColumns(const std::string& str)
{
	if (UTF8_STRING_IS_ASCII(str)) return totalWidth(str);
	return totalWidth(utf8::toGraphemes(str));
}

// The longest run of whole characters of str that starts at column start or later (the first one that
// starts at or after it) and takes at most length columns
template <class S>
static std::string substrWidth_do(const S& str, ALUInt start, ALUInt length)
{
	ALUInt strWidth = totalWidth(str);

	if (start < 0) {
		start += strWidth + 1;
		if (start < 1) return "";
	}
	if (start > strWidth) return "";

	if (length < 0) {
		length += strWidth + 1;   // length=-1 means the width of the string
		if (length < 0) return "";
	}
	if (0 == length) return "";

	size_t i = 0;
	ALUInt column = 0;   // the number of columns before character i
	while (i < str.length() && column + 1 < start) column += unitWidth(str[i++]);

	std::string ret;
	for (ALUInt used = 0; i < str.length(); i++) {
		int w = unitWidth(str[i]);
		if (used + w > length) break;
		ret += str[i];
		used += w;
	}
	return ret;
}

PValue AluFunc_utf8width(PValue pStr)
{
	ASSERT_NOT_ELIDED(pStr,1,s);
	return mkValue(stringColumns(pStr->getStr()));
}

PValue AluFunc_utf8substr(PValue pBigString, PValue pStart, PValue pLength)
{
	ASSERT_ARG_OR_RECORD(pBigString,1,str);
	// If no argument provided and current record is OOB, preserve OOB status
	if (!pBigString && Reader::isOOBRecord(g_pStateQueryAgent->currRecord())) {
		return g_pOOBValue;
	}
	std::string* pBigStr = (pBigString) ? pBigString->getStrPtr() : g_pStateQueryAgent->currRecord().get();
	ALUInt start = ARG_INT_WITH_DEFAULT(pStart,1);
	ALUInt length = ARG_INT_WITH_DEFAULT(pLength,-1);
	if (start==0) {    // invalid string index in specs
		return mkValue0();  // NaN
	}
	if (UTF8_STRING_IS_ASCII(*pBigStr)) return mkValue(substrWidth_do(*pBigStr, start, length));
	return mkValue(substrWidth_do(utf8::toGraphemes(*pBigStr), start, length));
}

PValue AluFunc_left(PValue pBigString, PValue pLength)
{
	ASSERT_NOT_ELIDED(pLength,2,length);
	ASSERT_ARG_OR_RECORD(pBigString,1,str);
	return AluFunc_align(pBigString, pLength, strAlign::left);
}

PValue AluFunc_right(PValue pBigString, PValue pLength)
{
	ASSERT_NOT_ELIDED(pLength,2,length);
	ASSERT_ARG_OR_RECORD(pBigString,1,str);
	return AluFunc_align(pBigString, pLength, strAlign::right);
}

PValue AluFunc_center(PValue pBigString, PValue pLength)
{
	ASSERT_NOT_ELIDED(pLength,2,length);
	ASSERT_ARG_OR_RECORD(pBigString,1,str);
	return AluFunc_align(pBigString, pLength, strAlign::center);
}

PValue AluFunc_centre(PValue pBigString, PValue pLength)
{
	return AluFunc_center(pBigString, pLength);
}

// The 1-based position of needle in haystack, searching from the 0-based
// offset from, or backwards from the end. Zero if not found.
template <class S>
static ALUInt find_do(const S& haystack, const S& needle, size_t from, bool bLast)
{
	size_t pos = bLast ? haystack.rfind(needle) : haystack.find(needle, from);
	return (S::npos == pos) ? 0 : ALUInt(pos+1);
}

static ALUInt strFind(const std::string& haystack, const std::string& needle, size_t from = 0, bool bLast = false)
{
	if (UTF8_STRINGS_NOT_ASCII2(haystack,needle)) {
		return find_do(utf8::toGraphemes(haystack), utf8::toGraphemes(needle), from, bLast);
	}
	return find_do(haystack, needle, from, bLast);
}

PValue AluFunc_pos(PValue _pNeedle, PValue _pHaystack)
{
	ASSERT_NOT_ELIDED(_pNeedle,1,needle);
	ASSERT_ARG_OR_RECORD(_pHaystack,2,haystack);
	std::string* pNeedle = _pNeedle->getStrPtr();
	std::string* pHaystack = (_pHaystack) ? _pHaystack->getStrPtr() : g_pStateQueryAgent->currRecord().get();
	return mkValue(strFind(*pHaystack, *pNeedle));
}

template <class S>
static S splus_do(const S& haystack, const S& needle, ALUInt offset, size_t count)
{
	size_t pos = haystack.find(needle);
	if (S::npos == pos) {
		return S();   // TBD - fail instead?
	}
	ALUInt start = ALUInt(pos) + offset;
	if (start < 0 || start >= ALUInt(haystack.length())) {
		return S();
	}
	return haystack.substr(size_t(start), count);
}

PValue AluFunc_splus(PValue _pNeedle, PValue _pOffset, PValue _pCount)
{
	ASSERT_NOT_ELIDED(_pNeedle,1,searchString);
	ASSERT_NOT_ELIDED(_pOffset,2,offset);
	size_t count = _pCount ? _pCount->getInt() : 1;
	
	std::string* pHaystack = g_pStateQueryAgent->currRecord().get();
	std::string* pNeedle = _pNeedle->getStrPtr();
	ALUInt offset = _pOffset->getInt();

	if (UTF8_STRINGS_NOT_ASCII2(*pHaystack, *pNeedle)) {
		return mkValue(utf8::fromGraphemes(splus_do(utf8::toGraphemes(*pHaystack), utf8::toGraphemes(*pNeedle), offset, count)));
	}
	return mkValue(splus_do(*pHaystack, *pNeedle, offset, count));
}

PValue AluFunc_wplus(PValue _pNeedle, PValue _pOffset, PValue _pCount)
{
	ASSERT_NOT_ELIDED(_pNeedle,1,searchString);
	ASSERT_NOT_ELIDED(_pOffset,2,offset);
	int count = _pCount ? int(_pCount->getInt()) : 1;
	
	auto wordCount = int(g_pStateQueryAgent->getWordCount());

	int idx;
	for (idx=1; idx<=wordCount; idx++) {
		auto start = g_pStateQueryAgent->getWordStart(idx);
		auto end = g_pStateQueryAgent->getWordEnd(idx);
		auto theWord = g_pStateQueryAgent->getFromTo(start,end);
		if (*theWord ==_pNeedle->getStr()) break;
	}

	if (idx > wordCount) {
		return mkValue("");
	}

	auto start = idx + _pOffset->getInt();
	if (start<1 || start>wordCount) {
		return mkValue("");
	}

	auto end = start + count - 1;
	if (end > wordCount) {
		end = wordCount;
	}

	auto startChar = g_pStateQueryAgent->getWordStart(start);
	auto endChar = g_pStateQueryAgent->getWordEnd(end);
	auto res = g_pStateQueryAgent->getFromTo(startChar, endChar);

	return mkValue(*res);
}

PValue AluFunc_fplus(PValue _pNeedle, PValue _pOffset, PValue _pCount)
{
	ASSERT_NOT_ELIDED(_pNeedle,1,searchString);
	ASSERT_NOT_ELIDED(_pOffset,2,offset);
	int count = _pCount ? int(_pCount->getInt()) : 1;
	
	auto fieldCount = int(g_pStateQueryAgent->getWordCount());

	int idx;
	for (idx=1; idx<=fieldCount; idx++) {
		auto start = g_pStateQueryAgent->getFieldStart(idx);
		auto end = g_pStateQueryAgent->getFieldEnd(idx);
		auto theField = g_pStateQueryAgent->getFromTo(start,end);
		if (*theField ==_pNeedle->getStr()) break;
	}

	if (idx > fieldCount) {
		return mkValue("");
	}
	
	auto start = idx + _pOffset->getInt();
	if (start<1 || start>fieldCount) {
		return mkValue("");
	}

	auto end = start + count - 1;
	if (end > fieldCount) {
		end = fieldCount;
	}

	auto startChar = g_pStateQueryAgent->getFieldStart(start);
	auto endChar = g_pStateQueryAgent->getFieldEnd(end);
	auto res = g_pStateQueryAgent->getFromTo(startChar, endChar);

	return mkValue(*res);
}

PValue AluFunc_lastpos(PValue _pNeedle, PValue _pHaystack)
{
	ASSERT_NOT_ELIDED(_pNeedle,1,needle);
	ASSERT_ARG_OR_RECORD(_pHaystack,2,haystack);
	std::string* pNeedle = _pNeedle->getStrPtr();
	std::string* pHaystack = (_pHaystack) ? _pHaystack->getStrPtr() : g_pStateQueryAgent->currRecord().get();
	return mkValue(strFind(*pHaystack, *pNeedle, 0, true));
}

PValue AluFunc_includes(PValue _pHaystack, PValue _pNeedle1, PValue _pNeedle2, PValue _pNeedle3, PValue _pNeedle4)
{
	ASSERT_NOT_ELIDED(_pNeedle1,2,needle);
	ASSERT_ARG_OR_RECORD(_pHaystack,1,haystack);
	std::string* pHaystack = (_pHaystack) ? _pHaystack->getStrPtr() : g_pStateQueryAgent->currRecord().get();

	if (g_bSupportUTF8) {
		if (0 != strFind(*pHaystack, _pNeedle1->getStr()))
			return mkValue(ALUInt(1));
		else if (_pNeedle2 && 0 != strFind(*pHaystack, _pNeedle2->getStr()))
			return mkValue(ALUInt(1));
		else if (_pNeedle3 && 0 != strFind(*pHaystack, _pNeedle3->getStr()))
			return mkValue(ALUInt(1));
		else if (_pNeedle4 && 0 != strFind(*pHaystack, _pNeedle4->getStr()))
			return mkValue(ALUInt(1));
		return mkValue(ALUInt(0));
	}

	if (std::string::npos != pHaystack->find(*_pNeedle1->getStrPtr())) {
		return mkValue(ALUInt(1));
	} else if (_pNeedle2 && (std::string::npos != pHaystack->find(*_pNeedle2->getStrPtr()))) {
		return mkValue(ALUInt(1));
	} else if (_pNeedle3 && (std::string::npos != pHaystack->find(*_pNeedle3->getStrPtr()))) {
		return mkValue(ALUInt(1));
	} else if (_pNeedle4 && (std::string::npos != pHaystack->find(*_pNeedle4->getStrPtr()))) {
		return mkValue(ALUInt(1));
	}

	return mkValue(ALUInt(0));
}

PValue AluFunc_includesall(PValue _pHaystack, PValue _pNeedle1, PValue _pNeedle2, PValue _pNeedle3, PValue _pNeedle4)
{
	ASSERT_NOT_ELIDED(_pNeedle1,2,needle);
	ASSERT_ARG_OR_RECORD(_pHaystack,1,haystack);
	std::string* pHaystack = (_pHaystack) ? _pHaystack->getStrPtr() : g_pStateQueryAgent->currRecord().get();

	if (g_bSupportUTF8) {
		if (0 == strFind(*pHaystack, _pNeedle1->getStr()))
			return mkValue(ALUInt(0));
		else if (_pNeedle2 && 0 == strFind(*pHaystack, _pNeedle2->getStr()))
			return mkValue(ALUInt(0));
		else if (_pNeedle3 && 0 == strFind(*pHaystack, _pNeedle3->getStr()))
			return mkValue(ALUInt(0));
		else if (_pNeedle4 && 0 == strFind(*pHaystack, _pNeedle4->getStr()))
			return mkValue(ALUInt(0));
		return mkValue(ALUInt(1));
	}

	if (std::string::npos == pHaystack->find(*_pNeedle1->getStrPtr())) {
		return mkValue(ALUInt(0));
	} else if (_pNeedle2 && (std::string::npos == pHaystack->find(*_pNeedle2->getStrPtr()))) {
		return mkValue(ALUInt(0));
	} else if (_pNeedle3 && (std::string::npos == pHaystack->find(*_pNeedle3->getStrPtr()))) {
		return mkValue(ALUInt(0));
	} else if (_pNeedle4 && (std::string::npos == pHaystack->find(*_pNeedle4->getStrPtr()))) {
		return mkValue(ALUInt(0));
	}

	return mkValue(ALUInt(1));
}

PValue AluFunc_rmatch(PValue _pHaystack, PValue _pExp, PValue _pFlags)
{
	ASSERT_NOT_ELIDED(_pExp,2,regExp);
	ASSERT_ARG_OR_RECORD(_pHaystack,1,haystack);
	std::string* pHaystack = (_pHaystack) ? _pHaystack->getStrPtr() : g_pStateQueryAgent->currRecord().get();

	if (_pFlags) {
		return mkValue(ALUInt(regexMatch(pHaystack, _pExp, _pFlags->getStrPtr())));
	}
	return mkValue(ALUInt(regexMatch(pHaystack, _pExp)));
}

PValue AluFunc_rsearch(PValue _pHaystack, PValue _pExp, PValue _pFlags)
{
	ASSERT_NOT_ELIDED(_pExp,2,regExp);
	ASSERT_ARG_OR_RECORD(_pHaystack,1,haystack);
	std::string* pHaystack = (_pHaystack) ? _pHaystack->getStrPtr() : g_pStateQueryAgent->currRecord().get();

	if (_pFlags) {
		return mkValue(ALUInt(regexSearch(pHaystack, _pExp, _pFlags->getStrPtr())));
	}
	return mkValue(ALUInt(regexSearch(pHaystack, _pExp)));
}

PValue AluFunc_rreplace(PValue _pHaystack, PValue _pExp, PValue _pFmt, PValue _pFlags)
{
	ASSERT_ARG_OR_RECORD(_pHaystack,1,haystack);	
	ASSERT_NOT_ELIDED(_pExp,2,regExp);
	ASSERT_NOT_ELIDED(_pFmt,3,format);

	std::string* pHaystack = (_pHaystack) ? _pHaystack->getStrPtr() : g_pStateQueryAgent->currRecord().get();
	std::string sFmt = _pFmt->getStr();

	if (_pFlags) {
		return mkValue(regexReplace(pHaystack, _pExp, sFmt, _pFlags->getStrPtr()));
	}
	return mkValue(regexReplace(pHaystack, _pExp, sFmt));
}

PValue AluFunc_conf(PValue _pKey, PValue _pDefault)
{
	ASSERT_NOT_ELIDED(_pKey,1,key);
	std::string key = _pKey->getStr();
	if (configSpecLiteralExists(key)) {
		return mkValue(configSpecLiteralGet(key));
	} else if (_pDefault) {
		return mkValue(*_pDefault);
	} else {
		return mkValue0();
	}
}

extern std::string conv_D2X(std::string& s);
PValue AluFunc_d2x(PValue _pDecValue)
{
	ASSERT_NOT_ELIDED(_pDecValue,1,decValue);
	std::string dec = _pDecValue->getStr();
	return mkValue(conv_D2X(dec));
}

extern std::string conv_X2D(std::string& s);
static ALUInt SZLL = ALUInt(2 * sizeof(long long int));
PValue AluFunc_x2d(PValue _pHexValue, PValue pLength)
{
	static std::string zeropad = "0000000000000000";
	static std::string ffffpad = "FFFFFFFFFFFFFFFF";
	ASSERT_NOT_ELIDED(_pHexValue,1,hexValue);
	auto hex = _pHexValue->getStr();
	ALUInt len = ARG_INT_WITH_DEFAULT(pLength, 0);

	if (len < 1) {
		return mkValue(conv_X2D(hex));
	}

	if (len > SZLL) len = SZLL;
	ALUInt hexLen = ALUInt(strLength(hex));
	if (len > hexLen) len = hexLen;

	if (hex.length()==0) return mkValue(ALUInt(0));

	MYASSERT(zeropad.length() >= size_t(SZLL));

	auto firstDigit = hex[0];
	if (firstDigit >= '0' && firstDigit <= '7') {
		hex = zeropad.substr(0,(SZLL-len)) + strSubstr(hex,0,len);
	} else {
		hex = ffffpad.substr(0,(SZLL-len)) + strSubstr(hex,0,len);
	}

	long long int value;
	try {
		try {
			unsigned long long int uvalue = std::stoull(hex, nullptr, 16);
			value = (long long int) uvalue;
		} catch (std::invalid_argument&) {
			CONVERSION_EXCEPTION(hex, "Hex", "Decimal");
		}
	} catch (std::out_of_range&) {
		CONVERSION_EXCEPTION_EX(hex, "Hex", "Decimal", "out of range")
	}

	return mkValue(ALUInt(value));
}

extern std::string conv_C2X(std::string& s);
PValue AluFunc_c2x(PValue _pCharValue)
{
	ASSERT_NOT_ELIDED(_pCharValue,1,charValue);
	std::string cv = _pCharValue->getStr();
	return mkValue(conv_C2X(cv));
}

std::string conv_X2CH(std::string& s);
PValue AluFunc_x2ch(PValue _pHexValue)
{
	ASSERT_NOT_ELIDED(_pHexValue,1,hexValue);
	std::string hex = _pHexValue->getStr();
	return mkValue(conv_X2CH(hex));
}

extern std::string conv_UCASE(std::string& s);
PValue AluFunc_ucase(PValue _pString)
{
	ASSERT_NOT_ELIDED(_pString,1,string);
	std::string st = _pString->getStr();
	return mkValue(conv_UCASE(st));
}

extern std::string conv_LCASE(std::string& s);
PValue AluFunc_lcase(PValue _pString)
{
	ASSERT_NOT_ELIDED(_pString,1,string);
	std::string st = _pString->getStr();
	return mkValue(conv_LCASE(st));
}

extern std::string conv_BSWAP(std::string& s);
PValue AluFunc_bswap(PValue _pString)
{
	ASSERT_NOT_ELIDED(_pString,1,string);
	std::string st = _pString->getStr();
	return mkValue(conv_BSWAP(st));
}

PValue AluFunc_break(PValue _pFieldIdentifier)
{
	ASSERT_NOT_ELIDED(_pFieldIdentifier,1,fieldIdentifier);
	char fId = (char)(_pFieldIdentifier->getInt());
	bool bIsBreakEstablished = g_pStateQueryAgent->breakEstablished(fId);
	return mkValue(ALUInt(bIsBreakEstablished ? 1 : 0));
}

PValue AluFunc_present(PValue _pFieldIdentifier)
{
	ASSERT_NOT_ELIDED(_pFieldIdentifier,1,fieldIdentifier);
	char fId = (char)(_pFieldIdentifier->getInt());
	bool bIsSet = g_pStateQueryAgent->fieldIdentifierIsSet(fId);
	return mkValue(ALUInt(bIsSet ? 1 : 0));
}

PValue AluFunc_sum(PValue _pFieldIdentifier)
{
	ASSERT_NOT_ELIDED(_pFieldIdentifier,1,fieldIdentifier);
	char fId = (char)(_pFieldIdentifier->getInt());
	PAluValueStats pVStats = g_pStateQueryAgent->valueStatistics(fId);
	MYASSERT_WITH_MSG(pVStats!=nullptr, "SUM requested for undefined field identifier")
	return pVStats->sum();
}

PValue AluFunc_min(PValue _pFieldIdentifier)
{
	ASSERT_NOT_ELIDED(_pFieldIdentifier,1,fieldIdentifier);
	char fId = (char)(_pFieldIdentifier->getInt());
	PAluValueStats pVStats = g_pStateQueryAgent->valueStatistics(fId);
	MYASSERT_WITH_MSG(pVStats!=nullptr, "MIN requested for undefined field identifier")
	return pVStats->_min();
}

PValue AluFunc_max(PValue _pFieldIdentifier)
{
	ASSERT_NOT_ELIDED(_pFieldIdentifier,1,fieldIdentifier);
	char fId = (char)(_pFieldIdentifier->getInt());
	PAluValueStats pVStats = g_pStateQueryAgent->valueStatistics(fId);
	MYASSERT_WITH_MSG(pVStats!=nullptr, "MAX requested for undefined field identifier")
	return pVStats->_max();
}

PValue AluFunc_average(PValue _pFieldIdentifier)
{
	ASSERT_NOT_ELIDED(_pFieldIdentifier,1,fieldIdentifier);
	char fId = (char)(_pFieldIdentifier->getInt());
	PAluValueStats pVStats = g_pStateQueryAgent->valueStatistics(fId);
	MYASSERT_WITH_MSG(pVStats!=nullptr, "AVERAGE requested for undefined field identifier")
	return pVStats->average();
}

PValue AluFunc_variance(PValue _pFieldIdentifier)
{
	ASSERT_NOT_ELIDED(_pFieldIdentifier,1,fieldIdentifier);
	char fId = (char)(_pFieldIdentifier->getInt());
	PAluValueStats pVStats = g_pStateQueryAgent->valueStatistics(fId);
	MYASSERT_WITH_MSG(pVStats!=nullptr, "VARIANCE requested for undefined field identifier")
	return pVStats->variance();
}

PValue AluFunc_stddev(PValue _pFieldIdentifier)
{
	ASSERT_NOT_ELIDED(_pFieldIdentifier,1,fieldIdentifier);
	char fId = (char)(_pFieldIdentifier->getInt());
	PAluValueStats pVStats = g_pStateQueryAgent->valueStatistics(fId);
	MYASSERT_WITH_MSG(pVStats!=nullptr, "STDDEV requested for undefined field identifier")
	return pVStats->stddev();
}

PValue AluFunc_stderrmean(PValue _pFieldIdentifier)
{
	ASSERT_NOT_ELIDED(_pFieldIdentifier,1,fieldIdentifier);
	char fId = (char)(_pFieldIdentifier->getInt());
	PAluValueStats pVStats = g_pStateQueryAgent->valueStatistics(fId);
	MYASSERT_WITH_MSG(pVStats!=nullptr, "STDERRMEAN requested for undefined field identifier")
	return pVStats->stderrmean();
}

PValue AluFunc_rand(PValue pLimit)
{
	if (pLimit) {
		if (pLimit->getInt() <= 0) {
			MYTHROW("rand limit must be a positive integer");
		}
		ALUInt res = AluRandGetIntUpTo(pLimit->getInt());
		return mkValue(res);
	} else {
		static ALUInt decimalLimit = 100000000000000000;
		ALUInt randomDecimal = AluRandGetIntUpTo(decimalLimit);
		std::ostringstream str;
		str << "0." << std::setw(17) << std::setfill('0') << randomDecimal;
		auto ret = mkValue(str.str());
		ret->setExact(false);
		return ret;
	}
}

PValue AluFunc_floor(PValue pX)
{
	ASSERT_NOT_ELIDED(pX,1,x);
	return mkValueE(ALUFloat(floor(pX->getFloat())), true);
}

PValue AluFunc_round(PValue pX, PValue pDecimals)
{
	ASSERT_NOT_ELIDED(pX,1,x);
	if (pDecimals) {
		if (pDecimals->getInt() < 0) {
			MYTHROW("'decimals' argument to round must not be negative");
		}
		ALUFloat scale = pow(((ALUFloat)(10.0)), pDecimals->getInt());
		return mkValueE(ALUFloat((round(scale * pX->getFloat())) / scale), false);
	} else {
		return mkValueE(ALUFloat(round(pX->getFloat())), true);
	}
}

PValue AluFunc_ceil(PValue pX)
{
	ASSERT_NOT_ELIDED(pX,1,x);
	return mkValueE(ALUFloat(ceil(pX->getFloat())), true);
}

PValue AluFunc_sin(PValue pX)
{
	ASSERT_NOT_ELIDED(pX,1,x);
	if (IS_EXACT_ZERO(pX)) return mkValue(ALUInt(0));
	return mkValueE(ALUFloat(sin(pX->getFloat())), false);
}

PValue AluFunc_cos(PValue pX)
{
	ASSERT_NOT_ELIDED(pX,1,x);
	if (IS_EXACT_ZERO(pX)) return mkValue(ALUInt(1));
	return mkValueE(ALUFloat(cos(pX->getFloat())), false);
}

PValue AluFunc_tan(PValue pX)
{
	ASSERT_NOT_ELIDED(pX,1,x);
	if (IS_EXACT_ZERO(pX)) return mkValue(ALUInt(0));
	return mkValueE(ALUFloat(tan(pX->getFloat())), false);
}

PValue AluFunc_arcsin(PValue pX)
{
	ASSERT_NOT_ELIDED(pX,1,x);
	if (IS_EXACT_ZERO(pX)) return mkValue(ALUInt(0));
	return mkValueE(ALUFloat(asin(pX->getFloat())), false);
}

PValue AluFunc_arccos(PValue pX)
{
	ASSERT_NOT_ELIDED(pX,1,x);
	if (IS_EXACT_VALUE(pX, 1)) return mkValue(ALUInt(0));
	return mkValueE(ALUFloat(acos(pX->getFloat())), false);
}

PValue AluFunc_arctan(PValue pX)
{
	ASSERT_NOT_ELIDED(pX,1,x);
	if (IS_EXACT_ZERO(pX)) return mkValue(ALUInt(0));
	return mkValueE(ALUFloat(atan(pX->getFloat())), false);
}

#if CPP_STD_LEVEL >= 20
static ALUFloat degrees_to_radians(std::numbers::pi_v<ALUFloat>/180.0);
static ALUFloat radians_to_degrees(ALUFloat(180)/std::numbers::pi_v<ALUFloat>);
#else
static ALUFloat degrees_to_radians = 0.0174532925199433;
static ALUFloat radians_to_degrees = 57.29577951308232;
#endif

PValue AluFunc_dsin(PValue pX)
{
	ASSERT_NOT_ELIDED(pX,1,x);
	if (pX->isExact() && pX->isWholeNumber() && (pX->getInt() % 90 == 0)) {
		static const ALUInt table[] = {0, 1, 0, -1};
		ALUInt r = ((pX->getInt() % 360) + 360) % 360;
		return mkValue(table[r / 90]);
	}
	return mkValueE(ALUFloat(sin(degrees_to_radians*pX->getFloat())), false);
}

PValue AluFunc_dcos(PValue pX)
{
	ASSERT_NOT_ELIDED(pX,1,x);
	if (pX->isExact() && pX->isWholeNumber() && (pX->getInt() % 90 == 0)) {
		static const ALUInt table[] = {1, 0, -1, 0};
		ALUInt r = ((pX->getInt() % 360) + 360) % 360;
		return mkValue(table[r / 90]);
	}
	return mkValueE(ALUFloat(cos(degrees_to_radians*pX->getFloat())), false);
}

PValue AluFunc_dtan(PValue pX)
{
	ASSERT_NOT_ELIDED(pX,1,x);
	if (pX->isExact() && pX->isWholeNumber() && (pX->getInt() % 180 == 0)) {
		return mkValue(ALUInt(0));
	}
	return mkValueE(ALUFloat(tan(degrees_to_radians*pX->getFloat())), false);
}

PValue AluFunc_arcdsin(PValue pX)
{
	ASSERT_NOT_ELIDED(pX,1,x);
	if (IS_EXACT_ZERO(pX))      return mkValue(ALUInt(0));
	if (IS_EXACT_VALUE(pX, 1))  return mkValue(ALUInt(90));
	if (IS_EXACT_VALUE(pX, -1)) return mkValue(ALUInt(-90));
	return mkValueE(ALUFloat(radians_to_degrees*asin(pX->getFloat())), false);
}

PValue AluFunc_arcdcos(PValue pX)
{
	ASSERT_NOT_ELIDED(pX,1,x);
	if (IS_EXACT_ZERO(pX))      return mkValue(ALUInt(90));
	if (IS_EXACT_VALUE(pX, 1))  return mkValue(ALUInt(0));
	if (IS_EXACT_VALUE(pX, -1)) return mkValue(ALUInt(180));
	return mkValueE(ALUFloat(radians_to_degrees*acos(pX->getFloat())), false);
}

PValue AluFunc_arcdtan(PValue pX)
{
	ASSERT_NOT_ELIDED(pX,1,x);
	if (IS_EXACT_ZERO(pX))      return mkValue(ALUInt(0));
	if (IS_EXACT_VALUE(pX, 1))  return mkValue(ALUInt(45));
	if (IS_EXACT_VALUE(pX, -1)) return mkValue(ALUInt(-45));
	return mkValueE(ALUFloat(radians_to_degrees*atan(pX->getFloat())), false);
}

#if CPP_STD_LEVEL >= 20
static ALUFloat e(std::numbers::e_v<ALUFloat>);
#else
static ALUFloat e(2.71828182845904523536028747135266249775724709369995);
#endif
PValue AluFunc_exp(PValue pX)
{
	ASSERT_NOT_ELIDED(pX,1,x);
	if (IS_EXACT_ZERO(pX)) return mkValue(ALUInt(1));
	return mkValueE(std::pow(e, pX->getFloat()), false);
}

PValue AluFunc_log(PValue pX, PValue pBase)
{
	ASSERT_NOT_ELIDED(pX,1,x);
	if (IS_EXACT_VALUE(pX, 1)) return mkValue(ALUInt(0));
	if (pBase && pX->isExact() && pBase->isExact()
		&& pX->isWholeNumber() && pBase->isWholeNumber()
		&& pX->getInt() == pBase->getInt()) {
		return mkValue(ALUInt(1));
	}
	ALUFloat res;
	if (pBase) {
		res = std::log(pX->getFloat()) / std::log(pBase->getFloat());
	} else {
		res = std::log(pX->getFloat());
	}
	return mkValueE(res, false);
}

PValue AluFunc_fact(PValue pX)
{
	ASSERT_NOT_ELIDED(pX,1,x);
	
	// For integer values between 0 and 20, use exact factorial computation
	if (pX->getType() == counterType__Int) {
		ALUInt x = pX->getInt();
		if (x >= 0 && x <= 20) {
			ALUInt i, res = 1;
			for (i = 2; i <= x; i++) {
				res *= i;
			}
			return mkValueE(res, pX->isExact());
		}
	}
	
	// For values > 20 or real numbers, use tgamma(x+1)
	ALUFloat x = pX->getFloat();
	ALUFloat result = std::tgamma(x + 1);
	return mkValueE(result, false);
}

PValue AluFunc_combinations(PValue pN, PValue pK)
{
	ASSERT_NOT_ELIDED(pN,1,n);
	ASSERT_NOT_ELIDED(pK,1,k);
	MYASSERT_WITH_MSG(pK->getInt() > 0, "combinations: k must be greater than zero");
	MYASSERT_WITH_MSG(pN->getInt() >= pK->getInt(), "combinations: k must be no greater than n");

	ALUInt i, res=1;

	for (i=pN->getInt() ; i > (pN->getInt()-pK->getInt()) ; i--) {
		res *= i;
	}

	ALUInt denominator=1;
	for (i=2; i <= pK->getInt(); i++) {
		denominator *= i; 
	}

	MYASSERT(0 == res % denominator);

	return mkValue(res / denominator);
}

PValue AluFunc_permutations(PValue pN, PValue pK)
{
	ASSERT_NOT_ELIDED(pN,1,n);
	ASSERT_NOT_ELIDED(pK,1,k);
	MYASSERT_WITH_MSG(pK->getInt() > 0, "permutations: k must be greater than zero");
	MYASSERT_WITH_MSG(pN->getInt() >= pK->getInt(), "permutations: k must be no greater than n");

	ALUInt i, res=1;

	for (i=pN->getInt() ; i > (pN->getInt()-pK->getInt()) ; i--) {
		res *= i;
	}

	return mkValue(res);
}

/*
 * FREQUENCY MAP - CLASS AND ALU FUNCTIONS
 */

static std::string quotedString(const std::string& s)
{
	std::string ret = "\"";
	for (auto& c : s) {
		switch (c) {
		case '"': ret += '"';  // double the double-quote
		// intentional fall-through
		default:
			ret += c;
		}
	}
	ret += '"';

	return ret;
}

static std::string convertToCsv(const std::string& s)
{
	/* if s contains neither a comma nor a double-quote nor a non-printable, just return s */
	bool bNeedsQuoting = false;
	for (auto& c : s) {
		if (c==',' || c=='"' || (c<' ' && c>0)) {
			bNeedsQuoting = true;
			break;
		}
	}

	if (!bNeedsQuoting) return s;

	/* OK, we need to quote this... */
	return quotedString(s);
}

std::string frequencyMap::key(const std::string& s)
{
	return g_bSupportUTF8 ? utf8::canonicalString(s) : s;
}

void frequencyMap::note(std::string& s)
{
	map[key(s)]++;
	counter++;
}

std::string frequencyMap::mostCommon()
{
	ALUInt max = 0;
	std::string ret = "";
	for (freqMapPair& kv : map) {
		if (kv.second > max) {
			ret = kv.first;
			max = kv.second;
		}
	}
	return ret;
}

std::string frequencyMap::leastCommon()
{
	ALUInt min = 0;
	std::string ret = "";
	for (freqMapPair& kv : map) {
		if ((min == 0) || (kv.second < min)) {
			ret = kv.first;
			if (kv.second == 1) { // it doesn't get any rarer that this
				return ret;
			}
			min = kv.second;
		}
	}
	return ret;
}

std::string frequencyMap::dump(fmap_format f, fmap_sortOrder o, bool includePercentage)
{
	typedef std::function<bool(freqMapPair, freqMapPair)> Comparator;

	Comparator compFunctor;
	switch (o) {
	case fmap_sortOrder__byStringAscending:
		compFunctor = [](freqMapPair e1, freqMapPair e2) {
			return smartStrCompare(e1.first, e2.first) < 0;
		};
		break;
	case fmap_sortOrder__byStringDescending:
		compFunctor = [](freqMapPair e1, freqMapPair e2) {
			return smartStrCompare(e1.first, e2.first) > 0;
		};
		break;
	case fmap_sortOrder__byCountAscending:
		compFunctor = [](freqMapPair e1, freqMapPair e2) {
			return (e1.second == e2.second)
					? smartStrCompare(e1.first, e2.first) < 0
					: e1.second < e2.second;
		};
		break;
	case fmap_sortOrder__byCountDescending:
		compFunctor = [](freqMapPair e1, freqMapPair e2) {
			return (e1.second == e2.second)
					? smartStrCompare(e1.first, e2.first) > 0
					: e1.second > e2.second;
		};
		break;
	}

	std::set<freqMapPair, Comparator> setOfFreqs(map.begin(), map.end(), compFunctor);

	// Keys are measured in terminal columns in UTF8 mode, and in bytes otherwise
	auto keyWidth = [](const std::string& key) {
		return g_bSupportUTF8 ? int(stringColumns(key)) : int(key.size());
	};
	auto padKey = [&](std::ostringstream& os, const std::string& key, int w) {
		os << key << std::string(size_t(std::max(0, w - keyWidth(key))), ' ');
	};

	int width = 0;
	ALUInt maxFreq = 0;
	ALUInt sumFreq = 0;
	for (auto& kv : setOfFreqs) {
		if (keyWidth(kv.first) > width) {
			width = keyWidth(kv.first);
		}
		if (kv.second > maxFreq) {
			maxFreq = kv.second;
		}
		sumFreq += kv.second;
	}

	int freqWidth = int(std::to_string(maxFreq).size());

	if ((f > fmap_format__textualJustified) && (f < fmap_format__textualJustifiedLines)) {
		width = int(f);
	}

	// Handle empty dataset
	if (0 == counter) {
		static std::string varname("EmptyFrequencyMapMessage");

		if (configSpecLiteralExists(varname)) {
			return configSpecLiteralGet(varname);
		} else {
			return std::string();
		}
	}

	std::ostringstream oss;

	// preamble

	if (fmap_format__textualJustifiedLines == f) {
		oss << "+" << std::setw(width+3) << std::setfill('-') << "+"
				<< std::setw(freqWidth+3) << std::setfill('-') << "+";
		if (includePercentage) oss << "--------+";
		oss << '\n';
	} else if (fmap_format__json == f) {
		oss << "\"frequencyMap\": {\n\t\"Entries\": [\n";
	}

	for (auto& kv : setOfFreqs) {
		if (fmap_format__textualJustifiedLines > f) {
			padKey(oss, kv.first, width);
			oss << std::setw(freqWidth+1) << std::setfill(' ') << std::right << kv.second;
			if (includePercentage) {
				oss << std::fixed << std::setw(7) << std::setprecision(2) << ALUFloat(kv.second) * 100.0 / ALUFloat(sumFreq) << "%";
			}
		}
		else if (fmap_format__textualJustifiedLines == f) {
			oss << "| ";
			padKey(oss, kv.first, width);
			oss << " | " << std::setw(freqWidth) << std::setfill(' ') << std::right << kv.second << " |";
			if (includePercentage) {
				oss << std::fixed <<std::setw(6) << std::setprecision(2) <<
						ALUFloat(kv.second) * 100.0 / ALUFloat(sumFreq) << "% |";
			}
		} else if (fmap_format__csv == f) {
			oss << convertToCsv(kv.first) << "," << kv.second;
			if (includePercentage) oss << "." << std::fixed << std::setprecision(6) << ALUFloat(kv.second) / ALUFloat(sumFreq);
		} else if (fmap_format__json == f) {
			oss << "\t\t{ \"Key\":" << quotedString(kv.first) << ", \"Samples\":\"" << kv.second << "\"";
			if (includePercentage) oss << ", \"fraction\":\"" << std::fixed << std::setprecision(6) << ALUFloat(kv.second) / ALUFloat(sumFreq) << "\"";
			oss << " }";
		} else {
			MYASSERT ("Invalid format.");
		}

		oss << '\n';
	}

	// postamble

	if (fmap_format__textualJustifiedLines == f) {
		oss << "+" << std::setw(width+3) << std::setfill('-') << "+"
				<< std::setw(freqWidth+3) << std::setfill('-') << "+";
		if (includePercentage) oss << "--------+";
		oss << '\n';
	} else if (fmap_format__json == f) {
		oss << "\t]\n}\n";
	}

	return oss.str();
}


PValue AluFunc_fmap_nelem(PValue _pFieldIdentifier)
{
	ASSERT_NOT_ELIDED(_pFieldIdentifier,1,fieldIdentifier);
	char fId = (char)(_pFieldIdentifier->getInt());
	PFrequencyMap pfMap = g_pStateQueryAgent->getFrequencyMap(fId);
	return mkValue(pfMap->nelem());
}

PValue AluFunc_fmap_nsamples(PValue _pFieldIdentifier)
{
	ASSERT_NOT_ELIDED(_pFieldIdentifier,1,fieldIdentifier);
	char fId = (char)(_pFieldIdentifier->getInt());
	PFrequencyMap pfMap = g_pStateQueryAgent->getFrequencyMap(fId);
	return mkValue(pfMap->count());
}

PValue AluFunc_fmap_count(PValue _pFieldIdentifier, PValue pVal)
{
	ASSERT_NOT_ELIDED(_pFieldIdentifier,1,fieldIdentifier);
	ASSERT_NOT_ELIDED(pVal,2,s);
	char fId = (char)(_pFieldIdentifier->getInt());
	PFrequencyMap pfMap = g_pStateQueryAgent->getFrequencyMap(fId);
	std::string s = pVal->getStr();
	return mkValue((*pfMap)[s]);
}

PValue AluFunc_fmap_frac(PValue _pFieldIdentifier, PValue pVal)
{
	ASSERT_NOT_ELIDED(_pFieldIdentifier,1,fieldIdentifier);
	ASSERT_NOT_ELIDED(pVal,2,s);
	char fId = (char)(_pFieldIdentifier->getInt());
	PFrequencyMap pfMap = g_pStateQueryAgent->getFrequencyMap(fId);
	std::string s = pVal->getStr();
	ALUFloat frac = ALUFloat((*pfMap)[s]) / ALUFloat(pfMap->count());
	return mkValueE(frac, false);
}

PValue AluFunc_fmap_pct(PValue _pFieldIdentifier, PValue pVal)
{
	ASSERT_NOT_ELIDED(_pFieldIdentifier,1,fieldIdentifier);
	ASSERT_NOT_ELIDED(pVal,2,s);
	char fId = (char)(_pFieldIdentifier->getInt());
	PFrequencyMap pfMap = g_pStateQueryAgent->getFrequencyMap(fId);
	std::string s = pVal->getStr();
	ALUFloat frac = ALUFloat((*pfMap)[s]) / ALUFloat(pfMap->count());
	return mkValueE(PERCENTS * frac, false);
}

PValue AluFunc_fmap_common(PValue _pFieldIdentifier)
{
	ASSERT_NOT_ELIDED(_pFieldIdentifier,1,fieldIdentifier);
	char fId = (char)(_pFieldIdentifier->getInt());
	PFrequencyMap pfMap = g_pStateQueryAgent->getFrequencyMap(fId);
	return mkValue(pfMap->mostCommon());
}

PValue AluFunc_fmap_rare(PValue _pFieldIdentifier)
{
	ASSERT_NOT_ELIDED(_pFieldIdentifier,1,fieldIdentifier);
	char fId = (char)(_pFieldIdentifier->getInt());
	PFrequencyMap pfMap = g_pStateQueryAgent->getFrequencyMap(fId);
	return mkValue(pfMap->leastCommon());
}

PValue AluFunc_fmap_sample(PValue _pFieldIdentifier, PValue pVal)
{
	ASSERT_NOT_ELIDED(_pFieldIdentifier,1,fieldIdentifier);
	ASSERT_NOT_ELIDED(pVal,2,s);
	char fId = (char)(_pFieldIdentifier->getInt());
	PFrequencyMap pfMap = g_pStateQueryAgent->getFrequencyMap(fId);
	std::string s = pVal->getStr();
	pfMap->note(s);
	return mkValue((*pfMap)[s]);
}

PValue AluFunc_fmap_dump(PValue _pFieldIdentifier, PValue pFormat, PValue pOrder, PValue pPct)
{
	ASSERT_NOT_ELIDED(_pFieldIdentifier,1,fieldIdentifier);
	std::string s;
	char fId = (char)(_pFieldIdentifier->getInt());
	PFrequencyMap pfMap = g_pStateQueryAgent->getFrequencyMap(fId);

	fmap_format f;
	s = ARG_STR_WITH_DEFAULT(pFormat, "txt");
	if (s=="" || s=="txt" || s=="0") f = fmap_format__textualJustified;
	else if (s=="lin") f = fmap_format__textualJustifiedLines;
	else if (s=="csv") f = fmap_format__csv;
	else if (s=="json") f = fmap_format__json;
	else if (counterType__Int == pFormat->getDivinedType()) {
		f = (fmap_format(pFormat->getInt()));
	}
	else {
		std::string err = "Invalid frequency map dump format: " + s;
		MYTHROW(err);
	}

	fmap_sortOrder o;
	s = ARG_STR_WITH_DEFAULT(pOrder,"sa");
	if (s=="" || s=="s" || s=="sa") o = fmap_sortOrder__byStringAscending;
	else if (s=="sd") o = fmap_sortOrder__byStringDescending;
	else if (s=="c" || s=="ca") o = fmap_sortOrder__byCountAscending;
	else if (s=="cd") o = fmap_sortOrder__byCountDescending;
	else {
		std::string err = "Invalid frequency map sort order: " + s;
		MYTHROW(err);
	}

	bool includePercentage = pPct ? pPct->getBool() : false;

	return mkValue(pfMap->dump(f, o, includePercentage));
}


PValue AluFunc_string(PValue pX)
{
	ASSERT_NOT_ELIDED(pX,1,x);
	return mkValue(pX->getStr());
}

PValue AluFunc_substitute(PValue pSrc, PValue pSearchString, PValue pSubstitute, PValue pMax)
{
	ASSERT_NOT_ELIDED(pSrc,1,haystack);
	ASSERT_NOT_ELIDED(pSearchString,2,needle);
	ASSERT_NOT_ELIDED(pSubstitute,3,subst);
	std::string res = pSrc->getStr();
	ALUInt count = (ARG_STR_WITH_DEFAULT(pMax,"") == "U") ? MAX_ALUInt : ARG_INT_WITH_DEFAULT(pMax,1);

	size_t findRet = 0;

	if (0 == pSearchString->getStr().length()) {
		MYTHROW("substitute: Search string must not be empty");
	}

	if (UTF8_STRINGS_NOT_ASCII3(res, pSearchString->getStr(), pSubstitute->getStr())) {
		utf8::GraphemeString gRes = utf8::toGraphemes(res);
		const utf8::GraphemeString gSearch = utf8::toGraphemes(pSearchString->getStr());
		const utf8::GraphemeString gSubst = utf8::toGraphemes(pSubstitute->getStr());
		while (count > 0) {
			findRet = gRes.find(gSearch, findRet);
			if (findRet == utf8::GraphemeString::npos) break;

			gRes = gRes.substr(0,findRet) + gSubst + gRes.substr(findRet + gSearch.length());

			count--;
		}
		return mkValue(utf8::fromGraphemes(gRes));
	}

	while (count > 0) {
		findRet = res.find(pSearchString->getStr(), findRet);
		if (findRet == std::string::npos) break;

		res = res.substr(0,findRet) + pSubstitute->getStr() +
				res.substr(findRet + pSearchString->getStr().length());

		count--;
	}

	return mkValue(res);
}

PValue AluFunc_sfield(PValue pStr, PValue pCount, PValue pSep)
{
	ASSERT_NOT_ELIDED(pStr,1,str);
	ASSERT_NOT_ELIDED(pCount,2,count);
	std::string str = pStr->getStr();
	ALUInt count = pCount->getInt();
	char sep;
	if (pSep && pSep->getStrPtr()->length() > 0) {
		sep = pSep->getStr()[0];
	} else {
		sep = DEFAULT_FIELDSEPARATOR_C;
	}

	if (0 == count) {
		MYTHROW("sfield: Called with count equal to zero");
	}

	if (UTF8_STRING_NOT_ASCII(str)) {
		std::string sepStr = (pSep && pSep->getStrPtr()->length() > 0) ? pSep->getStr() : std::string(1, DEFAULT_FIELDSEPARATOR_C);
		utf8::GraphemeString gSep = utf8::toGraphemes(sepStr);
		MYASSERT_WITH_MSG(1 == gSep.length(), "sfield: Separator must be a single character");
		const std::string canonSep = utf8::canonicalGrapheme(gSep[0]);
		std::vector<std::string> fields(1);
		for (const std::string& g : utf8::toGraphemes(str)) {
			if (utf8::canonicalGrapheme(g) == canonSep) fields.emplace_back();
			else fields.back() += g;
		}
		size_t n = fields.size();
		size_t want = (count > 0) ? size_t(count) : size_t(-count);
		if (want > n) return mkValue("");
		return mkValue(fields[(count > 0) ? want-1 : n-want]);
	}
	MYASSERT_WITH_MSG(!(g_bSupportUTF8 && pSep && !utf8::isAscii(pSep->getStr())),
			"sfield: Separator must be ASCII when the string is ASCII");

	// The following ensures that the string is not zero-length for the rest of the code
	// which does make that assumption
	if (0 == str.length()) {
		return mkValue("");
	}


	if (count > 0) {
		char* pc = (char*)(str.c_str());
		while ((count > 1) && (*pc != '\0')) {
			while ((*pc!='\0') && (*pc!=sep)) pc++;
			if (*pc==sep) {
				count--;
				pc++;
			}
		}
		if (count > 1 || *pc=='\0') {
			return mkValue("");
		} else {
			char *pEnd = pc;
			while ((*pEnd!='\0') && (*pEnd!=sep)) pEnd++;
			return mkValue2(pc, int(pEnd-pc));
		}
	}
	else {
		char *pStart = (char*)(str.c_str());
		char* pc = pStart + str.length();
		pc--; // that's where the non-zero-length assumption comes in
		while ((count < -1) && (pc > pStart)) {
			while ((pc>pStart) && (*pc!=sep)) pc--;
			if (*pc==sep) {
				count++;
				if (pc > pStart) pc--;
			}
		}
		if (count < -1 || pc<=pStart) {
			return mkValue("");
		} else {
			char *pBegin = pc;
			while ((pBegin>pStart) && (*pBegin!=sep)) pBegin--;
			return mkValue2(pBegin+1, int(pc-pBegin));
		}
	}
}

PValue AluFunc_lvalue(PValue pStr, PValue pSep)
{
	ASSERT_NOT_ELIDED(pStr,1,str);
	PValue pRes;
	static PValue pCount = std::make_shared<ALUValue>(ALUInt(1));
	static PValue pDefaultSep = std::make_shared<ALUValue>("=");

	if (pSep) {
		pRes = AluFunc_sfield(pStr,pCount,pSep);
	} else {
		pRes = AluFunc_sfield(pStr,pCount,pDefaultSep);
	}

	return AluFunc_strip(pRes, nullptr, nullptr);
}

PValue AluFunc_rvalue(PValue pStr, PValue pSep)
{
	ASSERT_NOT_ELIDED(pStr,1,str);
	PValue pRes;
	static PValue pCount = std::make_shared<ALUValue>(ALUInt(2));
	static PValue pDefaultSep = std::make_shared<ALUValue>("=");

	if (pSep) {
		pRes = AluFunc_sfield(pStr,pCount,pSep);
	} else {
		pRes = AluFunc_sfield(pStr,pCount,pDefaultSep);
	}

	return AluFunc_strip(pRes, nullptr, nullptr);
}

PValue AluFunc_sword(PValue pStr, PValue pCount, PValue pSep)
{
	ASSERT_NOT_ELIDED(pStr,1,str);
	ASSERT_NOT_ELIDED(pCount,2,count);
	std::string str = pStr->getStr();
	ALUInt count = pCount->getInt();
	char sep;
	if (pSep && pSep->getStrPtr()->length() > 0) {
		sep = pSep->getStr()[0];
	} else {
		sep = DEFAULT_WORDSEPARATOR_C;
	}

	if (0 == count) {
		MYTHROW("sword: Called with count equal to zero");
	}

	if (UTF8_STRING_NOT_ASCII(str)) {
		std::string sepStr = (pSep && pSep->getStrPtr()->length() > 0) ? pSep->getStr() : std::string(1, DEFAULT_WORDSEPARATOR_C);
		utf8::GraphemeString gSep = utf8::toGraphemes(sepStr);
		MYASSERT_WITH_MSG(1 == gSep.length(), "sword: Separator must be a single character");
		const std::string canonSep = utf8::canonicalGrapheme(gSep[0]);
		std::vector<std::string> words;
		bool inWord = false;
		for (const std::string& g : utf8::toGraphemes(str)) {
			if (utf8::canonicalGrapheme(g) == canonSep) inWord = false;
			else {
				if (!inWord) words.emplace_back();
				words.back() += g;
				inWord = true;
			}
		}
		size_t n = words.size();
		size_t want = (count > 0) ? size_t(count) : size_t(-count);
		if (want > n) return mkValue("");
		return mkValue(words[(count > 0) ? want-1 : n-want]);
	}
	MYASSERT_WITH_MSG(!(g_bSupportUTF8 && pSep && !utf8::isAscii(pSep->getStr())),
			"sword: Separator must be ASCII when the string is ASCII");

	// The following ensures that the string is not zero-length for the rest of the code
	// which does make that assumption
	if (0 == str.length()) {
		return mkValue("");
	}


	if (count > 0) {
		char* pc = (char*)(str.c_str());
		while (sep==*pc) pc++;  // The first word may start after 1 or more seps. Not so in sfield
		while ((count > 1) && (*pc != '\0')) {
			while ((*pc!='\0') && (*pc!=sep)) pc++;
			if (sep==*pc) {
				count--;
				while (sep==*pc) pc++;
			}
		}
		if (count > 1 || *pc=='\0') {
			return mkValue("");
		} else {
			char *pEnd = pc;
			while ((*pEnd!='\0') && (*pEnd!=sep)) pEnd++;
			return mkValue2(pc, int(pEnd-pc));
		}
	}
	else {
		char *pStart = (char*)(str.c_str());
		char* pc = pStart + str.length();
		pc--; // that's where the non-zero-length assumption comes in
		while (pc > pStart && sep==*pc) pc--;  // The last word may be followed by word separators
		if (sep==*pc) {
			return mkValue("");  // entire string is separators
		}
		while ((count < -1) && (pc > pStart)) {
			while ((pc>pStart) && (*pc!=sep)) pc--;
			if (sep==*pc) {
				count++;
				while (pc > pStart && sep==*pc) pc--;
			}
		}
		if (count < -1 || pc<=pStart) {
			return mkValue("");
		} else {
			char *pBegin = pc;
			while ((pBegin>pStart) && (*pBegin!=sep)) pBegin--;
			return mkValue2(pBegin+1, int(pc-pBegin));
		}
	}
}

/* REXX Functions */

// Grapheme-wise prefix test. Assumes the strings are non-ASCII (it also works on ASCII).
static PValue AluFunc_abbrev_do(const std::string& sBig, const std::string& sLittle)
{
	const utf8::GraphemeString gBig = utf8::toGraphemes(sBig);
	const utf8::GraphemeString gLittle = utf8::toGraphemes(sLittle);
	if (gBig.length() < gLittle.length()) return mkValue(ALUInt(0));
	for (size_t i = 0; i < gLittle.length(); i++) {
		if (utf8::canonicalGrapheme(gBig[i]) != utf8::canonicalGrapheme(gLittle[i])) return mkValue(ALUInt(0));
	}
	return mkValue(ALUInt(1));
}

PValue AluFunc_abbrev(PValue pInformation, PValue pInfo, PValue pLen)
{
	ASSERT_NOT_ELIDED(pInformation,1,information);
	ASSERT_NOT_ELIDED(pInfo,2,info);
	ALUInt len = ARG_INT_WITH_DEFAULT(pLen, uint32_t(std::string::npos));
	if (len <= 0) {
		std::string err = "abbrev: Got non-positive length: " + std::to_string(len);
		MYTHROW(err);
	}

	std::string sBig = pInformation->getStr();
	std::string sLittle = pLen ? strSubstr(pInfo->getStr(), 0, size_t(len)) : pInfo->getStr();

	if (UTF8_STRINGS_NOT_ASCII2(sBig, sLittle)) {
		return AluFunc_abbrev_do(sBig, sLittle);
	}
	
#if CPP_STD_LEVEL >= 20
	return mkValue(ALUInt(sBig.starts_with(sLittle)));
#else
	if (sBig.length() >= sLittle.length()) {
		if (sLittle == sBig.substr(0,sLittle.length())) {
			return mkValue(ALUInt(1));
		}
	}

	return mkValue(ALUInt(0));
#endif
}

PValue AluFunc_bitand(PValue pS1, PValue pS2)
{
	ASSERT_NOT_ELIDED(pS1,1,s1);
	ASSERT_NOT_ELIDED(pS2,2,s2);
	std::string s1 = pS1->getStr();
	std::string s2 = pS2->getStr();

	size_t minlen = (s1.length() > s2.length()) ? s2.length() : s1.length();

	std::vector<unsigned char> buff(minlen);

	const unsigned char *pc1 = reinterpret_cast<const unsigned char*>(s1.c_str());
	const unsigned char *pc2 = reinterpret_cast<const unsigned char*>(s2.c_str());

	for (size_t i = 0 ; i < minlen ; i++) {
		buff[i] = pc1[i] & pc2[i];
	}

	PValue pRet = mkValue2(reinterpret_cast<const char*>(buff.data()), int(minlen));

	return pRet;
}

PValue AluFunc_bitor(PValue pS1, PValue pS2)
{
	ASSERT_NOT_ELIDED(pS1,1,s1);
	ASSERT_NOT_ELIDED(pS2,2,s2);
	std::string s1 = pS1->getStr();
	std::string s2 = pS2->getStr();

	size_t minlen = (s1.length() > s2.length()) ? s2.length() : s1.length();

	std::vector<unsigned char> buff(minlen);

	const unsigned char *pc1 = reinterpret_cast<const unsigned char*>(s1.c_str());
	const unsigned char *pc2 = reinterpret_cast<const unsigned char*>(s2.c_str());

	for (size_t i = 0 ; i < minlen ; i++) {
		buff[i] = pc1[i] | pc2[i];
	}

	PValue pRet = mkValue2(reinterpret_cast<const char*>(buff.data()), int(minlen));

	return pRet;
}

PValue AluFunc_bitxor(PValue pS1, PValue pS2)
{
	ASSERT_NOT_ELIDED(pS1,1,s1);
	ASSERT_NOT_ELIDED(pS2,2,s2);
	std::string s1 = pS1->getStr();
	std::string s2 = pS2->getStr();

	size_t minlen = (s1.length() > s2.length()) ? s2.length() : s1.length();

	std::vector<unsigned char> buff(minlen);

	const unsigned char *pc1 = reinterpret_cast<const unsigned char*>(s1.c_str());
	const unsigned char *pc2 = reinterpret_cast<const unsigned char*>(s2.c_str());

	for (size_t i = 0 ; i < minlen ; i++) {
		buff[i] = pc1[i] ^ pc2[i];
	}

	PValue pRet = mkValue2(reinterpret_cast<const char*>(buff.data()), int(minlen));

	return pRet;
}

static ALUInt compare_do_ascii(const std::string& s1, const std::string& s2, char pad)
{
	auto s1Len = s1.length();
	auto s2Len = s2.length();

	auto maxLen = std::max(s1Len, s2Len);

	for (size_t l = 0 ; l < maxLen ; l++) {
		auto c1 = (l < s1Len) ? s1[l] : pad;
		auto c2 = (l < s2Len) ? s2[l] : pad;

		if (c1 != c2) {
			return ALUInt(l)+1;
		}
	}

	MYASSERT_WITH_MSG(s1Len!=s2Len, "compare/comparep: different character was not found");

	// The padding made them equal
	return 0;
}

static ALUInt compare_do_unicode(const utf8::GraphemeString& s1, const utf8::GraphemeString& s2, typename utf8::GraphemeString::value_type pad)
{
	auto s1Len = s1.length();
	auto s2Len = s2.length();

	auto maxLen = std::max(s1Len, s2Len);

	for (size_t l = 0 ; l < maxLen ; l++) {
		auto c1 = (l < s1Len) ? s1[l] : pad;
		auto c2 = (l < s2Len) ? s2[l] : pad;

		if (utf8::canonicalGrapheme(c1) != utf8::canonicalGrapheme(c2)) {
			return ALUInt(l)+1;
		}
	}

	// The padding made them equal
	return 0;
}

static PValue AluFunc_compare_do(PValue pS1, PValue pS2, const std::string& pad)
{
	auto s1 = pS1->getStr();
	auto s2 = pS2->getStr();
	if (s1 == s2) {
		return mkValue(ALUInt(0));
	}
	if (UTF8_STRINGS_NOT_ASCII3(s1,s2,pad)) {
		return mkValue(compare_do_unicode(utf8::toGraphemes(s1), utf8::toGraphemes(s2), utf8::toGraphemes(pad)[0]));
	}
	return mkValue(compare_do_ascii(s1, s2, pad[0]));
}

PValue AluFunc_compare(PValue pS1, PValue pS2, PValue pPad)
{
	ASSERT_NOT_ELIDED(pS1,1,s1);
	ASSERT_NOT_ELIDED(pS2,2,s2);

	ARG_SINGLECHAR_WITH_DEFAULT(sPad, pPad, " ", compare);

	return AluFunc_compare_do(pS1, pS2, sPad);
}

PValue AluFunc_copies(PValue pString, PValue pTimes)
{
	ASSERT_NOT_ELIDED(pString,1,string);
	ASSERT_NOT_ELIDED(pTimes,2,times);
	auto theString = pString->getStr();
	auto theCount = pTimes->getInt();

	if (theCount < 0) {
		std::string err = "copies: Second argument should be a non-negative integer. Got: "
				+ std::to_string(theCount);
		MYTHROW(err);
	}

	std::string res = "";
	for (int i=0 ; i < theCount ; i++) {
		res += theString;
	}

	return mkValue(res);
}

template <class S>
static S delstr_do(const S& theString, ALUInt start, ALUInt length)
{
	if (start < 1) start = 1;

	// If start is after end of the string, we return the whole string
	if (size_t(start) > theString.length()) return theString;

	S res = theString.substr(0,start-1);

	// zero is a special value meaning delete to the end. If the length is greater
	// than the remainder, also delete to the end.
	if (0>=length || size_t(length+start) > theString.length()) return res;

	res += theString.substr(start+length-1);
	return res;
}

PValue AluFunc_delstr(PValue pString, PValue pStart, PValue pLength)
{
	ASSERT_NOT_ELIDED(pString,1,string);
	ASSERT_NOT_ELIDED(pStart,2,start);
	auto theString = pString->getStr();
	auto start = pStart->getInt();
	auto length = ARG_INT_WITH_DEFAULT(pLength,0);

	if (UTF8_STRING_NOT_ASCII(theString)) {
		return mkValue(utf8::fromGraphemes(delstr_do(utf8::toGraphemes(theString), start, length)));
	}
	return mkValue(delstr_do(theString, start, length));
}

static inline bool unitIsSpace(char c) { return isspace((unsigned char)c) != 0; }

// A grapheme is whitespace if its first code point is, as in the record-level word splitter
static inline bool unitIsSpace(const std::string& g)
{
	size_t len;
	return utf8::isSpace(utf8::decode(g.data(), g.size(), len));
}

// S is std::string for bytes, and utf8::GraphemeString for grapheme clusters
template <class S>
static std::string delword_do(const S& theString, ALUInt start, ALUInt length)
{
	bool inWhitespace = unitIsSpace(theString[0]);
	unsigned int  wordIndex = (inWhitespace) ? 0 : 1; // using 1-based word index
	std::string res = "";
	for (size_t i=0; i<theString.length(); i++) {
		// check if we've moved from non-ws to ws or vice versa
		if (inWhitespace) {
			if (!unitIsSpace(theString[i])) {
				inWhitespace = false;
				wordIndex++;
			}
		} else {
			if (unitIsSpace(theString[i])) {
				inWhitespace = true;
			}
		}

		if ((wordIndex < (start-1)) ||
			((wordIndex == (start-1)) && !inWhitespace) || // remove the whitespace before the first word to be deleted
			(wordIndex > (start+length-1)) ||
			((wordIndex == (start+length-1)) && inWhitespace && (start>1))) {
			res += theString[i];
		}
	}
	return res;
}

PValue AluFunc_delword(PValue pString, PValue pStart, PValue pLength)
{
	ASSERT_NOT_ELIDED(pString,1,string);
	ASSERT_NOT_ELIDED(pStart,2,start);
	ASSERT_NOT_ELIDED(pLength,3,length);
	auto theString = pString->getStr();

	auto start = pStart->getInt();
	if (start < 1) start = 1;

	auto length = pLength->getInt();
	if (0>=length) length = MAX_ALUInt - start;

	if (0 == theString.length()) return mkValue(theString);

	if (UTF8_STRING_NOT_ASCII(theString)) {
		return mkValue(delword_do(utf8::toGraphemes(theString), start, length));
	}
	return mkValue(delword_do(theString, start, length));
}

// Calls f(first, last) with the byte offsets of the start of each word of s, and of the byte after its end.
// In UTF8 mode a word is delimited by Unicode whitespace, as in the record-level splitter.
// forEachWord is a template so that callers can pass lambdas that capture local variables
template <class F>
static void forEachWord(const std::string& s, F&& f)
{
	if (UTF8_STRING_IS_ASCII(s)) {
		size_t i = 0, n = s.length();
		while (true) {
			while (i < n && isspace((unsigned char)s[i])) i++;
			if (i >= n) break;
			size_t first = i;
			while (i < n && !isspace((unsigned char)s[i])) i++;
			f(first, i);
		}
	} else {
		size_t offset = 0, first = 0;
		bool inWord = false;
		const utf8::GraphemeString graphemes = utf8::toGraphemes(s);
		for (size_t gi = 0; gi < graphemes.length(); gi++) {
			const std::string& g = graphemes[gi];
			if (unitIsSpace(g)) {
				if (inWord) f(first, offset);
				inWord = false;
			} else if (!inWord) {
				inWord = true;
				first = offset;
			}
			offset += g.length();
		}
		if (inWord) f(first, offset);
	}
}

/*
 * Returns a vector of the words of s
 */
static std::vector<std::string> breakIntoWords(const std::string& s)
{
	std::vector<std::string> ret;
	forEachWord(s, [&](size_t first, size_t end) { ret.push_back(s.substr(first, end-first)); });
	return ret;
}

static std::vector<size_t> breakIntoWords_start(const std::string& s)
{
	std::vector<size_t> ret;
	forEachWord(s, [&](size_t first, size_t) { ret.push_back(first); });
	return ret;
}

static std::vector<size_t> breakIntoWords_end(const std::string& s)
{
	std::vector<size_t> ret;
	forEachWord(s, [&](size_t, size_t end) { ret.push_back(end-1); });
	return ret;
}

PValue AluFunc_find(PValue string, PValue phrase)
{
	ASSERT_NOT_ELIDED(string,1,string);
	ASSERT_NOT_ELIDED(phrase,2,phrase);
	auto phraseWords = breakIntoWords(phrase->getStr());
	auto stringWords = breakIntoWords(string->getStr());

	bool bCompareGraphemes = UTF8_STRINGS_NOT_ASCII2(phrase->getStr(), string->getStr());

	int phraseWordCount = int(phraseWords.size());
	int stringWordCount = int(stringWords.size());

	for (int i=0 ; i < stringWordCount - phraseWordCount + 1 ; i++)
	{
 		bool foundMismatch = false;
		for (int j=0; !foundMismatch && j < phraseWordCount; j++)
		{
			if (bCompareGraphemes) {
				if (compare_do_unicode(utf8::toGraphemes(phraseWords[j]), utf8::toGraphemes(stringWords[i+j]), ""))
					foundMismatch = true;
			} else {
				if (phraseWords[j] != stringWords[i+j]) foundMismatch = true;
			}
		}

		if (!foundMismatch) return mkValue(ALUInt(i+1));
	}

	return mkValue(ALUInt(0));
}

PValue AluFunc_index(PValue _pHaystack, PValue _pNeedle, PValue _pStart)
{
	ASSERT_NOT_ELIDED(_pHaystack,1,haystack);
	ASSERT_NOT_ELIDED(_pNeedle,2,needle);
	std::string* pNeedle = _pNeedle->getStrPtr();
	std::string* pHaystack = _pHaystack->getStrPtr();
	ALUInt start = ARG_INT_WITH_DEFAULT(_pStart, 1);

	if (start < 1) start = 1;

	return mkValue(strFind(*pHaystack, *pNeedle, size_t(start-1)));
}

template <class S>
static S insert_do(const S& str, const S& tgt, size_t pos, size_t len, typename S::value_type pad)
{
	S paddedStr;

	if (0==len) {
		paddedStr = str;
	} else {
		if (len <= str.length()) {
			paddedStr = str.substr(0,len);
		} else {
			paddedStr = str;
			while (paddedStr.length() < len) paddedStr += pad;
		}
	}

	S ret;
	if (pos > 0) ret = tgt.substr(0,pos);

	ret += paddedStr;

	if (pos < tgt.length()) ret += tgt.substr(pos);

	return ret;
}

PValue AluFunc_insert(PValue pString, PValue pTarget, PValue pPosition, PValue pLength, PValue pPad)
{
	ASSERT_NOT_ELIDED(pString,1,string);
	ASSERT_NOT_ELIDED(pTarget,2,target);
	auto theString = pString->getStr();
	auto theTarget = pTarget->getStr();
	auto position = ARG_INT_WITH_DEFAULT(pPosition,0);
	if (0 > position) {
		std::string err = "insert: Invalid negative position value: " + std::to_string(position);
		MYTHROW(err);
	}
	auto length = ARG_INT_WITH_DEFAULT(pLength,0);
	if (0 > length) {
		std::string err = "insert: Invalid negative length value: " + std::to_string(length);
		MYTHROW(err);
	}

	ARG_SINGLECHAR_WITH_DEFAULT(sPad, pPad, " ", insert);

	if (UTF8_STRINGS_NOT_ASCII3(theString, theTarget, sPad)) {
		return mkValue(utf8::fromGraphemes(insert_do(utf8::toGraphemes(theString), utf8::toGraphemes(theTarget),
				size_t(position), size_t(length), utf8::toGraphemes(sPad)[0])));
	}
	return mkValue(insert_do(theString, theTarget, size_t(position), size_t(length), sPad[0]));
}

static PValue justify_do(std::string& str, size_t len, const std::string& pad)
{
	auto wordVector = breakIntoWords(str);
	int numOfSpaces = int(len);
	for (const auto & word : wordVector) {
		numOfSpaces -= int(strLength(word));
	}

	if (numOfSpaces < 0) numOfSpaces = 0;

	std::string ret = "";

	for (size_t i=0 ; i < wordVector.size() ; i++) {
		ret += wordVector[i];
		auto countGaps = wordVector.size() - i - 1;
		if (0 < countGaps) {
			auto spacesThisGap = size_t(numOfSpaces) / countGaps;
			for (size_t j=0 ; j < spacesThisGap ; j++) ret += pad;
			numOfSpaces -= int(spacesThisGap);
		}
	}

	if (strLength(ret) > len) ret = strSubstr(ret,0,len);
	MYASSERT(strLength(ret) == len);

	return mkValue(ret);
}

PValue AluFunc_justify(PValue pStr, PValue pLen, PValue pPad)
{
	ASSERT_NOT_ELIDED(pStr,1,string);
	ASSERT_NOT_ELIDED(pLen,2,length);
	auto str = pStr->getStr();
	auto len = pLen->getInt();
	if (len < 0) {
		std::string err = "justify: len argument should be non-negative. Got " + std::to_string(len);
		MYTHROW(err);
	}

	ARG_SINGLECHAR_WITH_DEFAULT(sPad, pPad, " ", justify);

	return justify_do(str,size_t(len), sPad);
}

template <class S>
static S overlay_do(S str1, S str2, ALUInt start, ALUInt length, typename S::value_type pad)
{
	// str2 shall serve as return value
	// first pad if needed to reach start
	while (str2.length() < (size_t(start)-1)) {
		str2 += pad;
	}

	// now prepare the overwrite string -- re-use str1
	if (str1.length() > size_t(length) && length>0) {
		str1 = str1.substr(0,length);
	}
	while (str1.length() < size_t(length)) {
		str1 += pad;
	}

	S ret = str2.substr(0,start-1);
	ret += str1;
	if ((str1.length() + start - 1) < str2.length()) {
		ret += str2.substr(str1.length() + start - 1);
	}

	return ret;
}

PValue AluFunc_overlay(PValue pString1, PValue pString2, PValue pStart, PValue pLength, PValue pPad)
{
	ASSERT_NOT_ELIDED(pString1,1,string1);
	ASSERT_NOT_ELIDED(pString2,2,string1);
	auto str1 = pString1->getStr();
	auto str2 = pString2->getStr();
	ALUInt start = ARG_INT_WITH_DEFAULT(pStart, 1);
	ALUInt length = ARG_INT_WITH_DEFAULT(pLength, 0);

	ARG_SINGLECHAR_WITH_DEFAULT(padStr, pPad, " ", overlay);

	// sanity checks
	if (0 == str1.length()) return mkValue(str2);
	if (start < 1) {
		std::string err = "overlay: start argument should be positive. Got: " + std::to_string(start);
		MYTHROW(err);
	}
	if (length < 0) {
		std::string err = "overlay: length argument should be positive. Got: " + std::to_string(length);
		MYTHROW(err);
	}

	if (UTF8_STRINGS_NOT_ASCII3(str1, str2, padStr)) {
		return mkValue(utf8::fromGraphemes(overlay_do(utf8::toGraphemes(str1), utf8::toGraphemes(str2),
				start, length, utf8::toGraphemes(padStr)[0])));
	}
	return mkValue(overlay_do(str1, str2, start, length, padStr[0]));
}

PValue AluFunc_reverse(PValue pStr)
{
	ASSERT_NOT_ELIDED(pStr,1,str);
	auto str = pStr->getStr();

	if (UTF8_STRING_NOT_ASCII(str)) {
		auto gStr = utf8::toGraphemes(str);
		gStr.reverse();
		return mkValue(utf8::fromGraphemes(gStr)); 
	}

	std::reverse(str.begin(), str.end());
	return mkValue(str);
}

PValue AluFunc_sign(PValue pNumber)
{
	ASSERT_NOT_ELIDED(pNumber,1,number);
	auto num = pNumber->getFloat();
	ALUInt ret = 0;
	if (num > 0) {
		ret = 1;
	} else if (num < 0) {
		ret = -1;
	}

	return mkValue(ret);
}

PValue AluFunc_not(PValue pNumber)
{
	ASSERT_NOT_ELIDED(pNumber,1,number);
	ALUInt ret = 0;
	switch (pNumber->getDivinedType()) {
		case counterType__Int: 
			ret = (0 == pNumber->getInt() ? 1 : 0);
			break;
		default:
			ret = 0;
	}
	return mkValue(ret);
}

PValue AluFunc_space(PValue pStr, PValue pLength, PValue pPad)
{
	ASSERT_NOT_ELIDED(pStr,1,string);
	auto wordVector = breakIntoWords(pStr->getStr());

	ARG_SINGLECHAR_WITH_DEFAULT(sPad, pPad, " ", space);

	const std::string& pad = sPad;
	ALUInt len = ARG_INT_WITH_DEFAULT(pLength, 1);
	if (len < 0 || len > 1000) {
		std::string err = "space: Invalid length argument: <" + pLength->getStr() + ">";
		MYTHROW(err);
	}

	std::string ret;
	for (size_t i = 0; i < wordVector.size(); i++) {
		if (i > 0) {
			for (ALUInt j = 0 ; j < len ; j++) ret += pad;
		}
		ret += wordVector[i];
	}

	return mkValue(ret);
}

static bool inStripSet(const std::string& pad, char c)
{
	return std::string::npos != pad.find(c);
}

// A CR LF pair is a single grapheme cluster, but strip's default set lists CR and LF separately
static bool inStripSet(const utf8::GraphemeString& pad, const std::string& g)
{
	return utf8::GraphemeString::npos != pad.find(g) ||
			(g == "\r\n" && utf8::GraphemeString::npos != pad.find("\r") && utf8::GraphemeString::npos != pad.find("\n"));
}

// S is std::string for bytes, and utf8::GraphemeString for grapheme clusters
template <class S>
static S strip_do(const S& str, const S& pad, char option)
{
	size_t first = 0, end = str.length();
	if (option != 'T') {
		while (first < end && inStripSet(pad, str[first])) first++;
	}
	if (option != 'L') {
		while (end > first && inStripSet(pad, str[end-1])) end--;
	}
	return str.substr(first, end - first);
}

PValue AluFunc_strip(PValue pString, PValue pOption, PValue pPad)
{
	ASSERT_NOT_ELIDED(pString,1,string);
	auto str = pString->getStr();

	if (0 == str.length()) {
		return mkValue(str);
	}

	std::string sOpt = ARG_STR_WITH_DEFAULT(pOption, "B");
	if (sOpt.length() != 1) {
		std::string err = "strip: Option argument should be 1 char. Got <" + sOpt + ">";
		MYTHROW(err);
	}
	char option = toupper(sOpt[0]);

	std::string sPad = ARG_STR_WITH_DEFAULT(pPad, " \t\n\r");

	// An invalid option strips both ends, and is reported only if something is left
	std::string ret;
	if (UTF8_STRINGS_NOT_ASCII2(str, sPad)) {
		ret = utf8::fromGraphemes(strip_do(utf8::toGraphemes(str), utf8::toGraphemes(sPad), option));
	} else {
		ret = strip_do(str, sPad, option);
	}
	if (!ret.empty() && 'B' != option && 'L' != option && 'T' != option) {
		std::string err = "strip: Invalid option argument: <"+pOption->getStr()+">";
		MYTHROW(err);
	}
	return mkValue(ret);
}

PValue AluFunc_subword(PValue pString, PValue pStart, PValue pLength)
{
	ASSERT_NOT_ELIDED(pString,1,string);
	ASSERT_NOT_ELIDED(pStart,2,start);
	auto str = pString->getStr();
	auto start = pStart->getInt();
	ALUInt len = ARG_INT_WITH_DEFAULT(pLength, 0);

	if (len < 0) {
		std::string err = "subword: length argument must be non-negative. Got: " + std::to_string(len);
		MYTHROW(err);
	}

	if (start < 0) {
		std::string err = "subword: start argument must be non-negative. Got: " + std::to_string(start);
		MYTHROW(err);
	}

	size_t cstart, cend;

	if (start==0) {
		cstart = 0;
		start = 1;
	}
	else {
		auto startVec = breakIntoWords_start(str);
		if (size_t(start) > startVec.size()) {
			return mkValue("");
		}
		cstart = startVec[start-1];
	}

	if (0 == len) {
		return mkValue(str.substr(cstart));
	} else {
		auto endVec = breakIntoWords_end(str);
		if (size_t(start + len - 1) > endVec.size()) {
			return mkValue(str.substr(cstart));
		}
		cend = endVec[start+len-2];
		return mkValue(str.substr(cstart, cend-cstart+1));
	}
}

// In-place sequential replacement of each tablein character, as the byte version does
static utf8::GraphemeString translate_do(const utf8::GraphemeString& str, const utf8::GraphemeString& tableout,
		const utf8::GraphemeString& tablein, const std::string& pad)
{
	std::vector<std::string> chars = str.data();
	for (size_t i=0; i<tablein.length(); i++) {
		const std::string oldValue = utf8::canonicalGrapheme(tablein[i]);
		const std::string& newValue = (tableout.length() <= i) ? pad : tableout[i];
		for (std::string& g : chars) {
			if (utf8::canonicalGrapheme(g) == oldValue) g = newValue;
		}
	}
	return utf8::GraphemeString(chars);
}

PValue AluFunc_translate(PValue pString, PValue pTableOut, PValue pTableIn, PValue pPad)
{
	ASSERT_NOT_ELIDED(pString,1,string);
	auto str = pString->getStr();

	if ((pTableIn && !pTableOut) || (!pTableIn && pTableOut)) {
		static const std::string err = "Either both tableout and tablein should be specified, or neither.";
		THROW_ARG_ISSUE(0,"",err);
	}

	std::string tableout = pTableOut ? pTableOut->getStr() : "";
	std::string tablein = pTableIn ? pTableIn->getStr() : "";

	if (0 == tableout.length() && 0 == tablein.length()) {
		// just uppercase the whole thing
		return mkValue(conv_UCASE(str));
	}

	std::string sPad = ARG_STR_WITH_DEFAULT(pPad, " ");
	if (UTF8_STRINGS_NOT_ASCII3(str, tableout, tablein) || UTF8_STRING_NOT_ASCII(sPad)) {
		auto gPad = utf8::toGraphemes(sPad);
		if (gPad.length() != 1) {
			std::string err = "translate: Pad argument should be 1 char. Got <" + sPad + ">";
			MYTHROW(err);
		}
		return mkValue(utf8::fromGraphemes(translate_do(utf8::toGraphemes(str), utf8::toGraphemes(tableout),
				utf8::toGraphemes(tablein), gPad[0])));
	}

	if (sPad.length() != 1) {
		std::string err = "translate: Pad argument should be 1 char. Got <" + sPad + ">";
		MYTHROW(err);
	}
	char pad = sPad[0];

	for (size_t i=0; i<tablein.length(); i++) {
		char oldValue = tablein[i];
		char newValue = (tableout.length() <= i) ? pad : tableout[i];
		std::replace(str.begin(), str.end(), oldValue, newValue);
	}

	return mkValue(str);
}

// The position of the first character at or after start that is (option 'M')
// or is not (option 'N') in reference, or zero if there is none
template <class S>
static ALUInt verify_do(const S& str, const S& reference, char option, size_t start)
{
	for (size_t i=start-1 ; i < str.length() ; i++) {
		bool bMatch = (S::npos != reference.find(str[i]));
		if ((option=='M') == bMatch) {
			return ALUInt(i + 1);
		}
	}

	return 0;
}

PValue AluFunc_verify(PValue pString, PValue pReference, PValue pOption, PValue pStart)
{
	ASSERT_NOT_ELIDED(pString,1,string);
	ASSERT_NOT_ELIDED(pReference,1,reference);
	auto str = pString->getStr();
	auto reference = pReference->getStr();

	std::string sOpt = ARG_STR_WITH_DEFAULT(pOption, "N");
	if (sOpt.length() != 1) {
		std::string err = "verify: Option argument should be 'M' or 'N'. Got <" + sOpt + ">";
		MYTHROW(err);
	}
	char option = toupper(sOpt[0]);
	if ('N' != option && 'M' != option) {
		std::string err = "verify: bad option argument: <" + sOpt + ">";
		MYTHROW(err);
	}

	size_t start = ARG_INT_WITH_DEFAULT(pStart,1);
	if (start < 1) {
		std::string err = "verify: bad start argument: <" + pStart->getStr() + ">";
		MYTHROW(err);
	}

	if (UTF8_STRINGS_NOT_ASCII2(str, reference)) {
		return mkValue(verify_do(utf8::toGraphemes(str), utf8::toGraphemes(reference), option, start));
	}
	return mkValue(verify_do(str, reference, option, start));
}

PValue AluFunc_wordindex(PValue pString, PValue pIdx)
{
	ASSERT_NOT_ELIDED(pString,1,string);
	ASSERT_NOT_ELIDED(pIdx,2,wordno);
	auto str = pString->getStr();
	ALUInt idx = pIdx->getInt();

	if (idx < 1) {
		std::string err = "wordindex: wordno argument must be positive. Got: " + std::to_string(idx);
		MYTHROW(err);
	}

	auto wordvec = breakIntoWords_start(str);

	ALUInt ret = 0;
	if (size_t(idx-1) < wordvec.size()) {
		size_t offset = wordvec[idx-1];
		if (UTF8_STRING_NOT_ASCII(str))
			ret = ALUInt(utf8::charCount(str.data(), offset) + 1);
		else ret = ALUInt(offset + 1);
	}

	return mkValue(ret);
}

PValue AluFunc_wordlength(PValue pString, PValue pIdx)
{
	ASSERT_NOT_ELIDED(pString,1,string);
	ASSERT_NOT_ELIDED(pIdx,2,wordno);
	auto str = pString->getStr();
	ALUInt idx = pIdx->getInt();

	if (idx < 1) {
		std::string err = "wordlength: wordno argument must be positive. Got: " + std::to_string(idx);
		MYTHROW(err);
	}

	auto wordvec = breakIntoWords(str);

	ALUInt ret = 0;
	if (size_t(idx-1) < wordvec.size()) {
		ret = strLength(wordvec[idx-1]);
	}

	return mkValue(ret);
}

PValue AluFunc_wordpos(PValue pPhrase, PValue pString, PValue pStart)
{
	ASSERT_NOT_ELIDED(pPhrase,1,phrase);
	ASSERT_NOT_ELIDED(pString,2,string);
	auto phrase = pPhrase->getStr();
	auto str = pString->getStr();
	ALUInt start = ARG_INT_WITH_DEFAULT(pStart,1);

	if (start < 1) {
		std::string err = "Argument must be positive, but got " + std::to_string(start);
		THROW_ARG_ISSUE(3,start,err);
	}

	auto startVec = breakIntoWords_start(str);

	for (size_t i = start-1 ; i < startVec.size() ; i++) {
		auto sub = str.substr(startVec[i], phrase.length());
		if (sub==phrase) return mkValue(ALUInt(i+1));
	}

	return mkValue(ALUInt(0));
}

PValue AluFunc_words(PValue pStr)
{
	ASSERT_NOT_ELIDED(pStr,1,string);
	auto str = pStr->getStr();
	auto startVec = breakIntoWords(str);
	ALUInt ret = startVec.size();
	return mkValue(ret);
}

PValue AluFunc_xrange(PValue pStart, PValue pEnd)
{
	std::string startStr = ARG_STR_WITH_DEFAULT(pStart,"");
	std::string endStr = ARG_STR_WITH_DEFAULT(pEnd,"");

	int start = (startStr.length() > 0) ? startStr[0] : 0;
	int end = (endStr.length() > 0) ? endStr[0] : 0xff;

	while (start < 0) start += 256;
	while (end < 0) end += 256;

	if (end < start) return mkValue(std::string(""));

	std::string ret;
	for (int i = start ; i <= end ; i++) ret += char(i);

	return mkValue(ret);
}

class my_punct : public std::numpunct<char>
{
public:
	my_punct() : m_sep('\0'),m_dec('.') {}
	void set_sep(char c)	{m_sep = c;}
	void set_dec(char c)	{m_dec = c;}
protected:
	virtual char do_thousands_sep() const
	{
		return m_sep;
	}
	virtual char do_decimal_point() const
	{
		return m_dec;
	}
	virtual std::string do_grouping() const
	{
		return m_sep ? "\03" : "";
	}
private:
	char m_sep;
	char m_dec;
};

class pretty_punct : public std::numpunct<char>
{
public:
	pretty_punct() {}
protected:
	virtual char do_thousands_sep() const
	{
		return ',';
	}
	virtual char do_decimal_point() const
	{
		return '.';
	}
	virtual std::string do_grouping() const
	{
		return  "\03";
	}
};


PValue AluFunc_fmt(PValue pVal, PValue pFormat, PValue pDigits, PValue pDecimal, PValue pSep)
{
	std::ostringstream oss;
	ASSERT_NOT_ELIDED(pVal,1,value);

	if (pDigits) {
		oss.precision(pDigits->getInt());
	}

	if (pFormat) {
		std::string format = pFormat->getStr();
		switch (format[0]) {
		case 'f':
		case 'F':
			oss.setf( std::ios::fixed, std:: ios::floatfield );
			break;
		case 's':
		case 'S':
		case 'e':
		case 'E':
			oss.setf( std::ios::scientific, std:: ios::floatfield );
			break;
		default: {
			std::string err = "fmt: #2 (format): Invalid format value: <" + format + ">";
			MYTHROW(err);
		}
		}
	}

	if (pDecimal || pSep) {
		static std::locale myStaticLocale;
		my_punct *pct = new my_punct;
		if (pDecimal) pct->set_dec(pDecimal->getStr().c_str()[0]);
		if (pSep) pct->set_sep(pSep->getStr().c_str()[0]);

		oss.imbue(std::locale(oss.getloc(), pct));
		oss << pVal->getFloat();
		return mkValue(oss.str());
	}

	oss << pVal->getFloat();

	return mkValue(oss.str());
}

PValue AluFunc_pretty(PValue pVal, PValue pflimit, PValue pilimit, PValue pLocale)
{
	static bool bRunFirstTime = true;
	static std::locale myStaticLocale;
	static std::numpunct<char>* pNumPunct = nullptr;

	static ALUInt limits[]={
			0,     
			1,                    /* 1 digit   */
			10,                   /* 2 digits  */
			100,                  /* 3 digits  */
			1000,                 /* 4 digits  */
			10000,                /* 5 digits  */
			100000,               /* 6 digits  */
			1000000,              /* 7 digits  */
			10000000,             /* 8 digits  */
			100000000,            /* 9 digits  */
			1000000000,           /* 10 digits */
			10000000000,          /* 11 digits */
			100000000000,         /* 12 digits */
			1000000000000,        /* 13 digits */
			10000000000000,       /* 14 digits */
			100000000000000,      /* 15 digits */
			1000000000000000,     /* 16 digits */
			10000000000000000,    /* 17 digits */
			100000000000000000,   /* 18 digits */
			1000000000000000000,  /* 19 digits */
			MAX_ALUInt};

	std::ostringstream oss;
	ASSERT_NOT_ELIDED(pVal,1,value);

	if (bRunFirstTime) {
		bRunFirstTime = false;
		if (g_localeSpecified) {
			myStaticLocale = std::locale(g_localeName);
			pNumPunct = new std::numpunct_byname<char>(g_localeName,1);
		}
	}

	auto flimit = ARG_INT_WITH_DEFAULT(pflimit, 10);
	if (flimit < 1) {
		flimit = 0;
	}
	auto ilimit = ARG_INT_WITH_DEFAULT(pilimit, 20);
	if (ilimit > 19 || ilimit < 1) {
		ilimit = 20;
	}

	std::locale myLocale = myStaticLocale;
	std::numpunct<char>* myPunct = pNumPunct;

	if (pLocale) {
		try {
			myLocale = std::locale(pLocale->getStr());
			myPunct = new std::numpunct_byname<char>(pLocale->getStr());
		} catch(std::runtime_error&) {
			std::string err = "Invalid locale <" + pLocale->getStr() + "> passed to pretty function";
			MYTHROW(err);
		}
	}

	bool useScientificNotation;

	if (pVal->isFloat()) {
		ALUFloat valtmp = pVal->getFloat();
		while (flimit>19 && valtmp > limits[19]) {
			valtmp /= ALUFloat(limits[19]);
			flimit -= 19;
		}
		useScientificNotation = (valtmp > limits[flimit]);
	} else {     // integer
		useScientificNotation = (pVal->getInt() > limits[ilimit]);
		if (!useScientificNotation) oss.precision(0);
	}
	
	if (useScientificNotation) {
		oss.setf(std::ios::scientific, std:: ios::floatfield);
		if (g_localeSpecified || pLocale) {
			oss.imbue(std::locale(myLocale, myPunct));
		}
	} else {
		oss.setf(std::ios::fixed, std:: ios::floatfield);	
		if (g_localeSpecified || pLocale) {
			oss.imbue(std::locale(myLocale, myPunct));
		} else {
			oss.imbue(std::locale(oss.getloc(), new pretty_punct));
		}
	}

	oss << (pVal->isFloat() ? pVal->getFloat() : pVal->getInt());
	return mkValue(oss.str());
}

PValue AluFunc_next()
{
	if (!g_pOutputAgent) return mkValue(ALUInt(1));
	return mkValue(ALUInt(g_pOutputAgent->pos()));
}

PValue AluFunc_exact(PValue pval)
{
	return mkValue(ALUInt(pval->isExact() ? 1 : 0));
}

PValue AluFunc_rest()
{
	static std::string sName("cols");
	static std::string sCols = configSpecLiteralGet(sName);
	static ALUInt cols = std::stoul(sCols);
	return mkValue(ALUInt(cols - g_pOutputAgent->pos() + 1));
}

frequencyMap g_OccuranceMap;
PValue AluFunc_countocc(PValue _pNeedle, PValue _pHaystack)
{
	ASSERT_NOT_ELIDED(_pNeedle, 1, needle);
	ASSERT_ARG_OR_RECORD(_pHaystack,2,haystack);
	std::string* pHaystack = (_pHaystack) ? _pHaystack->getStrPtr() : g_pStateQueryAgent->currRecord().get();
	std::string needle = _pNeedle->getStr();

	if (0 != strFind(*pHaystack, needle)) {
		g_OccuranceMap.note(needle);
	}

	return mkValue(g_OccuranceMap[needle]);
}

PValue AluFunc_countocc_get(PValue _pNeedle)
{
	ASSERT_NOT_ELIDED(_pNeedle, 1, needle);
	std::string needle = _pNeedle->getStr();

	return mkValue(g_OccuranceMap[needle]);
}

PValue AluFunc_countocc_dump(PValue pFormat, PValue pOrder, PValue pPct)
{
	std::string s;

	fmap_format f;
	s = ARG_STR_WITH_DEFAULT(pFormat, "txt");
	if (s=="" || s=="txt" || s=="0") f = fmap_format__textualJustified;
	else if (s=="lin") f = fmap_format__textualJustifiedLines;
	else if (s=="csv") f = fmap_format__csv;
	else if (s=="json") f = fmap_format__json;
	else if (counterType__Int == pFormat->getDivinedType()) {
		f = (fmap_format(pFormat->getInt()));
	}
	else {
		std::string err = "Invalid frequency map dump format: " + s;
		MYTHROW(err);
	}

	fmap_sortOrder o;
	s = ARG_STR_WITH_DEFAULT(pOrder,"sa");
	if (s=="" || s=="s" || s=="sa") o = fmap_sortOrder__byStringAscending;
	else if (s=="sd") o = fmap_sortOrder__byStringDescending;
	else if (s=="c" || s=="ca") o = fmap_sortOrder__byCountAscending;
	else if (s=="cd") o = fmap_sortOrder__byCountDescending;
	else {
		std::string err = "Invalid frequency map sort order: " + s;
		MYTHROW(err);
	}

	bool includePercentage = pPct ? pPct->getBool() : false;

	return mkValue(g_OccuranceMap.dump(f, o, includePercentage));
}


PValue AluFunc_defined(PValue pName)
{
	ASSERT_NOT_ELIDED(pName,1,confString);
	auto name = pName->getStr();
	if (configSpecLiteralExists(name)) {
		return mkValue(ALUInt(1));
	} else {
		return mkValue(ALUInt(0));
	}
}

PValue AluFunc_pget(PValue pName, PValue pDefault)
{
	ASSERT_NOT_ELIDED(pName,1,variableName);
	auto name = pName->getStr();
	MYASSERT_WITH_MSG(UTF8_STRING_IS_ASCII(name), "pget: The name of a persistent variable must be ASCII");
	if (persistentVarDefined(name)) {
		std::string res = persistentVarGet(name);
		auto ret = mkValue(res);
		ret->setExact(false);
		return ret;
	} else {
		if (pDefault) {
			auto ret = mkValue(*pDefault);
			ret->setExact(false);
			return ret;
		}
		return mkValue0();
	}
}

PValue AluFunc_pdefined(PValue pName)
{
	ASSERT_NOT_ELIDED(pName,1,variableName);
	auto name = pName->getStr();
	MYASSERT_WITH_MSG(UTF8_STRING_IS_ASCII(name), "pdefined: The name of a persistent variable must be ASCII");
	if (persistentVarDefined(name)) {
		return mkValue(ALUInt(1));
	} else {
		return mkValue(ALUInt(0));
	}
}

PValue AluFunc_pclear(PValue pName)
{
	ASSERT_NOT_ELIDED(pName,1,variableName);
	auto name = pName->getStr();
	MYASSERT_WITH_MSG(UTF8_STRING_IS_ASCII(name), "pclear: The name of a persistent variable must be ASCII");
	if (persistentVarDefined(name)) {
		auto ret = mkValue(persistentVarGet(name));
		ret->setExact(false);
		persistentVarClear(name);
		return ret;
	} else {
		persistentVarClear(name);
		return mkValue0();
	}
}

PValue AluFunc_pset(PValue pName, PValue pValue)
{
	ASSERT_NOT_ELIDED(pName,1,variableName);
	ASSERT_NOT_ELIDED(pValue,2,value);
	std::string varName = pName->getStr();
	MYASSERT_WITH_MSG(UTF8_STRING_IS_ASCII(varName), "pset: The name of a persistent variable must be ASCII");
	std::string varValue = pValue->getStr();
	persistentVarSet(varName, varValue);
	auto ret = mkValue(*pValue);
	ret->setExact(false);
	return ret;
}

/*
 *
 * Shell command functions: exec, exc1, excrc, excerr
 * ==================================================
 * These functions run a shell command and expose its standard output, its
 * standard error, and its return code. The standard error and return code of
 * only the *last* run are retained in the globals below.
 */
static PValue      g_execRc = mkValue0();   // NaN until a shell command has run
static std::string g_execErr = "";

#define EXEC_READ_BUFFER_SIZE 65536

// Creates an empty temporary file and returns its name. The file is left in
// place so the shell can reopen it via redirection. On POSIX we use mkstemp
// (the safe, race-free way); on Windows, where mkstemp is unavailable, we
// fall back to tmpnam.
static std::string makeTempFileName()
{
#ifdef WIN64
	const char* name = std::tmpnam(nullptr);
	if (nullptr == name) {
		MYTHROW("exec: Failed to generate a temporary file name");
	}
	return std::string(name);
#else
	const char* tmpdir = std::getenv("TMPDIR");
	std::string templ = std::string((tmpdir && *tmpdir) ? tmpdir : "/tmp") + "/specsXXXXXX";
	int fd = mkstemp(&templ[0]);  // std::string storage is contiguous (C++11+)
	if (fd < 0) {
		MYTHROW("exec: Failed to create a temporary file for capturing standard error");
	}
	close(fd);
	return templ;
#endif
}

// Runs 'cmd' through the shell, returns its standard output, and updates
// g_execRc (return code) and g_execErr (standard error).
static std::string runShellCommand(const std::string& cmd)
{
	std::string errFileName = makeTempFileName();
	std::string fullCmd = cmd + " 2>\"" + errFileName + "\"";

	std::array<char, EXEC_READ_BUFFER_SIZE> buffer;
	std::string output;

#ifdef WIN64
	FILE* pipe = _popen(fullCmd.c_str(), "r");
#else
	FILE* pipe = popen(fullCmd.c_str(), "r");
#endif
	if (nullptr == pipe) {
		std::string err = "exec: Failed to run command: " + cmd;
		MYTHROW(err);
	}

	while (nullptr != fgets(buffer.data(), int(buffer.size()), pipe)) {
		output += buffer.data();
	}

#ifdef WIN64
	int status = _pclose(pipe);
	g_execRc = mkValue(ALUInt(status));
#else
	int status = pclose(pipe);
	g_execRc = mkValue(ALUInt(WIFEXITED(status) ? WEXITSTATUS(status) : status));
#endif

	g_execErr = "";
	FILE* errFile = fopen(errFileName.c_str(), "r");
	if (nullptr != errFile) {
		while (nullptr != fgets(buffer.data(), int(buffer.size()), errFile)) {
			g_execErr += buffer.data();
		}
		fclose(errFile);
	}
	remove(errFileName.c_str());

	return output;
}

PValue AluFunc_exec(PValue pCmd)
{
	ASSERT_NOT_ELIDED(pCmd,1,command);
	std::string output = runShellCommand(pCmd->getStr());
	// Strip a single trailing newline (\n or \r\n)
	if (!output.empty() && output.back()=='\n') {
		output.erase(output.length()-1);
		if (!output.empty() && output.back()=='\r') {
			output.erase(output.length()-1);
		}
	}
	return mkValue(output);
}

PValue AluFunc_exc1(PValue pCmd, PValue pLine)
{
	ASSERT_NOT_ELIDED(pCmd,1,command);
	ALUInt lineNo = ARG_INT_WITH_DEFAULT(pLine,1);
	if (lineNo < 1) {
		// The below dereference of pLine is safe because if !pLine, lineNo = 1
		std::string err = "Argument must be a positive integer, but got " + pLine->getStr();
		THROW_ARG_ISSUE(2,lineNo,err);
	}
	std::string output = runShellCommand(pCmd->getStr());

	std::istringstream iss(output);
	std::string line;
	ALUInt idx = 0;
	while (std::getline(iss, line)) {
		if (++idx == lineNo) {
			// std::getline strips the \n; strip a trailing \r if present
			if (!line.empty() && line.back()=='\r') {
				line.erase(line.length()-1);
			}
			return mkValue(line);
		}
	}
	return mkValue(std::string(""));
}

PValue AluFunc_excrc()
{
	return g_execRc;  /* NaN until a shell command has run */
}

PValue AluFunc_excerr()
{
	return mkValue(g_execErr);
}

PValue AluFunc_getenv(PValue pName)
{
	ASSERT_NOT_ELIDED(pName,1,variableName);

	if (const char* env_p = std::getenv(pName->getStr().c_str())) {
		return mkValue(env_p);
	} else {
		return mkValue0();
	}
}

PValue AluFunc_split(PValue pSep, PValue pHdr, PValue pFtr)
{
	auto hdr = ARG_INT_WITH_DEFAULT(pHdr,0);
	auto ftr = ARG_INT_WITH_DEFAULT(pFtr,0);

	MYASSERT_WITH_MSG(hdr>=0, "hdr argument should be non-negative");
	MYASSERT_WITH_MSG(ftr>=0, "ftr argument should be non-negative");

	std::string restoreFieldSeparator;
	if (pSep && pSep->getStr() != g_pStateQueryAgent->getFieldSeparator()) {
		restoreFieldSeparator = g_pStateQueryAgent->getFieldSeparator();
		g_pStateQueryAgent->alterFieldSeparator(pSep->getStr());
	}

	std::string res;

	bool first = true;
	for (auto i=hdr+1; i<=g_pStateQueryAgent->getFieldCount()-ftr; i++) {
		if (!first) res += '\n';
		res += *g_pStateQueryAgent->getFromTo(g_pStateQueryAgent->getFieldStart(i), g_pStateQueryAgent->getFieldEnd(i)).get();
		first = false;
	}

	if (!restoreFieldSeparator.empty()) {
		g_pStateQueryAgent->alterFieldSeparator(restoreFieldSeparator);
	}

	return mkValue(res);
}

PValue AluFunc_splitw(PValue pSep, PValue pHdr, PValue pFtr)
{
	auto hdr = ARG_INT_WITH_DEFAULT(pHdr,0);
	auto ftr = ARG_INT_WITH_DEFAULT(pFtr,0);

	MYASSERT_WITH_MSG(hdr>=0, "hdr argument should be non-negative");
	MYASSERT_WITH_MSG(ftr>=0, "ftr argument should be non-negative");

	std::string restoreWordSeparator;
	if (pSep && pSep->getStr() != g_pStateQueryAgent->getWordSeparator()) {
		restoreWordSeparator = g_pStateQueryAgent->getWordSeparator();
		g_pStateQueryAgent->alterWordSeparator(pSep->getStr());
	}

	std::string res;

	bool first = true;
	for (auto i=hdr+1; i<=g_pStateQueryAgent->getWordCount()-ftr; i++) {
		if (!first) res += '\n';
		res += *g_pStateQueryAgent->getFromTo(g_pStateQueryAgent->getWordStart(i), g_pStateQueryAgent->getWordEnd(i)).get();
		first = false;
	}

	if (!restoreWordSeparator.empty()) {
		g_pStateQueryAgent->alterWordSeparator(restoreWordSeparator);
	}

	return mkValue(res);
}

PValue AluFunc_wordwith(PValue pSubStr)
{
	ALUInt i, wordcount = g_pStateQueryAgent->getWordCount();
	for (i=1; i<=wordcount; i++) {
		PSpecString pRange = g_pStateQueryAgent->getFromTo(g_pStateQueryAgent->getWordStart(i), g_pStateQueryAgent->getWordEnd(i));
		const char* pWord = pRange->data();
		if (strstr(pWord, pSubStr->getStrPtr()->data())) {
			return mkValue(pWord);
		}
	}
	return mkValue("");
}

PValue AluFunc_wordwithidx(PValue pSubStr)
{
	ALUInt i, wordcount = g_pStateQueryAgent->getWordCount();
	for (i=1; i<=wordcount; i++) {
		PSpecString pRange = g_pStateQueryAgent->getFromTo(g_pStateQueryAgent->getWordStart(i), g_pStateQueryAgent->getWordEnd(i));
		const char* pWord = pRange->data();
		if (strstr(pWord, pSubStr->getStrPtr()->data())) {
			return mkValue(i);
		}
	}
	return mkValue(ALUInt(0));
}


PValue AluFunc_fieldwith(PValue pSubStr)
{
	ALUInt i, fieldcount = g_pStateQueryAgent->getFieldCount();
	for (i=1; i<=fieldcount; i++) {
		PSpecString pRange = g_pStateQueryAgent->getFromTo(g_pStateQueryAgent->getFieldStart(i), g_pStateQueryAgent->getFieldEnd(i));
		const char* pField = pRange->data();
		if (strstr(pField, pSubStr->getStrPtr()->data())) {
			return mkValue(pField);
		}
	}
	return mkValue("");
}

PValue AluFunc_fieldwithidx(PValue pSubStr)
{
	ALUInt i, fieldcount = g_pStateQueryAgent->getFieldCount();
	for (i=1; i<=fieldcount; i++) {
		PSpecString pRange = g_pStateQueryAgent->getFromTo(g_pStateQueryAgent->getFieldStart(i), g_pStateQueryAgent->getFieldEnd(i));
		const char* pField = pRange->data();
		if (strstr(pField, pSubStr->getStrPtr()->data())) {
			return mkValue(i);
		}
	}
	return mkValue(ALUInt(0));
}


#ifdef DEBUG
PValue AluFunc_testfunc(PValue pArg1, PValue pArg2, PValue pArg3, PValue pArg4)
{
	std::string str1 = pArg1 ? pArg1->getStr() : "(nil)";
	std::string str2 = pArg2 ? pArg2->getStr() : "(nil)";
	std::string str3 = pArg3 ? pArg3->getStr() : "(nil)";
	std::string str4 = pArg4 ? pArg4->getStr() : "(nil)";

	std::string res = str1 + "," + str2 + "," + str3 + "," + str4;

	return mkValue(res);
}
#endif
