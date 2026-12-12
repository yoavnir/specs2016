#include <cctype>
#include <unordered_set>
#include "Config.h"
#include "utils/ErrorReporting.h"
#include "utils/trace.h"
#include "Reader.h"
#include "ProcessingState.h"

#define EMPTY_FIELD_MARKER  999999999

// helper functions

/*
 * This function establishes the order between field identifiers:
 *   a, b, c..., z, A, B, ..., Z
 */
#define IS_UPPERCASE(x) ((x)>='A' && (x)<='Z')
#define IS_LOWERCASE(x) ((x)>='a' && (x)<='z')

bool breakLevelGE(char c1, char c2)
{
	if (!c2) return true;
	if (IS_UPPERCASE(c1)) {
		if (IS_UPPERCASE(c2)) {
			return (c1>=c2);
		} else if (IS_LOWERCASE(c2)) {
			return true;  // all uppercase is greater than all lowercase
		} else return false;
	} else if (IS_LOWERCASE(c1)) {
		if (IS_UPPERCASE(c2)) {
			return false;  // all uppercase is greater than all lowercase
		} else if (IS_LOWERCASE(c2)) {
			return (c1>=c2);
		} else return false;
	} else return false;
}

void ProcessingState::Reset()
{
	m_pad = DEFAULT_PAD_CHAR;
	if (g_bLocalWhiteSpace) {
		m_wordSeparatorLocal = true;
		m_wordSeparator.clear();
	} else {
		m_wordSeparatorLocal = false;
		m_wordSeparator = DEFAULT_WORDSEPARATOR;
	}
	m_fieldSeparator = DEFAULT_FIELDSEPARATOR;
	m_fieldCount = -1;
	m_wordCount = -1;
	m_CycleCounter = 0;
	m_ExtraReads = 0;
	m_contextOffset = 0;
	m_inputStation = STATION_FIRST;
	m_breakLevel = 0;
}
ProcessingState::ProcessingState()
{
	Reset();
	m_ps = nullptr;
	m_prevPs = nullptr;
	m_inputRecord = nullptr;
	m_inputStream = DEFAULT_READER_IDX;
	m_inputStreamChanged = false;
	m_bNoWrite = false;
	m_bEOF = false;
	m_outputIndex = 1;
	m_Writers = nullptr;
}

ProcessingState::ProcessingState(ProcessingState& ps)
{
	m_pad = ps.m_pad;
	m_wordSeparatorLocal = ps.m_wordSeparatorLocal;
	m_wordSeparator = ps.m_wordSeparator;
	m_fieldSeparator = ps.m_fieldSeparator;
	m_fieldCount = 0;
	m_wordCount = 0;
	m_CycleCounter = 0;
	m_ExtraReads = 0;
	m_contextOffset = 0;
	m_ps = nullptr;
	m_prevPs = nullptr;
	m_inputRecord = nullptr;
	m_inputStation = STATION_FIRST;
	m_breakLevel = 0;
	m_inputStream = DEFAULT_READER_IDX;
	m_inputStreamChanged = false;
	m_bNoWrite = false;
	m_bEOF = false;
	m_outputIndex = 1;
	m_Writers = nullptr;
}

ProcessingState::ProcessingState(ProcessingState* pPS)
{
	m_pad = pPS->m_pad;
	m_wordSeparatorLocal = pPS->m_wordSeparatorLocal;
	m_wordSeparator = pPS->m_wordSeparator;
	m_fieldSeparator = pPS->m_fieldSeparator;
	m_fieldCount = 0;
	m_wordCount = 0;
	m_CycleCounter = 0;
	m_ExtraReads = 0;
	m_contextOffset = 0;
	m_ps = nullptr;
	m_prevPs = nullptr;
	m_inputRecord = nullptr;
	m_inputStation = STATION_FIRST;
	m_breakLevel = 0;
	m_inputStream = DEFAULT_READER_IDX;
	m_inputStreamChanged = false;
	m_bNoWrite = false;
	m_bEOF = false;
	m_outputIndex = 1;
	m_Writers = nullptr;
}

