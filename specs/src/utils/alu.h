#ifndef SPECS2016__UTILS__ALU__H
#define SPECS2016__UTILS__ALU__H

#include <map>
#include <vector>
#include <climits>
#include <string>
#include <memory>
#include "utils/platform.h"
#include "utils/PythonIntf.h"
#include "utils/aluValue.h"

std::ostream& operator<< (std::ostream& os, const ALUValue &c);

// Sentinel pointer for out-of-bounds values
extern PValue g_pOOBValue;
bool isOOBValue(PValue pv);

typedef unsigned int ALUCounterKey;

class ALUCounters {
public:
	std::string		getStr(ALUCounterKey i)		{return m_map[i].getStr();}
	std::string		getStrSafe(ALUCounterKey i)	{return isSet(i) ? m_map[i].getStr() : "unset";}
	ALUInt			getInt(ALUCounterKey i)		{return m_map[i].getInt();}
	ALUInt			getHex(ALUCounterKey i)		{return m_map[i].getHex();}
	ALUFloat		getFloat(ALUCounterKey i)		{return m_map[i].getFloat();}
	bool			getBool(ALUCounterKey i)		{return m_map[i].getBool();}
#if CPP_STD_LEVEL >= 20
	PValue		getPointer(ALUCounterKey i)	{
		if (!m_map.contains(i)) m_map[i].set(ALUInt(0));
		return mkValue(m_map[i]);
	}
#else
	PValue		getPointer(ALUCounterKey i)	{
		if (0 == m_map.count(i)) m_map[i].set(ALUInt(0));
		return mkValue(m_map[i]);
	}
#endif
	void			set(ALUCounterKey i, std::string& s)  {m_map[i].set(s);}
	void			set(ALUCounterKey i, const char* st)  {m_map[i].set(st);}
	void			set(ALUCounterKey i, ALUInt l)        {m_map[i].set(l);}
	void			set(ALUCounterKey i, ALUFloat f)      {m_map[i].set(f);}
	void			set(ALUCounterKey i)				  {m_map[i].set();}
	ALUCounterType	type(ALUCounterKey i)     {return m_map[i].getType();}
	ALUCounterType	divinedType(ALUCounterKey i)     {return m_map[i].getDivinedType();}
	bool         	isWholeNumber(ALUCounterKey i) {return m_map[i].isWholeNumber();}
	bool          	isNumeric(ALUCounterKey i) {return m_map[i].isNumeric();}
	void            clearAll() { m_map.clear(); }
	void            setExactness(ALUCounterKey i, bool exact) {m_map[i].setExact(exact);}
	bool            isSet(ALUCounterKey i) {
#if CPP_STD_LEVEL >= 20
			return (m_map.contains(i));
#else
			return (m_map.count(1) > 0);
#endif
	}
private:
	std::map<ALUCounterKey, ALUValue> m_map;
};

#define ALU_UOP_LIST	\
	X(Plus,"+")		\
	X(Minus,"-")	\
	X(Not,"!")		\

#define ALU_BOP_LIST	\
	X(Add,    "+",   8)	\
	X(Sub,    "-",   8)	\
	X(Mult,   "*",   9)	\
	X(Div,    "/",   9) \
	X(IntDiv, "//",  9)	\
	X(RemDiv, "%",   9)	\
	X(Appnd,  "||",  7)	\
	X(LT,     "<",   6)	\
	X(LE,     "<=",  6)	\
	X(GT,     ">",   6)	\
	X(GE,     ">=",  6)	\
	X(SLT,    "<<",  6)	\
	X(SLTE,   "<<=", 6)	\
	X(SGT,    ">>",  6)	\
	X(SGTE,   ">>=", 6)	\
	X(EQ,     "=",   5)	\
	X(SEQ,    "==",  5)	\
	X(NE,     "!=",  5)	\
	X(SNE,    "!==", 5)	\
	X(AND,    "&",   4)	\
	X(OR,     "|",   3)	\

