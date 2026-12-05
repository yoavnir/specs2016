#ifndef SPECS2016__SPECITEMS__ITEM__H
#define SPECS2016__SPECITEMS__ITEM__H

#include <vector>
#include <string>
#include <memory>
#include "cli/tokens.h"
#include "processing/conversions.h"
#include "processing/StringBuilder.h"
#include "processing/ProcessingState.h"
#include "utils/alu.h"
#include "utils/TimeUtils.h"

class InputPart {
public:
	virtual ~InputPart() {}
	virtual std::string Debug() = 0;
	virtual PSpecString getStr(ProcessingState& pState) = 0;
	virtual bool        readsLines() {return false;}
	virtual bool        forcesRunoutCycle() {return false;}
};

typedef std::shared_ptr<InputPart> PPart;
static std::string emptyString;

class LiteralPart : public InputPart {
public:
	explicit LiteralPart(std::string& s) {m_Str = s;}
	~LiteralPart() override {}
	std::string Debug() override;
	PSpecString getStr(ProcessingState& pState) override;
private:
	std::string m_Str;
};

typedef std::shared_ptr<LiteralPart> PLiteralPart;

class RangePart : public InputPart {
public:
	RangePart(int _first, int _last) {_from=_first; _to=_last;}
	~RangePart() override {}
	std::string Debug() override;
	PSpecString getStr(ProcessingState& pState) override = 0;
	bool        readsLines() override {return true;}
protected:
	int _from;
	int _to;
};

typedef std::shared_ptr<RangePart> PRangePart;

class RegularRangePart : public RangePart {
public:
	RegularRangePart(int _first, int _last) : RangePart(_first,_last) {}
	~RegularRangePart() override {}
	std::string Debug() override;
	PSpecString getStr(ProcessingState& pState) override;
};

typedef std::shared_ptr<RegularRangePart> PRegularRangePart;

class WordRangePart : public RangePart {
public:
	WordRangePart(int _first, int _last, const std::string& sep) : RangePart(_first,_last) {m_WordSep = sep;}
	~WordRangePart() override {}
	std::string Debug() override;
	PSpecString getStr(ProcessingState& pState) override;
private:
	std::string m_WordSep;
};

typedef std::shared_ptr<WordRangePart> PWordRangePart;

class FieldRangePart : public RangePart {
public:
	FieldRangePart(int _first, int _last, const std::string& sep) : RangePart(_first,_last) {m_FieldSep = sep;}
	~FieldRangePart() override {}
	std::string Debug() override;
	PSpecString getStr(ProcessingState& pState) override;
private:
	std::string m_FieldSep;
};

typedef std::shared_ptr<FieldRangePart> PFieldRangePart;

class SubstringPart : public InputPart {
public:
	SubstringPart(PRangePart _sub, PPart _big) {mp_SubPart = _sub; mp_BigPart = _big;}
	~SubstringPart() override;
	std::string Debug() override;
	PSpecString getStr(ProcessingState& pState) override;
	bool        readsLines() override {return mp_BigPart->readsLines();}
private:
	PRangePart mp_SubPart;
	PPart      mp_BigPart;
};

typedef std::shared_ptr<SubstringPart> PSubstringPart;

#define NUMBER_PART_FIELD_LEN  10
#define CLOCKDIFF_PART_FIELD_LEN 12
class NumberPart : public InputPart {
public:
	NumberPart() {}
	std::string Debug() override;
	PSpecString getStr(ProcessingState& pState) override;
	bool        readsLines() override {return true;}
private:
};

typedef std::shared_ptr<NumberPart> PNumberPart;

enum clockType {
	ClockType__Static,
	ClockType__Dynamic,
	ClockType__Diff
};

class ClockPart : public InputPart {
public:
	explicit ClockPart(clockType _type);
	~ClockPart() override {}
	std::string Debug() override;
	PSpecString getStr(ProcessingState& pState) override;
	bool        readsLines() override {return m_Type!=ClockType__Static;}
private:
	clockType    m_Type;
	clockValue   m_StaticClock;
};

typedef std::shared_ptr<ClockPart> PClockPart;

class IDPart : public InputPart {
public:
	explicit IDPart(std::string _fieldIdentifier) {m_fieldIdentifier = _fieldIdentifier;}
	~IDPart() override {}
	std::string Debug() override;
	PSpecString getStr(ProcessingState& pState) override;
private:
	std::string m_fieldIdentifier;
};

typedef std::shared_ptr<IDPart> PIDPart;

// The OUTREC spec unit: the output record built so far in this cycle.
// It reads nothing from the input, hence readsLines() stays false.
class OutRecPart : public InputPart {
public:
	OutRecPart() {}
	~OutRecPart() override {}
	std::string Debug() override;
	PSpecString getStr(ProcessingState& pState) override;
};

typedef std::shared_ptr<OutRecPart> POutRecPart;