ProcessingState::~ProcessingState()
{
	fieldIdentifierClear();
	fieldIdentifierStatsClear();
	breakValuesClear();
}

void ProcessingState::setString(PSpecString ps, bool bResetState)
{
	if (m_inputRecord) {
		m_prevPs = m_inputRecord;
	} else {
		m_prevPs = mkSpecString();
	}
	m_inputRecord = ps;
	m_ps = ps;
	m_wordCount = -1;
	m_fieldCount = -1;
	m_contextOffset = 0;
	if (bResetState) {
		fieldIdentifierClear();
		resetBreaks();
	}
}

void ProcessingState::setStringInPlace(PSpecString ps)
{
	m_ps = ps;
}

void ProcessingState::setContextString(PSpecString ps, int offset)
{
	m_ps = ps;
	m_wordCount = -1;
	m_fieldCount = -1;
	m_contextOffset = offset;
}

void ProcessingState::setFirst()
{
	if (m_inputStation != STATION_FIRST) {
		m_inputStation = STATION_FIRST;
		m_wordCount = -1;
		m_fieldCount = -1;
	}
}

void ProcessingState::setSecond()
{
	if (m_inputStation != STATION_SECOND) {
		m_inputStation = STATION_SECOND;
		m_wordCount = -1;
		m_fieldCount = -1;
	}
}

void ProcessingState::setStream(int inputStreamIndex)
{
	MYASSERT(inputStreamIndex >= DEFAULT_READER_IDX);
	MYASSERT(inputStreamIndex <= MAX_INPUT_STREAMS);
	if (inputStreamIndex != m_inputStream) {
		m_wordCount = -1;
		m_fieldCount = -1;
		m_inputStream = inputStreamIndex;
		m_inputStreamChanged = true;
	}
}

void ProcessingState::setActiveWriter(int idx)
{
	MYASSERT(idx==STATION_STDERR || idx >= DEFAULT_READER_IDX);
	MYASSERT(idx <= MAX_INPUT_STREAMS);
	if (idx==STATION_STDERR) {
		m_outputIndex = 0;
	} else {
		m_outputIndex = idx;
		if (nullptr == m_Writers[idx]) {
			std::string err = "Undefined output stream " + std::to_string(idx) + " selected.";
			MYTHROW(err);
		}
	}
}

PWriter ProcessingState::getCurrentWriter()
{
	return m_Writers[m_outputIndex];
}

PSpecString ProcessingState::extractCurrentRecord()
{
	PSpecString ret = m_ps;
	m_ps = mkSpecString(); // empty string
	return ret;
}

#define IS_WHITESPACE(c) ((m_wordSeparatorLocal) ? (isspace((c))) : (std::string::npos != m_wordSeparator.find(c)))
void ProcessingState::identifyWords()
{
	m_wordStart.clear();
	m_wordEnd.clear();
	m_wordCount = 0;
	if (!currRecord()) return;
	if (g_bSupportUTF8) {
		MYTHROW("UTF-8 is not yet supported");
	}
	const char* pc = currRecord()->data();
	int i = 0;
	/* skip over initial whitespace */
	while (IS_WHITESPACE(pc[i])) i++;

	while (pc[i]!=0) {
		m_wordCount++;
		m_wordStart.insert(m_wordStart.end(), i+1);
		while (!IS_WHITESPACE(pc[i]) && pc[i]!=0) i++;
		m_wordEnd.insert(m_wordEnd.end(), i);
		while (IS_WHITESPACE(pc[i])) i++;
	}
}