#define ALU_ASSOP_LIST \
	X(Let,":=")		\
	X(Add,"+=")		\
	X(Sub,"-=")		\
	X(Mult,"*=")	\
	X(Div,"/=")		\
	X(RemDiv,"%=")	\
	X(IntDiv,"//=")	\
	X(Appnd,"||=")	\


enum AluUnitType {
	UT_Invalid,
	UT_None,
	UT_OpenParenthesis,
	UT_ClosingParenthesis,
	UT_Comma,
	UT_Identifier,
	UT_LiteralNumber,
	UT_Counter,
	UT_FieldIdentifier,
	UT_UnaryOp,
	UT_BinaryOp,
	UT_AssignmentOp,
	UT_InputRecord,
	UT_OutputRecord,
	UT_Null,
};

unsigned int getCountOperands(AluUnitType t);

// This abstract class represents anything in an expression - a number, a counter,
// a field identifier, an operation
class AluUnit {
public:
	AluUnit()			{}
	virtual ~AluUnit()	{}
	virtual unsigned int    countOperands()		{return 0;}
	virtual void   			_serialize(std::ostream& os) const = 0;
	virtual std::string     _identify(bool bBare = false) = 0;
	virtual AluUnitType		type()	{return UT_Invalid;}
	virtual PValue		evaluate();
	virtual PValue		compute(PValue op);
	virtual PValue		compute(PValue op1, PValue op2);
	virtual PValue		compute(PValue op1, PValue op2, PValue op3);
	virtual PValue		compute(PValue op1, PValue op2, PValue op3, PValue op4);
	virtual PValue		compute(PValue op1, PValue op2, PValue op3, PValue op4, PValue op5);
	virtual bool            requiresRead() {return false;} // true if this unit requires lines to be read
};

typedef std::shared_ptr<AluUnit> PUnit;

class AluUnitLiteral : public AluUnit {
public:
	AluUnitLiteral(std::string& s, bool hintNumerical=false):m_literal(s),m_hintNumerical(hintNumerical)	{}
	~AluUnitLiteral() override					{}
	void				_serialize(std::ostream& os) const override;
	std::string			_identify(bool bBare = false) override;
	AluUnitType			type() override			{return UT_LiteralNumber;}
	PValue			evaluate() override;
private:
	ALUValue	m_literal;
	bool        m_hintNumerical;
};

class AluUnitNull : public AluUnit {
public:
	AluUnitNull() {}
	~AluUnitNull() override             {}
	void				_serialize(std::ostream& os) const override;
	std::string			_identify(bool bBare = false) override;
	AluUnitType			type() override			{return UT_Null;}
	PValue			evaluate() override;
};

class AluUnitCounter : public AluUnit {
public:
	explicit AluUnitCounter(ALUCounterKey ctrNumber):m_ctrNumber(ctrNumber) {};
	~AluUnitCounter() override			{}
	void				_serialize(std::ostream& os) const override;
	std::string			_identify(bool bBare = false) override;
	AluUnitType			type() override			{return UT_Counter;}
	using AluUnit::compute;  // prevent a warning about overloading
	PValue			compute(ALUCounters* pCtrs);
	ALUCounterKey				getKey()		{return m_ctrNumber;}
private:
	ALUCounterKey m_ctrNumber;
};

class fieldIdentifierGetter {
public:
	virtual ~fieldIdentifierGetter() {}
	virtual std::string Get(char id) = 0;
	virtual bool isOOB(char id) {return false;}
};

void setFieldIdentifierGetter(fieldIdentifierGetter* getter);

class AluUnitFieldIdentifier : public AluUnit {
public:
	explicit AluUnitFieldIdentifier(char _fId):m_id(_fId),m_ReturnIdentifier(false) {};
	~AluUnitFieldIdentifier() override			{}
	void				_serialize(std::ostream& os) const override;
	std::string			_identify(bool bBare = false) override;
	AluUnitType			type() override			{return UT_FieldIdentifier;}
	PValue			evaluate() override;
	void                        setEvaluateToName()  {m_ReturnIdentifier = true;}
	bool            asIdentifier()              {return m_ReturnIdentifier;}
private:
	char         m_id;
	bool         m_ReturnIdentifier;
};