class ExpressionPart : public InputPart {
public:
	explicit ExpressionPart(std::string& _expr);
	~ExpressionPart() override;
	std::string Debug() override;
	PSpecString getStr(ProcessingState& pState) override;
	bool        readsLines() override;
	bool        forcesRunoutCycle() override {return expressionForcesRunoutCycle(m_RPNExpr);}
private:
	AluVec m_RPNExpr;
	bool   m_isAssignment;
	ALUCounterKey	m_counter;
	POperator       m_assnOp;
	std::string m_rawExpression;
};

typedef std::shared_ptr<ExpressionPart> PExpressionPart;

enum ApplyRet {
	ApplyRet__Continue,
	ApplyRet__ContinueWithDataWritten,
	ApplyRet__Write,
	ApplyRet__Read,
	ApplyRet__ReadStop,
	ApplyRet__EnterLoop,
	ApplyRet__DoneLoop,
	ApplyRet__EOF,
	ApplyRet__UNREAD,
	ApplyRet__ReDo,
	ApplyRet__Scratch,
	ApplyRet__Break,
	ApplyRet__SkipToNext,
	ApplyRet__SplitStart,
	ApplyRet__SplitContinue,
	ApplyRet__Last
};

#define POS_SPECIAL_VALUE_NEXTWORD  0xffffffff
#define POS_SPECIAL_VALUE_NEXTFIELD 0xfffffffe
#define POS_SPECIAL_VALUE_NEXT      0xfffffffd
#define POS_SPECIAL_VALUE_COMPOSED  0xfffffffc
#define MAX_OUTPUT_POSITION         65536

class Item {
public:
	Item();
	virtual ~Item() {}
	virtual std::string Debug() = 0;
	virtual const char* Type() = 0;
	virtual ApplyRet apply(ProcessingState& pState, StringBuilder* pSB) = 0;
	virtual bool readsLines() {return false;}
	virtual bool producesOutput() {return false;}
	virtual bool countsBeforeEOF() {return producesOutput();}
	virtual bool forcesRunoutCycle() {return false;}
	virtual bool isBreak()    {return false;}
	virtual bool ApplyUnconditionally() {return false;}
	unsigned int originalIndex() { return m_originalIndex; }
	static std::string debugOutputPlacement(size_t outStart, size_t maxLength, outputAlignment alignment, char tailLabel = '\0');
protected:
	unsigned int m_originalIndex;
};

typedef std::shared_ptr<Item> PItem;

class DataField : public Item {
public:
	DataField();
	~DataField() override;
	void parse(std::vector<Token> &tokenVec, unsigned int& index);
 	std::string Debug() override;
	const char* Type() override { return "Data Field"; }
 	ApplyRet apply(ProcessingState& pState, StringBuilder* pSB) override;
 	bool readsLines() override;
	bool producesOutput() override;
	bool countsBeforeEOF() override;
 	bool forcesRunoutCycle() override {return m_InputPart ? m_InputPart->forcesRunoutCycle() : false;}
private:
 	PPart getInputPart(std::vector<Token> &tokenVec, unsigned int& index, const std::string& _wordSep=emptyString, const std::string& _fieldSep=emptyString);
	PSubstringPart getSubstringPart(std::vector<Token> &tokenVec, unsigned int& index);
	void stripString(PSpecString &pOrig);
	void interpretComposedOutputPlacement(std::string& outputPlacement);
	char m_label;
	char m_tailLabel;
	PPart  m_InputPart;
	size_t m_outStart;  /* zero is a special value meaning no output */
	size_t m_maxLength; /* zero is a special value meaning no limit  */
	bool   m_strip;
	StringConversions m_conversion;
	outputAlignment   m_alignment;
	std::string       m_conversionParam;
	AluVec            m_outputStartExpression;
	AluVec            m_outputWidthExpression;
	AluVec            m_outputAlignmentExpression;
	std::string       m_outputStartRaw;
	std::string       m_outputWidthRaw;
	std::string       m_outputAlignmentRaw;
};

typedef std::shared_ptr<DataField> PDataField;

class TokenItem : public Item {
public:
	explicit TokenItem(Token& t);
	~TokenItem() override;
	std::shared_ptr<Token> getToken()   {return mp_Token;}
	std::string Debug() override;
	const char* Type() override { return "Generic Token"; }
	ApplyRet apply(ProcessingState& pState, StringBuilder* pSB) override;
	bool readsLines() override;
private:
	std::shared_ptr<Token> mp_Token;
};

typedef std::shared_ptr<TokenItem> PTokenItem;

class SetItem : public Item {
public:
	explicit SetItem(std::string& _statement);
	~SetItem() override;
	std::string Debug() override		{return m_rawExpression;}
	const char* Type() override { return "SET"; }
	ApplyRet apply(ProcessingState& pState, StringBuilder* pSB) override;
	bool readsLines() override;
	bool countsBeforeEOF() override {return true;}
	bool forcesRunoutCycle() override { return expressionForcesRunoutCycle(m_RPNExpression);}
private:
	std::string     m_rawExpression;
	ALUCounterKey   m_key;
	AluAssnOperator m_oper;
	AluVec          m_RPNExpression;
};

typedef std::shared_ptr<SetItem> PSetItem;