void ProcessingState::identifyFields()
{
	m_fieldStart.clear();
	m_fieldEnd.clear();
	m_fieldCount = 0;
	if (!currRecord()) return;
	if (g_bSupportUTF8) {
		MYTHROW("UTF-8 is not yet supported");
	}
	const char* pc = currRecord()->data();
	int i = 0;

	while (pc[i]!=0) {
		bool bFieldHasContent = true;
		m_fieldCount++;
		m_fieldStart.insert(m_fieldStart.end(), i+1);
		if (std::string::npos != m_fieldSeparator.find(pc[i])) {
			bFieldHasContent = false;
		} else {
			while (pc[i] && std::string::npos == m_fieldSeparator.find(pc[i])) i++;
		}
		m_fieldEnd.insert(m_fieldEnd.end(), bFieldHasContent ? i : EMPTY_FIELD_MARKER);
		if (std::string::npos != m_fieldSeparator.find(pc[i])) i++;
	}
}

void ProcessingState::alterFieldSeparator(const std::string& sep)
{
	m_fieldSeparator = sep;
	m_fieldCount = -1;
}

std::string& ProcessingState::getFieldSeparator()
{
	return m_fieldSeparator;
}

void ProcessingState::alterWordSeparator(const std::string& sep)
{
	m_wordSeparator = sep;
	m_wordSeparatorLocal = false;
	m_wordCount = -1;
}

std::string& ProcessingState::getWordSeparator()
{
	return m_wordSeparator;
}

int ProcessingState::getFieldStart(int idx) {
	if (m_fieldCount==-1) {
		identifyFields();
	}
	MYASSERT(idx!=0);
	if (idx < 0) {
		if ((-idx) > m_fieldCount) return 0;
		idx += m_fieldCount + 1;
	}
	if (idx > m_fieldCount) return 0;
	return m_fieldStart[idx-1];
}

unsigned int ProcessingState::getWordCount()
{
	if (m_wordCount==-1) {
		identifyWords();
	}

	return m_wordCount;
}

unsigned int ProcessingState::getFieldCount()
{
	if (m_fieldCount==-1) {
		identifyFields();
	}

	return m_fieldCount;
}

int ProcessingState::getWordStart(int idx) {
	if (m_wordCount==-1) {
		identifyWords();
	}
	MYASSERT(idx!=0);
	if (idx < 0) {
		if ((-idx) > m_wordCount) return 0;
		idx += m_wordCount + 1;
	}
	if (idx > m_wordCount) return 0;
	return m_wordStart[idx-1];
}

int ProcessingState::getFieldEnd(int idx) {
	if (m_fieldCount==-1) {
		identifyFields();
	}

	if (idx==0) {
		idx = m_fieldCount;
	} else if (idx < 0) {
		if ((-idx) > m_fieldCount) return 0;
		idx += m_fieldCount + 1;
	}
	if (idx > m_fieldCount) return 0;
	return m_fieldEnd[idx-1];
}

int ProcessingState::getWordEnd(int idx) {
	if (m_wordCount==-1) {
		identifyWords();
	}

	if (idx==0) {
		idx = m_wordCount;
	} else if (idx < 0) {
		if ((-idx) > m_wordCount) return 0;
		idx += m_wordCount + 1;
	}
	if (idx > m_wordCount) return 0;
	return m_wordEnd[idx-1];
}

// Convention: from=0 means from the start (same as 1)
// Convention: to=0 means to the end
// Convention: from=0 and to=0 -- empty string.
PSpecString ProcessingState::getFromTo(int from, int to)
{
	// In the run-out cycle, return an empty string
	if (m_inputStation != STATION_SECOND && nullptr==m_ps) {
		return mkSpecString();
	}
	// If current record is OOB, preserve OOB status
	if (Reader::isOOBRecord(currRecord())) {
		return currRecord();
	}
	int slen = (int)(currRecord()->length());

	if (0==from && 0==to) return mkSpecString();

	if (to==EMPTY_FIELD_MARKER) return mkSpecString();

	// conventions
	if (from==0) from=1;
	if (to==0) to=slen;

	// fix the negatives
	if (from<0) {
		from = from + slen + 1;
		if (from<1) from = 1;
	}
	if (to<0) {
		to = to + slen + 1;
		if (to<1) to = 1;
	}

	// Consider overflows
	if (from>slen) return nullptr;
	if (to>slen) to = slen;

	// to < from ==> wrap-around
	if (to<from) {
		PSpecString pRet = mkSpecString(currRecord()->substr(from-1, slen-from+1));
		PSpecString pWrappedAroundPart = mkSpecString(currRecord()->substr(0, to));
		*pRet += *pWrappedAroundPart;
		return pRet;
	}

	return mkSpecString(currRecord()->substr(from-1, to-from+1));
}