#define X(nm,str) UnaryOp__##nm,
enum ALU_UnaryOperator {
	ALU_UOP_LIST
};
#undef X

#define X(nm,str) PValue compute##nm(PValue operand);
class AluUnitUnaryOperator : public AluUnit {
public:
	AluUnitUnaryOperator(std::string& s);
	AluUnitUnaryOperator(const char* str);
	~AluUnitUnaryOperator() override			{}
	unsigned int	countOperands() override		{return 1;}
	void			_serialize(std::ostream& os) const override;
	std::string		_identify(bool bBare = false) override;
	AluUnitType		type() override			{return UT_UnaryOp;}
	PValue		compute(PValue operand) override;
private:
	void               setOpByName(std::string& s);
	ALU_UOP_LIST
	ALU_UnaryOperator  m_op;
};
#undef X

#define X(nm,str,prio) BinaryOp__##nm,
enum ALU_BinaryOperator {
	ALU_BOP_LIST
};
#undef X

#define X(nm,str,prio) PValue compute##nm(PValue op1, PValue op2);
class AluBinaryOperator : public AluUnit {
public:
	AluBinaryOperator(std::string& s);
	AluBinaryOperator(const char* str);
	~AluBinaryOperator() override			{}
	unsigned int	countOperands() override		{return 2;}
	void			_serialize(std::ostream& os) const override;
	std::string		_identify(bool bBare = false) override;
	AluUnitType		type() override			{return UT_BinaryOp;}
	PValue		compute(PValue op1, PValue op2) override;
	unsigned int			priority()	{return m_priority;}
private:
	void				setOpByName(std::string& s);
	unsigned int		m_priority;
	ALU_BOP_LIST
	ALU_BinaryOperator  m_op;
};
#undef X

#define X(nm,str) AssnOp__##nm,
enum ALU_AssignmentOperator {
	ALU_ASSOP_LIST
};
#undef X

#define X(nm,str) PValue compute##nm(PValue operand, PValue prevValue);
class AluAssnOperator : public AluUnit {
public:
	AluAssnOperator()				{m_op = AssnOp__Let;}
	AluAssnOperator(std::string& s);
	AluAssnOperator(const char* str);
	~AluAssnOperator() override			{}
	unsigned int		countOperands() override	{return 1;}
	void				_serialize(std::ostream& os) const override;
	std::string 		_identify(bool bBare = false) override;
	AluUnitType			type() override			{return UT_AssignmentOp;}
	void	perform(ALUCounterKey ctrNumber, ALUCounters* ctrs, PValue operand);
private:
	void               setOpByName(std::string& s);
	ALU_ASSOP_LIST
	ALU_AssignmentOperator	m_op;
};
#undef X

typedef std::shared_ptr<AluAssnOperator> POperator;

class AluFunction : public AluUnit {
public:
	explicit AluFunction(std::string& s);
	~AluFunction() override		{}
	unsigned int		countOperands() override		{return m_ArgCount;}
	void				_serialize(std::ostream& os) const override;
	std::string			_identify(bool bBare = false) override	{return bBare ? m_FuncName : "FUNC("+m_FuncName+")";}
	AluUnitType			type() override		{return UT_Identifier;}
	PValue				evaluate() override;
	PValue				compute(PValue op) override;
	PValue				compute(PValue op1, PValue op2) override;
	PValue				compute(PValue op1, PValue op2, PValue op3) override;
	PValue				compute(PValue op1, PValue op2, PValue op3, PValue op4) override;
	PValue				compute(PValue op1, PValue op2, PValue op3, PValue op4, PValue op5) override;
	void				argElided(bool);
	unsigned int        currentReportedArguments()   { return m_ArgElisionReported; }
	bool 		        allElidedArgsReported()  { return m_ArgCount==m_ArgElisionReported; }
	bool                requiresRead() override  { return m_reliesOnInput; }
	std::string&		getName()       { return m_FuncName; }
	static unsigned char	functionTypes() { return m_flags; }
private:
	// m_flags is static because it's a bitstring that describes all of the functions
	// used in a particular specification.
	static unsigned char m_flags;
	std::string		     m_FuncName;
	void*			     mp_Func;
	unsigned int	     m_ArgCount;
	unsigned int	     m_ArgElisionReported;
	bool                 m_reliesOnInput;
	PExternalFunctionRec m_pExternalFunc;
};
typedef std::shared_ptr<AluFunction> PFunction;