class SkipItem : public Item {
public:
	SkipItem(std::string& _statement, bool bIsUntil);
	~SkipItem() override;
	std::string Debug() override		{return m_rawExpression;}
	const char* Type() override { return "SKIP"; }
	ApplyRet apply(ProcessingState& pState, StringBuilder* pSB) override;
	bool readsLines() override;
	bool forcesRunoutCycle() override { return expressionForcesRunoutCycle(m_RPNExpression);}
private:
	std::string     m_rawExpression;
	AluVec          m_RPNExpression;
	bool            m_bIsUntil;
	bool            m_bSatisfied;
};

typedef std::shared_ptr<SkipItem> PSkipItem;

class ConditionItem : public Item {
public:
	enum predicate {
		PRED_IF,
		PRED_THEN,
		PRED_ELSE,
		PRED_ELSEIF,
		PRED_ENDIF,
		PRED_WHILE,
		PRED_DO,
		PRED_DONE,
		PRED_ASSERT,
	};
	ConditionItem(std::string& _statement);
	ConditionItem(ConditionItem::predicate _p);
	~ConditionItem() override;
	std::string Debug() override;
	const char* Type() override { return "Condition"; }
	ApplyRet apply(ProcessingState& pState, StringBuilder* pSB) override;
	bool ApplyUnconditionally() override {return true;}
	void    setElseIf();
	void    setWhile();
	void    setAssert();
	predicate pred() { return m_pred;}
	bool readsLines() override;
	bool forcesRunoutCycle() override { return expressionForcesRunoutCycle(m_RPNExpression);}
private:
	bool        evaluate();
	std::string m_rawExpression;
	AluVec      m_RPNExpression;
	predicate   m_pred;
	bool   m_isAssignment;
	ALUCounterKey	m_counter;
	POperator       m_assnOp;
	int             whileGuardCount{0};
	uint64_t        whileGuardRecordCounter{0};
};

typedef std::shared_ptr<ConditionItem> PConditionItem;

class BreakItem : public Item {
public:
	explicit BreakItem(char identifier);
	~BreakItem() override  {}
	std::string Debug() override;
	const char* Type() override { return "BREAK"; }
	ApplyRet apply(ProcessingState& pState, StringBuilder* pSB) override;
	bool isBreak() override { return true;}
private:
	char m_identifier;
};

typedef std::shared_ptr<BreakItem> PBreakItem;

class SelectItem : public Item {
public:
	SelectItem(std::string& st, bool bIsOutput);
	~SelectItem() override {}
	std::string Debug() override;
	const char* Type() override { return "SELECT"; }
	ApplyRet apply(ProcessingState& pState, StringBuilder* pSB) override;
	bool    isSelectSecond()  {return m_stream==STATION_SECOND;}
private:
	int  m_stream;
	bool bOutput;
};

typedef std::shared_ptr<SelectItem> PSelectItem;

class SplitItem : public Item {
public:
	SplitItem(bool isField);
 	~SplitItem() override;
 	void parse(std::vector<Token> &tokenVec, unsigned int& index);
 	std::string Debug() override;
	const char* Type() override { return "SPLIT"; }
 	ApplyRet apply(ProcessingState& pState, StringBuilder* pSB) override;
 	bool readsLines() override {return true;}
	bool producesOutput() override {return true;}
 	bool countsBeforeEOF() override {return true;}
 	bool isSplitting() const {return m_splitting;}
 	bool hasMorePieces() const;
 	void nextPiece();
 	void resetSplit();
	void restorePrefix(StringBuilder* pSB);
	size_t currentPieceIndex() { return m_currentPiece; }
	PSpecString currentPiece() { return m_pieces[m_currentPiece]; }
private:
	void parseOutputPlacement(std::vector<Token> &tokenVec, unsigned int& index);
	void interpretComposedOutputPlacement(std::string& outputPlacement);
	PPart getInputPart(std::vector<Token> &tokenVec, unsigned int& index);
	
	bool m_isField;
	std::string m_separator;
	PPart m_ofInputPart;
	
	size_t m_outStart;
	size_t m_maxLength;
	outputAlignment m_alignment;
	AluVec m_outputStartExpression;
	AluVec m_outputWidthExpression;
	AluVec m_outputAlignmentExpression;
	std::string m_outputStartRaw;
	std::string m_outputWidthRaw;
	std::string m_outputAlignmentRaw;
	
	bool m_splitting;
	std::vector<PSpecString> m_pieces;
	size_t m_currentPiece;
	PSpecString m_savedPrefix;
	size_t m_savedSBPos;
};

typedef std::shared_ptr<SplitItem> PSplitItem;

class ContextItem : public Item {
public:
	explicit ContextItem(int offset);
	~ContextItem() override {}
	std::string Debug() override;
	const char* Type() override { return "CONTEXT"; }
	ApplyRet apply(ProcessingState& pState, StringBuilder* pSB) override;
	bool readsLines() override { return true; }
private:
	int m_offset;
};

typedef std::shared_ptr<ContextItem> PContextItem;

#endif