void ProcessingState::fieldIdentifierClear()
{
	m_fieldIdentifiers.clear();
}

void ProcessingState::fieldIdentifierStatsClear()
{
	m_fiStatistics.clear();
	m_freqMaps.clear();
}

void ProcessingState::breakValuesClear()
{
	m_breakValues.clear();
}

void ProcessingState::fieldIdentifierSet(char id, PSpecString ps)
{
	static std::unordered_set<char> redefined_ids;
	static std::string sWarnOff("NO_WARN_REDEFINED_FID");
#if CPP_STD_LEVEL >= 20
	if (m_fieldIdentifiers[id]!=nullptr && !configSpecLiteralExists(sWarnOff) && !redefined_ids.contains(id)) {
		redefined_ids.insert(id);
		std::cerr << "WARNING: Field Identifier <" << id << "> redefined.\n";
	}
#else
	if (m_fieldIdentifiers[id]!=nullptr && !configSpecLiteralExists(sWarnOff) && redefined_ids.end()==redefined_ids.find(id)) {
		redefined_ids.insert(id);
		std::cerr << "WARNING: Field Identifier <" << id << "> redefined.\n";
	}
#endif

	// Store the PSpecString directly to preserve OOB status
	m_fieldIdentifiers[id] = ps;
	TRACE_RUN << "Setting FI `" << id << "` to `" << *ps << "`; ";

	// Count the statistics of this field value.
	if (ALUFUNC_STATISTICAL & AluFunction::functionTypes()) {
		if (m_fiStatistics[id]==nullptr) {
			m_fiStatistics[id] = std::make_shared<AluValueStats>(id);
		} else {
			m_fiStatistics[id]->AddValue(id);
		}
	}

	if (ALUFUNC_FREQUENCY & AluFunction::functionTypes()) {
		std::string s(ps->data(), ps->length());
		if (m_freqMaps[id]==nullptr) {
			m_freqMaps[id] = std::make_shared<frequencyMap>();
		}

		m_freqMaps[id]->note(s);
	}

	if (m_breakValues[id] && (*ps == *m_breakValues[id])) return;

	m_breakValues[id] = mkSpecString(*ps);
	if (breakLevelGE(id, m_breakLevel)) {
		m_breakLevel = id;
	}
}

PSpecString ProcessingState::fieldIdentifierGet(char id)
{
	PSpecString ret = m_fieldIdentifiers[id];
	if (!ret) {
		std::string err = std::string("Field Identifier <") + id + "> not defined.";
		MYTHROW(err);
	}
	return ret;
}

bool ProcessingState::fieldIdentifierIsSet(char id)
{
	auto search = m_fieldIdentifiers.find(id);
	return (search != m_fieldIdentifiers.end());
}

void ProcessingState::resetBreaks()
{
	m_breakLevel = 0;
}

bool ProcessingState::breakEstablished(char id)
{
	return breakLevelGE(m_breakLevel, id);
}

PAluValueStats ProcessingState::valueStatistics(char id)
{
	return m_fiStatistics[id];
}

PFrequencyMap ProcessingState::getFrequencyMap(char id)
{
	if (m_freqMaps[id]==nullptr) {
		m_freqMaps[id] = std::make_shared<frequencyMap>();
	}
	return m_freqMaps[id];
}

bool ProcessingState::runningOutLoop()
{
	return (!m_Loops.empty() && (LOOP_CONDITION_FALSE == m_Loops.top()));
}

bool ProcessingState::needToEvaluate()
{
	return (((m_Conditions.empty()) || (isTrue(m_Conditions.top()))) && !runningOutLoop());
}