class AluInputRecord : public AluUnit {
public:
	AluInputRecord() : m_offset(0)			{}
	explicit AluInputRecord(int offset) : m_offset(offset)	{}
	~AluInputRecord() override			{}
	void   			_serialize(std::ostream& os) const override;
	std::string     _identify(bool bBare = false) override;
	AluUnitType		type() override	{return UT_InputRecord;}
	PValue		evaluate() override;
	bool            requiresRead() override {return true;}
	int             offset() const {return m_offset;}
private:
	int m_offset;
};

// The @> pseudo-variable: the output record built so far in this cycle.
// Unlike AluInputRecord it does not rely on any input having been read.
class AluOutputRecord : public AluUnit {
public:
	AluOutputRecord()					{}
	~AluOutputRecord() override			{}
	void   			_serialize(std::ostream& os) const override;
	std::string     _identify(bool bBare = false) override;
	AluUnitType		type() override	{return UT_OutputRecord;}
	PValue		evaluate() override;
};

class AluOtherToken : public AluUnit {
public:
	explicit AluOtherToken(AluUnitType _t)		{m_type = _t;}
	~AluOtherToken() override			{}
	void				_serialize(std::ostream& os) const override;
	std::string 		_identify(bool bBare = false) override;
	AluUnitType			type() override	{return m_type;}
private:
	AluUnitType		m_type;
};


std::ostream& operator<< (std::ostream& os, const AluUnit &u);

class AluValueStats {
public:
	AluValueStats();
	AluValueStats(char id);
	void         AddValue(char id);

	PValue    sum();
	PValue    sumi();
	PValue    sumf();
	PValue    _min();
	PValue    mini();
	PValue    minf();
	PValue    _max();
	PValue    maxi();
	PValue    maxf();
	PValue    average();
	PValue    variance();
	PValue    stddev();
	PValue    stderrmean();

private:
	void         initialize();
	unsigned int m_intCount;
	unsigned int m_floatCount;
	unsigned int m_totalCount;
	ALUInt       m_sumInt;
	ALUFloat     m_sumFloat;
	ALUInt       m_minInt;
	ALUFloat     m_minFloat;
	ALUInt       m_maxInt;
	ALUFloat     m_maxFloat;
	ALUFloat     m_runningAverage;
	ALUFloat     m_runningSn;  // Sn is the variance multiplied by n
	bool         m_sumIntExact;
	bool         m_minIntExact;
	bool         m_maxIntExact;
	bool         m_runningExact;
};

typedef std::shared_ptr<AluValueStats> PAluValueStats;

typedef std::vector<PUnit> AluVec;

bool expressionForcesRunoutCycle(AluVec& vec);

bool expressionIsAssignment(AluVec& vec);

bool parseAluExpression(std::string& s, AluVec& vec);

bool parseAluStatement(std::string& s, ALUCounterKey& k, AluAssnOperator* pAss, AluVec& vec);

std::string AluVec2String(AluVec& vec, bool deleteUnits);

void cleanAluVec(AluVec& vec);

bool isValidExpression(AluVec& vec);  // To Be Added

bool convertAluVecToPostfix(AluVec& source, AluVec& dest, bool clearSource);

bool breakAluVecByComma(AluVec& source, AluVec& dest, std::string& rawExpression);

PValue evaluateExpression(AluVec& expr, ALUCounters* pctrs, std::string& rawExpression, bool bAsBoolean = false);

void ALUPerformAssignment(ALUCounterKey& k, POperator pAss, AluVec& expr, ALUCounters* pctrs, std::string& rawExpression);

bool AluExpressionReadsLines(AluVec& vec);

#endif
