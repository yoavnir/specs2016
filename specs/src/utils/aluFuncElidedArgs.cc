#include <iostream>
#include "aluFuncElidedArgs.h"
#include "ErrorReporting.h"
#include "processing/Config.h"
#include "trace.h"

// Global elided argument stack
ElidedArgumentStack g_ElidedArgumentStack;


// Non-elidable Arguments

struct FuncArgindexPair {
	std::string  funcName;
	unsigned int argIndex;

	bool operator<(const FuncArgindexPair& other) const {
		if (funcName == other.funcName) {
			return argIndex < other.argIndex;
		} else {
			return funcName < other.funcName; 
		}
    }
};

#define X(_fname,_argidx,_argname) {{#_fname, _argidx}, {#_argname}},

static std::map<FuncArgindexPair, std::string> g_NonElidableArgs = {
	NON_ELIDABLE_ARGUMENTS
	{{"=== invalid funcname ===", 0}, {"=== invalid argument ==="}}
};

static std::map<FuncArgindexPair, std::string> g_ReadForcingArgs = {
	READ_FORCING_ARGUMENTS
	{{"=== invalid funcname ===", 0}, {"=== invalid argument ==="}}
};

#if CPP_STD_LEVEL >= 20

static bool mayBeElided(std::string& funcName, unsigned int argIndex)
{
	FuncArgindexPair key = {funcName, argIndex};
	return !g_NonElidableArgs.contains(key);
}

bool elidedImpliesRead(std::string& funcName, unsigned int argIndex)
{
	FuncArgindexPair key = {funcName, argIndex};
	return g_ReadForcingArgs.contains(key);
}

#else

static bool mayBeElided(std::string& funcName, unsigned int argIndex)
{
	FuncArgindexPair key = {funcName, argIndex};
	return 0 == g_NonElidableArgs.count(key);
}

bool elidedImpliesRead(std::string& funcName, unsigned int argIndex)
{
	FuncArgindexPair key = {funcName, argIndex};
	return 0 != g_ReadForcingArgs.count(key);
}

#endif

// UNSAFE! relies on the funcName/argIndex pair to be in the map
static std::string nonElidableArgName(std::string& funcName, unsigned int argIndex)
{
	FuncArgindexPair key = {funcName, argIndex};
	return g_NonElidableArgs[key];
}

// For tracing the elided argument stack
static  std::string eas_tab = "";

static const char* ElidedArgumentStateToStr(int state)
{
	switch (state) {
		case EAS_STATE_INITIAL:
			return "INITIAL";
		case EAS_STATE_WAITING_FOR_OPEN_BRACKET:
			return "Looking for opening bracket";
		case EAS_STATE_WAITING_FOR_FIRST_COMMA:
			return "Looking for first comma";
		case EAS_STATE_WAITING_FOR_MORE_ARGS:
			return "Looking for more args";
		default:
		{
			std::string err = "Invalid Elided Argument State - " + std::to_string(state);
			MYTHROW(err);
		}
	}
}

void ElidedArgumentStack::NoticeFunction(PFunction pFunc)
{
	m_FunctionStack.push(pFunc);
	TRACE_ALUCOMP << eas_tab << "- Processing function `" << 
		pFunc->getName() << "` looking for elided arguments\n";
	eas_tab += "  ";
	m_StateStack.push(m_State);
	m_State = EAS_STATE_WAITING_FOR_OPEN_BRACKET;
}
	
void ElidedArgumentStack::NoticeOpenParenthesis()
{
	if (m_State != EAS_STATE_WAITING_FOR_OPEN_BRACKET) {
		TRACE_ALUCOMP << eas_tab << "- Noticed open parenthesis in state `" << 
			ElidedArgumentStateToStr(m_State) << "` - ignoring.\n";
		return;
	}
	TRACE_ALUCOMP << eas_tab << "- Noticed opening bracket for function\n";
	m_State = EAS_STATE_WAITING_FOR_FIRST_COMMA;
}

void ElidedArgumentStack::NoticeComma()
{
	if (m_State != EAS_STATE_WAITING_FOR_FIRST_COMMA && m_State != EAS_STATE_WAITING_FOR_MORE_ARGS) {
		TRACE_ALUCOMP << eas_tab << "- Noticed comma in state " << 
			ElidedArgumentStateToStr(m_State) << "` - ignoring.\n";
		return;
	}
	if (m_State == EAS_STATE_WAITING_FOR_FIRST_COMMA) {
		TRACE_ALUCOMP <<eas_tab << "- Noticed the first comma in function arglist";	
	} else {
		TRACE_ALUCOMP << eas_tab << "- Noticed a comma in function arglist";
	}
	m_State = EAS_STATE_WAITING_FOR_MORE_ARGS;
}

void ElidedArgumentStack::ReportElision(bool bElided)
{
	MYASSERT(!m_FunctionStack.empty());
    auto& pFunc = m_FunctionStack.top();
	if (bElided && !mayBeElided(pFunc->getName(), pFunc->currentReportedArguments()+1)) {
		std::string err = "Argument " + std::to_string(pFunc->currentReportedArguments()+1) + " (" +
			nonElidableArgName(pFunc->getName(), pFunc->currentReportedArguments()+1) +
			") of function " + pFunc->getName() + " may not be elided";
		MYTHROW(err);
	}
    if TRACING_ALU_COMPILE {
        auto& strm = traceStream();
        bool bReadRequired = pFunc->requiresRead();
        pFunc->argElided(bElided);
        strm << eas_tab << "- Argument " << pFunc->currentReportedArguments();
		strm << " of function `" << pFunc->getName() << "` was " <<
            (bElided ? "elided" : "not elided"); 
        // Check if requires Read changed
        if (!bReadRequired && m_FunctionStack.top()->requiresRead()) {
            strm << "; reading input will be forced.\n";
        } else {
            strm << "\n";
        }
    } else {
        pFunc->argElided(bElided);
    }	
}

void ElidedArgumentStack::NoticeCloseParenthesis()
{
	MYASSERT(!m_FunctionStack.empty() && !m_StateStack.empty());
	MYASSERT(m_FunctionStack.top()->allElidedArgsReported());
	TRACE_ALUCOMP << eas_tab << "- Finished processing function " << m_FunctionStack.top()->getName() << " looking for elided arguments\n";
	m_FunctionStack.pop();
	eas_tab.erase(m_FunctionStack.size()*2);
	m_State = m_StateStack.top();
	m_StateStack.pop();
}

unsigned int ElidedArgumentStack::currentCoveredArgs()
{
	MYASSERT(!m_FunctionStack.empty());
	return m_FunctionStack.top()->currentReportedArguments();
}