std::string& ProcessingState::whyNotEvaluate()
{
	static std::string sReasonIfFalse("the `IF` or `ELSEIF` condition evaluates to **false**");
	static std::string sReasonIfDontCare("the condition doesn't matter as we already had a **true**");
	static std::string sReasonIfTrue("the `IF` or `ELSEIF` condition evaluates to **true** and this is the `ELSE` arm");
	static std::string sReasonWhileFalse("the `WHILE` condition evaluates to false");

	if (runningOutLoop()) return sReasonWhileFalse;

	MYASSERT(!m_Conditions.empty());

	if (m_Conditions.top() == bFalse) {
		return sReasonIfFalse;
	}
	if (m_Conditions.top() == bDontCare) {
		return sReasonIfDontCare;
	}
	if (m_Conditions.top() == bFalseAtElse) {
		return sReasonIfTrue;
	}

	MYTHROW("Misunderstood reason");
}

void ProcessingState::setCondition(bool _isTrue)
{
	MYASSERT(m_Conditions.empty() || (isTrue(m_Conditions.top())));
	m_Conditions.push(_isTrue ? bTrue : bFalse);
}

void ProcessingState::observeIf()
{
	if (runningOutLoop()) return;
	MYASSERT(!m_Conditions.empty());
	MYASSERT((isFalse(m_Conditions.top())) || (bDontCare == m_Conditions.top()));
	m_Conditions.push(bDontCare);
}

void ProcessingState::observeWhile()
{
	m_Loops.push(LOOP_CONDITION_FALSE);
}

void ProcessingState::observeDone()
{
	MYASSERT(!m_Loops.empty() && LOOP_CONDITION_FALSE == m_Loops.top());
	m_Loops.pop();
}

int ProcessingState::getLoopStart()
{
	MYASSERT(!m_Loops.empty() && LOOP_CONDITION_FALSE != m_Loops.top());
	int ret = m_Loops.top();
	m_Loops.pop();
	return ret;
}

void ProcessingState::observeElse()
{
	if (runningOutLoop()) return;
	MYASSERT(!m_Conditions.empty());
	switch (m_Conditions.top()) {
	case bTrue:
		m_Conditions.top() = bFalseAtElse;
		break;
	case bFalse:
		m_Conditions.top() = bTrueAtElse;
		break;
	default:
		;
	}
}

void ProcessingState::observeElseIf(bool& evaluateCond)
{
	if (runningOutLoop()) return;
	MYASSERT(!m_Conditions.empty());
	switch (m_Conditions.top()) {
	case bTrue:
		TRACE_RUN << "top condition is true, so don't need to evaluate...";
		m_Conditions.top() = bDontCare;  // in a series of if..elseif..elseif, once true, never again
		evaluateCond = false;
		break;
	case bFalse:
		TRACE_RUN << "top condition is false, so should evaluate...";
		m_Conditions.pop();  // the next setCondition will replace the entry
		evaluateCond = true;
		break;
	case bFalseAtElse:
	case bTrueAtElse:
		{
			std::string err = "ElseIf should never follow Else";
			MYTHROW(err);
		}
	default:
		// leave the bDontCare where it is.
		TRACE_RUN << "don't care about the result, so don't need to evaluate...";
		evaluateCond = false;
		break;
	}
}

void ProcessingState::observeEndIf()
{
	if (runningOutLoop()) return;
	MYASSERT(!m_Conditions.empty());
	m_Conditions.pop();
}

bool ProcessingState::printSuppressed(char printRule)
{
	switch (printRule) {
	case PRINTONLY_PRINTALL:  return false;
	case PRINTONLY_EOF:       return !m_bEOF;
	default:                  return !breakEstablished(printRule);
	}
}

// Helper class for the ALU
std::string ProcessingStateFieldIdentifierGetter::Get(char id)
{
	PSpecString ret = m_ps->fieldIdentifierGet(id);
	return std::string(ret->data(), ret->length());
}

bool ProcessingStateFieldIdentifierGetter::isOOB(char id)
{
	if (!m_ps->fieldIdentifierIsSet(id)) return false;
	return Reader::isOOBRecord(m_ps->fieldIdentifierGet(id));
}
