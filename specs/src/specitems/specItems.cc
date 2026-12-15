#include "utils/platform.h"
#include "utils/ErrorReporting.h"
#include "utils/trace.h"
#include "processing/Config.h"
#include "specItems.h"

ALUCounters g_counters;

int g_stop_stream = STOP_STREAM_ALL;
char g_printonly_rule = PRINTONLY_PRINTALL;
bool g_keep_suppressed_record = false;

extern uint64_t g_readRecordCounter;
unsigned int g_WhileGuardLimit = 5000;

unsigned int g_forwardContext = 0;
unsigned int g_backwardContext = 0;

struct predicateStackItem {
	PConditionItem pred;
	unsigned int   argIndex;
};

itemGroup::itemGroup()
{
	m_items.clear();
	bNeedRunoutCycle = false;
	bNeedRunoutCycleFromStart = false;
	bFoundSelectSecond = false;
}

itemGroup::~itemGroup()
{
	while (!m_items.empty()) {
		PItem pItem = m_items[0];
		m_items.erase(m_items.begin());
	}
}

void itemGroup::addItem(PItem pItem)
{
	m_items.insert(m_items.end(), pItem);
}

void itemGroup::addItemBeforeEof(PItem pItem, size_t start)
{
	auto iter = m_items.begin();
	while (m_items.end() != iter && (*iter)->originalIndex() < start) {
		iter++;
	}

	while (m_items.end() != iter) {
		PTokenItem pTok = std::dynamic_pointer_cast<TokenItem>(*iter);
		if (pTok && (TokenListType__EOF == pTok->getToken()->Type())) {
			break;
		}
		iter++;
	}
	m_items.insert(iter, pItem);
}

unsigned int g_currentTokenArgIndex = 0;

bool CheckValiditySetStatement(std::string& setSpec)
{
	ALUCounterKey k;
	AluAssnOperator assOp;
	AluVec aVec, rpnVec;

	if (false==parseAluStatement(setSpec, k, &assOp, aVec)) {
		return false;
	}

	return convertAluVecToPostfix(aVec, rpnVec, true);
}

static void Strip(std::string& s)
{
	while (!s.empty() && std::isspace(s[0])) {
		s.erase(0,1);
	}
	while (!s.empty() && std::isspace(s.back())) {
		s.erase(s.size()-1);
	}
}

static std::string MissingOutputAfterMessage(TokenListTypes type, unsigned int argIndex)
{
	std::string tokenName = (TokenListType__REDO == type) ? "REDO" : "EOF";
	return tokenName + " at index " + std::to_string(argIndex)
		+ " must be followed by output-producing spec units";
}

static void ValidateRedoAndEOFPlacement(const std::vector<PItem>& items)
{
	struct placementState {
		bool waitingForOutput;
		bool sawOutputBeforeRedo;
		bool sawDataBeforeEOF;
		TokenListTypes pendingTokenType;
		unsigned int pendingArgIndex;
	};

	placementState stateStack[MAX_DEPTH_CONDITION_STATEMENTS];
	unsigned int stateStackIdx = 0;
	stateStack[stateStackIdx] = {false, false, false, TokenListType__DUMMY, 0};

	for (PItem pItem : items) {
		PConditionItem pCond = std::dynamic_pointer_cast<ConditionItem>(pItem);
		if (pCond) {
			switch (pCond->pred()) {
			case ConditionItem::PRED_THEN:
			case ConditionItem::PRED_DO:
				MYASSERT_WITH_MSG((stateStackIdx+1)<MAX_DEPTH_CONDITION_STATEMENTS, "Too many nested conditions");
				stateStackIdx++;
				stateStack[stateStackIdx] = stateStack[stateStackIdx-1];
				break;
			case ConditionItem::PRED_DONE:
			case ConditionItem::PRED_ENDIF:
				MYASSERT_WITH_MSG(stateStackIdx>0, "Too many ends of conditions");
				if (stateStack[stateStackIdx].waitingForOutput) {
					std::string err = MissingOutputAfterMessage(stateStack[stateStackIdx].pendingTokenType,
						stateStack[stateStackIdx].pendingArgIndex);
					MYTHROW(err);
				}
				stateStack[stateStackIdx-1] = stateStack[stateStackIdx];
				stateStackIdx--;
				break;
			default:
				break;
			}
		}

		PTokenItem pToken = std::dynamic_pointer_cast<TokenItem>(pItem);
		if (pToken && TokenListType__REDO==pToken->getToken()->Type()) {
			if (!stateStack[stateStackIdx].sawOutputBeforeRedo) {
				std::string err = "REDO at index " + std::to_string(pToken->getToken()->argIndex())
					+ " must follow spec units that produce output";
				MYTHROW(err);
			}
			stateStack[stateStackIdx].waitingForOutput = true;
			stateStack[stateStackIdx].sawOutputBeforeRedo = false;
			stateStack[stateStackIdx].sawDataBeforeEOF = false;
			stateStack[stateStackIdx].pendingTokenType = TokenListType__REDO;
			stateStack[stateStackIdx].pendingArgIndex = pToken->getToken()->argIndex();
			continue;
		}

		if (pToken && TokenListType__EOF==pToken->getToken()->Type()) {
			if (!stateStack[stateStackIdx].sawDataBeforeEOF) {
				std::string err = "EOF at index " + std::to_string(pToken->getToken()->argIndex())
					+ " must follow spec units that produce output or set variables";
				MYTHROW(err);
			}
			stateStack[stateStackIdx].waitingForOutput = true;
			stateStack[stateStackIdx].pendingTokenType = TokenListType__EOF;
			stateStack[stateStackIdx].pendingArgIndex = pToken->getToken()->argIndex();
			continue;
		}

		if (pItem->producesOutput()) {
			if (stateStack[stateStackIdx].waitingForOutput) {
				stateStack[stateStackIdx].waitingForOutput = false;
				stateStack[stateStackIdx].pendingTokenType = TokenListType__DUMMY;
				stateStack[stateStackIdx].pendingArgIndex = 0;
			}
			stateStack[stateStackIdx].sawOutputBeforeRedo = true;
		}

		if (pItem->countsBeforeEOF()) {
			stateStack[stateStackIdx].sawDataBeforeEOF = true;
		}
	}

	if (stateStack[stateStackIdx].waitingForOutput) {
		std::string err = MissingOutputAfterMessage(stateStack[stateStackIdx].pendingTokenType,
			stateStack[stateStackIdx].pendingArgIndex);
		MYTHROW(err);
	}
}

std::vector<std::string> SplitSetSpecification(std::string setSpec)
{
	while (setSpec.size() >= 2 && setSpec[0]=='(' && setSpec[setSpec.size()-1]==')') {
		setSpec.erase(setSpec.size()-1);
		setSpec.erase(0,1);
	}
	std::vector<std::string> ret;
	std::string oneItem;
	auto pos = setSpec.find(";");
	while (pos != std::string::npos) {
		oneItem += setSpec.substr(0,pos);
		MYASSERT(oneItem.size()>0);
		bool bIsValid;
		try {
			bIsValid = CheckValiditySetStatement(oneItem);
		}
		catch(const SpecsException&) {
			bIsValid = false;
		}
		if (bIsValid) {
			Strip(oneItem);
			ret.push_back(oneItem);
			setSpec.erase(0,pos+1);
			pos = setSpec.find(";");
			oneItem.clear();
		} else {
			setSpec.erase(0,pos+1);
			oneItem += ';';
			pos = setSpec.find(";");
		}
	}
	if (!oneItem.empty()) {
		setSpec = oneItem+setSpec;
	}
	Strip(setSpec);
	ret.push_back(setSpec);
	return ret;
}

static std::string tokenRangeTrace(unsigned int start, unsigned int finish)
{
	if (start==finish) return std::string("- Token ") + std::to_string(start);
	return std::string("- Tokens ") + std::to_string(start) + "-" + std::to_string(finish);
}

#define TRACE_COMP_TOKEN  TRACE_COMP << tokenRangeTrace(startIndex, index-1) \
			<< " (" << TokenListType__2str(tokenVec[startIndex].Type()) \
			<< "): "
void itemGroup::Compile(std::vector<Token> &tokenVec, unsigned int& index)
{
	predicateStackItem predicateStack[MAX_DEPTH_CONDITION_STATEMENTS];
	unsigned int predicateStackIdx = 0;
	bool bGrepModeExtraTokens = false;

	TRACE_COMP << "\n### Generating Spec Units from Tokens\n\nProcessing " << tokenVec.size() << " tokens:\n";

	while (index < tokenVec.size()) {
		unsigned int startIndex = index;
		g_currentTokenArgIndex = tokenVec[index].argIndex();
		switch (tokenVec[index].Type()) {
		case TokenListType__EOF:
			TRACE_COMP_TOKEN << "Requiring run-out cycle\n";
			bNeedRunoutCycle = true;
		case TokenListType__FIELDSEPARATOR:
		case TokenListType__WORDSEPARATOR:
		case TokenListType__PAD:
		case TokenListType__READ:
		case TokenListType__READSTOP:
		case TokenListType__WRITE:
		case TokenListType__UNREAD:
		case TokenListType__REDO:
		case TokenListType__SCRATCH:
		case TokenListType__NOWRITE:
		case TokenListType__ABEND:
		case TokenListType__CONTINUE:
		{
			auto pItem = std::make_shared<TokenItem>(tokenVec[index++]);
			addItem(pItem);
			TRACE_COMP_TOKEN << "Adding Generic Token " << pItem->Debug() << "\n";
			break;
		}
			/* check here for other types of items, whether plainItem, ifGroup, whileGroup */
		case TokenListType__RANGELABEL:
		case TokenListType__RANGE:
		case TokenListType__WORDRANGE:
		case TokenListType__FIELDRANGE:
		case TokenListType__LITERAL:
		case TokenListType__SUBSTRING:
		case TokenListType__NUMBER:
		case TokenListType__TODCLOCK:
		case TokenListType__DTODCLOCK:
		case TokenListType__TIMEDIFF:
		case TokenListType__ID:
		case TokenListType__OUTREC:
		case TokenListType__PRINT:
		{
			auto pItem = std::make_shared<DataField>();
			pItem->parse(tokenVec, index);
			if (pItem->forcesRunoutCycle()) {
				bNeedRunoutCycleFromStart = bNeedRunoutCycle = true;
			}
			TRACE_COMP_TOKEN << "Adding Data Field " << pItem->Debug() << "\n";
			addItem(pItem);
			break;
		}
		case TokenListType__SET:
		{
			MYASSERT(index < tokenVec.size());
			try {
				std::vector<std::string> vec = SplitSetSpecification(tokenVec[index].Literal());
				for (auto& s : vec) {
					auto pItem = std::make_shared<SetItem>(s);
					TRACE_COMP_TOKEN << "Adding SET item " << pItem->Debug() << "\n";
					addItem(pItem);
				}
				index++;
			} catch(const SpecsException& e) {
				if (g_bVerbose) {
					std::cerr << "While parsing statement, got: " << e.what(true) << "\n";
				}
				std::string err = "Error in statement in "+ tokenVec[index].HelpIdentify();
				MYTHROW(err);
			}
			break;
		}
		case TokenListType__SKIPUNTIL:
		case TokenListType__SKIPWHILE:
		{
			try {
				auto pItem = std::make_shared<SkipItem>(tokenVec[index].Literal(), (tokenVec[index].Type()==TokenListType__SKIPUNTIL));
				index++;
				addItem(pItem);
				TRACE_COMP_TOKEN << "Adding SKIP unit " << pItem->Debug() << "\n";
			} catch(const SpecsException& e) {
				if (g_bVerbose) {
					std::cerr << "While parsing statement, got: " << e.what(true) << "\n";
				}
				std::string err = "Error in statement in "+ tokenVec[index].HelpIdentify();
				MYTHROW(err);
			}
			break;
		}
		case TokenListType__IF:
		{
			if ((index+1) == tokenVec.size() && tokenVec[index].Literal().length() > 0) {
				// GREP mode - specification ends with "IF (condition)", so need to add
				// THEN and a universal range.
				tokenVec.insert(tokenVec.end(), Token(TokenListType__THEN, nullptr, "", index+2, "then"));
				tokenVec.insert(tokenVec.end(), Token(TokenListType__RANGE,
						GetUniversalRange(), "", index+3, "1-*"));
				bGrepModeExtraTokens = true;
			}
			/* intentional fall-through */
		}
		case TokenListType__ELSEIF:
		case TokenListType__WHILE:
		case TokenListType__ASSERT:
		{
			MYASSERT(index < tokenVec.size());
			if (TokenListType__WHILE == tokenVec[index].Type()) {
				if (index + 1 >= tokenVec.size() || TokenListType__DO != tokenVec[index+1].Type()) {
					std::string err = "Missing DO after WHILE at index " + std::to_string(tokenVec[index].argIndex());
					if (tokenVec[index].Literal().length() > 0) {
						err += " with condition \"" + tokenVec[index].Literal() + "\"";
					}
					MYTHROW(err);
				}
			} else if (TokenListType__ASSERT != tokenVec[index].Type()) {
				if (index + 1 >= tokenVec.size() || TokenListType__THEN != tokenVec[index+1].Type()) {
					std::string err = "Missing THEN after IF at index " + std::to_string(tokenVec[index].argIndex());
					if (tokenVec[index].Literal().length() > 0) {
						err += " with condition \"" + tokenVec[index].Literal() + "\"";
					}
					MYTHROW(err);
				}
			}
			try {
				auto pItem = std::make_shared<ConditionItem>(tokenVec[index].Literal());
				if (TokenListType__IF == tokenVec[index].Type()) {
					MYASSERT_WITH_MSG((predicateStackIdx+1)<MAX_DEPTH_CONDITION_STATEMENTS, "Too many nested conditions");
					predicateStack[predicateStackIdx].pred = pItem;
					predicateStack[predicateStackIdx].argIndex = tokenVec[index].argIndex();
					predicateStackIdx++;
				}
				else if (TokenListType__ELSEIF == tokenVec[index].Type()) {
					pItem->setElseIf();
				}
				else if (TokenListType__WHILE == tokenVec[index].Type()) {
					pItem->setWhile();
					MYASSERT_WITH_MSG((predicateStackIdx+1)<MAX_DEPTH_CONDITION_STATEMENTS, "Too many nested conditions");
					predicateStack[predicateStackIdx].pred = pItem;
					predicateStack[predicateStackIdx].argIndex = tokenVec[index].argIndex();
					predicateStackIdx++;
				}
				else if (TokenListType__ASSERT == tokenVec[index].Type()) {
					pItem->setAssert();
				}

				if (pItem->forcesRunoutCycle()) {
					bNeedRunoutCycleFromStart = bNeedRunoutCycle = true;
				}
				index++;
				addItem(pItem);
				TRACE_COMP_TOKEN << "Adding Condition unit " << pItem->Debug() << "\n";
				if (bGrepModeExtraTokens) {
					TRACE_COMP << "- Inserted 2 more tokens for the elided `THEN` and universal range\n";
					bGrepModeExtraTokens = false;
				}
			} catch (const SpecsException& e) {
				if (g_bVerbose) {
					std::cerr << "While parsing conditional expression, got: " << e.what(true) << "\n";
				}
				std::string err = "Error in conditional expression " + tokenVec[index].HelpIdentify();
				MYTHROW(err);
			}
			break;
		}
		case TokenListType__THEN:
		{
			auto pItem = std::make_shared<ConditionItem>(ConditionItem::PRED_THEN);
			index++;
			addItem(pItem);
			TRACE_COMP_TOKEN << "Adding Condition unit " << pItem->Debug() << "\n";
			break;
		}
		case TokenListType__ELSE:
		{
			auto pItem = std::make_shared<ConditionItem>(ConditionItem::PRED_ELSE);
			index++;
			addItem(pItem);
			TRACE_COMP_TOKEN << "Adding Condition unit " << pItem->Debug() << "\n";
			break;
		}
		case TokenListType__ENDIF:
		{
			if (0 == predicateStackIdx) {
				std::string err = "ENDIF without IF at index " + std::to_string(tokenVec[index].argIndex());
				MYTHROW(err);
			}
			// Pop a value from the predicate stack. Should be an IF
			predicateStackIdx--;
			if (ConditionItem::PRED_IF != predicateStack[predicateStackIdx].pred->pred()) {
				std::string err = "Mismatched predicates: ENDIF at index " +
						std::to_string(tokenVec[index].argIndex()) +
						" does not match " + predicateStack[predicateStackIdx].pred->Debug() +
						" at index " + std::to_string(predicateStack[predicateStackIdx].argIndex);
				MYTHROW(err);
			}
			auto pItem = std::make_shared<ConditionItem>(ConditionItem::PRED_ENDIF);
			index++;
			addItem(pItem);
			TRACE_COMP_TOKEN << "Adding Condition unit " << pItem->Debug() << "\n";
			break;
		}
		case TokenListType__DO:
		{
			auto pItem = std::make_shared<ConditionItem>(ConditionItem::PRED_DO);
			index++;
			addItem(pItem);
			TRACE_COMP_TOKEN << "Adding Condition unit " << pItem->Debug() << "\n";
			break;
		}
		case TokenListType__DONE:
		{
			if (0 == predicateStackIdx) {
				std::string err = "DONE without WHILE at index " + std::to_string(tokenVec[index].argIndex());
				MYTHROW(err);
			}
			// Pop a value from the predicate stack. Should be an IF
			predicateStackIdx--;
			if (ConditionItem::PRED_WHILE != predicateStack[predicateStackIdx].pred->pred()) {
				std::string err = "Mismatched predicates: DONE at index " +
						std::to_string(tokenVec[index].argIndex()) +
						" does not match " + predicateStack[predicateStackIdx].pred->Debug() +
						" at index " + std::to_string(predicateStack[predicateStackIdx].argIndex);
				MYTHROW(err);
			}
			auto pItem = std::make_shared<ConditionItem>(ConditionItem::PRED_DONE);
			index++;
			addItem(pItem);
			TRACE_COMP_TOKEN << "Adding Condition unit " << pItem->Debug() << "\n";
			break;
		}
		case TokenListType__BREAK:
		{
			MYASSERT_WITH_MSG(!tokenVec[index].Literal().empty(), "Empty BREAK literal");
			auto pItem = std::make_shared<BreakItem>(tokenVec[index].Literal()[0]);
			index++;
			addItem(pItem);
			TRACE_COMP_TOKEN << "Adding BREAK unit " << pItem->Debug() << "\n";
			break;
		}
		case TokenListType__SELECT:
		{
			auto pItem = std::make_shared<SelectItem>(tokenVec[index].Literal(), false /* bIsOutput */);
			index++;
			addItem(pItem);
			TRACE_COMP_TOKEN << "Adding SELECT unit " << pItem->Debug() << "\n";
			if (pItem->isSelectSecond()) setRegularRunAtEOF();
			break;
		}
		case TokenListType__OUTSTREAM:
		{
			auto pItem = std::make_shared<SelectItem>(tokenVec[index].Literal(), true /* bIsOutput */);
			index++;
			addItem(pItem);
			TRACE_COMP_TOKEN << "Adding OUTSTREAM unit " << pItem->Debug() << "\n";
			break;
		}
		case TokenListType__SPLITW:
		case TokenListType__SPLITF:
		{
			// Check for nested splits
			for (auto& item : m_items) {
				auto pSplitItem = std::dynamic_pointer_cast<SplitItem>(item);
				if (pSplitItem) {
					std::string err = "Nested SPLITW/SPLITF is not allowed at index " + std::to_string(tokenVec[index].argIndex());
					MYTHROW(err);
				}
			}
			
			bool isField = (TokenListType__SPLITF == tokenVec[index].Type());
			auto pItem = std::make_shared<SplitItem>(isField);
			index++;
			pItem->parse(tokenVec, index);
			addItem(pItem);
			TRACE_COMP_TOKEN << "Adding Split unit " << pItem->Debug() << "\n";
			break;
		}
		case TokenListType__CONTEXT:
		{
			if (tokenVec[index].Literal().empty()) {
				std::string err = "CONTEXT at index " + std::to_string(tokenVec[index].argIndex()) +
					" must be followed by an integer offset";
				MYTHROW(err);
			}
			int offset = std::stoi(tokenVec[index].Literal());
			auto pItem = std::make_shared<ContextItem>(offset);
			addItem(pItem);
			if (offset > 0 && (unsigned int)offset > g_forwardContext)
				g_forwardContext = (unsigned int)offset;
			if (offset < 0 && (unsigned int)(-offset) > g_backwardContext)
				g_backwardContext = (unsigned int)(-offset);
			index++;
			TRACE_COMP_TOKEN << "Adding CONTEXT unit " << pItem->Debug() << "\n";
			break;
		}
		case TokenListType__REQUIRES:
		{
			if (!configSpecLiteralExists(tokenVec[index].Literal())) {
				std::string err = "Missing required configured literal <" + tokenVec[index].Literal() + ">";
				MYTHROW(err);
			}
			index++;
			TRACE_COMP_TOKEN << "Requiring literal `" <<  tokenVec[index].Literal()
					<< "` which exists: " << configSpecLiteralGet(tokenVec[index].Literal()) << "\n";
			break;
		}
		case TokenListType__STOP:
		{
			MYASSERT_WITH_MSG(index==0,"STOP condition is only valid as the first token in the specification");
			if (tokenVec[index].Literal()=="all") {
				g_stop_stream = STOP_STREAM_ALL;
			} else if (tokenVec[index].Literal()=="any") {
				g_stop_stream = STOP_STREAM_ANY;
			} else {
				try {
					g_stop_stream = std::stoi(tokenVec[index].Literal());
				} catch (std::invalid_argument&) {
					std::string err = "STOP condition requires a parameter: ANYEOF, ALLEOF, or a valid input stream. Got <" +
							tokenVec[index].Literal() + ">";
					MYTHROW(err);
				}
			}
			std::string err = "Input stream "+tokenVec[index].Literal()+" from STOP condition is not defined";
			MYASSERT_WITH_MSG(inputStreamIsDefined(g_stop_stream), err);
			index++;
			TRACE_COMP_TOKEN << "Setting a stop for " << StopStreamToStr(g_stop_stream) << "\n";
 			break;
		}
		case TokenListType__PRINTONLY:
		{
			MYASSERT_WITH_MSG(index==0 || (index==1 && tokenVec[0].Type()==TokenListType__STOP), \
					"PRINTONLY instruction is only valid as the first token or following a STOP");
			if (tokenVec[index].Literal()=="EOF") {
				g_printonly_rule = PRINTONLY_EOF;
			} else {
				MYASSERT_WITH_MSG(!tokenVec[index].Literal().empty(), "Empty PRINTONLY literal");
				char c = tokenVec[index].Literal()[0];
				MYASSERT_WITH_MSG((c>='a' && c<='z') || (c>='A' && c<='Z'), \
						"PRINTONLY instruction must specify EOF or a valid break level - an uppercase or lowercase letter");
				g_printonly_rule = c;
			}
			index++;
			if (g_printonly_rule==PRINTONLY_EOF) {
				TRACE_COMP_TOKEN << "Printing only at run-out cycle\n";
			} else {
				TRACE_COMP_TOKEN << "Printing only at break level " << std::to_string(g_printonly_rule) << "\n";
			} 
			break;
		}
		case TokenListType__KEEP:
		{
			MYASSERT_WITH_MSG(index>0 && tokenVec[index-1].Type()==TokenListType__PRINTONLY, \
					"KEEP must follow a PRINTONLY unit");
			g_keep_suppressed_record = true;
			index++;
			TRACE_COMP_TOKEN << "Keeping suppressed records between cycles.\n";
			break;
		}
		default:
			std::string err = std::string("Unhandled token type ")
				+ TokenListType__2str(tokenVec[index].Type())
				+ " at argument " + std::to_string(tokenVec[index].argIndex());
			MYTHROW(err);
		}
	}

	// Fill in missing trailing predicates
	bool bAddedMissingPredicate;

	do {
		bAddedMissingPredicate = false;
		if (predicateStackIdx > 0) {
			unsigned int _start;
			switch (predicateStack[predicateStackIdx-1].pred->pred()) {
				case ConditionItem::PRED_IF:
					predicateStackIdx--;
					_start = predicateStack[predicateStackIdx].argIndex;
					addItemBeforeEof(std::make_shared<ConditionItem>(ConditionItem::PRED_ENDIF), _start);
					TRACE_COMP << "- Adding implied predicate ENDIF to IF condition at argIndex " 
							<< _start - 1 << "\n";
					bAddedMissingPredicate = true;
#ifdef DEBUG
					if (g_bVerbose) std::cerr << "specs: Adding an ENDIF\n";
#endif
					break;
				case ConditionItem::PRED_WHILE:
					predicateStackIdx--;
					_start = predicateStack[predicateStackIdx].argIndex;
					addItemBeforeEof(std::make_shared<ConditionItem>(ConditionItem::PRED_DONE), _start);
					TRACE_COMP << "- Adding implied predicate DONE to WHILE condition at argIndex " 
							<< _start - 1 << "\n";
					bAddedMissingPredicate = true;
#ifdef DEBUG
					if (g_bVerbose) std::cerr << "specs: Adding a DONE\n";
#endif
					break;
				default:
					break;
			}
		}
	} while (bAddedMissingPredicate);

	if (predicateStackIdx > 0) {
		predicateStackIdx--;
		std::string err = "Predicate " + predicateStack[predicateStackIdx].pred->Debug() +
				" at index " + std::to_string(predicateStack[predicateStackIdx].argIndex) +
				" is not terminated";
		MYTHROW(err);
	}

	ValidateRedoAndEOFPlacement(m_items);

	if TRACING_SPECS_COMPILE {
		traceStream() << "\n### The Spec Unit Group\n\n| # | Type | Content |\n|---|---|---|\n";
		unsigned int idx = 0;
		for (auto& pItem : m_items) {
			traceStream() << "| " << idx++ << " | " << pItem->Type() << " | " << pItem->Debug() << " |\n";
		}
	}
}

std::string itemGroup::Debug()
{
	std::string ret = "itemGroup has " + std::to_string(m_items.size()) + " items:\n";
	int idx = 1;
	for (std::vector<PItem>::iterator it = m_items.begin(); it != m_items.end(); it++, idx++) {
		PItem pIt = *it;
		ret += std::to_string(idx) + ". ";
		ret += pIt->Debug();
		ret += "\n";
	}

	return ret;
}

bool itemGroup::processDo(StringBuilder& sb, ProcessingState& pState, Reader* pRd, classifyingTimer& tmr, unsigned int& rdrCounter)
{
	bool bSomethingWasDone = false;
	size_t i = 0;
	PSpecString ps; // Used for processing READ and READSTOP tokens
	bool processingContinue = true;
	bool suspendUntilBreak = false;
	PSplitItem activeSplitItem = nullptr;
	size_t splitPosition = 0;

	TRACE_RUN << "\n### Processing";

	if (pState.isRunOut()) {
		TRACE_RUN << " -  the run-out cycle\n";
		// Find the EOF token
		for ( ; !bNeedRunoutCycleFromStart && i < m_items.size() && !bFoundSelectSecond; i++) {
			PTokenItem pTok = std::dynamic_pointer_cast<TokenItem>(m_items[i]);
			if (pTok && (TokenListType__EOF == pTok->getToken()->Type())) {
				i++;  // So we start with the one after the EOF
				break;
			}
		}
	} else TRACE_RUN << "\n";

	processingContinue = true;
	do {
		for ( ; processingContinue && i<m_items.size(); i++) {
		if (pState.inputStreamHasChanged()) {
			multiReader* pmRead = dynamic_cast<multiReader*>(pRd);
			MYASSERT_WITH_MSG(nullptr != pmRead, "Stream selected in non-multi-stream specification");
			pState.setFirst();
			PSpecString ps = pState.currRecord();
			pmRead->selectStream(pState.getActiveInputStream(), &ps);
			TRACE_RUN << " \n**NOTE:** Replacing input stream to " << pState.getActiveInputStream() << "\n";
			pState.resetInputStreamFlag();
			pState.setStringInPlace(ps);
		}
		PItem pit = m_items[i];
		TRACE_RUN << "\n" << TRACE_BULLET_YELLOW_STAR << " **Spec Unit " << i << "** - `" << pit->Debug() << "`  \n";
		if (!pit->ApplyUnconditionally() && !pState.needToEvaluate()) {
			TRACE_RUN << "**Skipping** because " << pState.whyNotEvaluate() << ".\n";
			continue;
		}
		if (suspendUntilBreak && !pit->isBreak()) {
			TRACE_RUN << "Skipping because Spec Unit is suspended pending a break\n";
			continue;
		}
		if (pit->isBreak()) {
			suspendUntilBreak = false;
		}

		ApplyRet aRet = pit->apply(pState, &sb);
		switch (aRet) {
		case ApplyRet__ContinueWithDataWritten:
			bSomethingWasDone = true;
			TRACE_RUN << "data written. Going on. Output record is now:  \n" << PS2MD(sb.outputRecord(),"outrec");
			break;
		case ApplyRet__Continue:
			TRACE_RUN << "going on.\n";
			break;
		case ApplyRet__Write:
			if TRACING_SPECS_RUN {
				auto& strm = traceStream();
				strm << "write requested...";
				if (pState.shouldWrite()) strm << "should write, ";
				if (pState.printSuppressed(g_printonly_rule)) strm << "print suppressed. ";
			}
			if (pState.shouldWrite() && !pState.printSuppressed(g_printonly_rule)) {
				if (bSomethingWasDone) {
					TRACE_RUN << " At WRITE unit, writing output record:  \n" << 
						PS2MD(sb.outputRecord(), "OUTPUT", TRACE_BULLET_RED_FLAME);
					pState.getCurrentWriter()->Write(sb.GetString(), tmr);
				} else {
					TRACE_RUN << "Printing an empty string\n";
					pState.getCurrentWriter()->Write(mkSpecString(), tmr);
				}
			}
			else TRACE_RUN << "\n";
			bSomethingWasDone = false;
			break;
		case ApplyRet__ReDo:
			if (bSomethingWasDone) {
				TRACE_RUN << "moving the output to be the new current record:  \n" << PS2MD(sb.outputRecord(),"CURRENT");				
				ps = sb.GetString();
				bSomethingWasDone = false;
			} else {
				TRACE_RUN << "nothing was done, so setting the current record to an empty string.\n";
				ps = mkSpecString();
			}
			pState.setString(ps, false);
			pState.setFirst();
			break;
		case ApplyRet__Scratch:
			// Discard the output record built so far. Unlike REDO, nothing
			// about the input state is touched.
			sb.clear();
			bSomethingWasDone = false;
			TRACE_RUN << "Clearing the output record.\n";
			break;
		case ApplyRet__SkipToNext:
			processingContinue = false;
			TRACE_RUN << "Skipping.\n";
			break;
		case ApplyRet__Read:
		case ApplyRet__ReadStop:
		{
			MYASSERT_WITH_MSG(pState.getActiveInputStation() != STATION_SECOND, "Cannot READ or READSTOP during SELECT SECOND");
			ps = pRd->get(tmr, rdrCounter);
			if (!ps) {
				TRACE_RUN << "failed to read...";
				if (aRet==ApplyRet__Read) {
					ps = g_pOOBSpecString;
					TRACE_RUN << "Setting to the OOB string (empty)\n";
				} else {
					TRACE_RUN << "stop processing\n";
					processingContinue = false; // Stop processing if no extra record is available
				}
			} else {
				TRACE_RUN << "Reading record:  \n" << PS2MD(ps, "read", TRACE_BULLET_BLUE_DIAMOND);
				pState.incrementExtraReads();
			}
			pState.setString(ps, false);
			break;
		}
		case ApplyRet__EnterLoop:
			pState.pushLoop(int(i));
			TRACE_RUN << "entered loop.\n";
			break;
		case ApplyRet__DoneLoop:
			i = pState.getLoopStart() - 1;  // subtracting 1 because the for loop increments
			TRACE_RUN << "loop done.\n";
			break;
		case ApplyRet__EOF:
			processingContinue = false;
			TRACE_RUN << "\n";
			break;
		case ApplyRet__UNREAD:
			if (!pRd->hasRunDry()) {
				pRd->pushBack(pState.extractCurrentRecord());
				TRACE_RUN << "Pushed back current record; ";
			}
			TRACE_RUN << "\n";
			break;
		case ApplyRet__Break:
			suspendUntilBreak = true;
			TRACE_RUN << "\n";
			break;
		case ApplyRet__SplitStart:
		{
			auto pSplitItem = std::dynamic_pointer_cast<SplitItem>(pit);
			MYASSERT(pSplitItem);
			activeSplitItem = pSplitItem;
			splitPosition = i;
			bSomethingWasDone = true;
			TRACE_RUN << "\n";
			break;
		}
		case ApplyRet__SplitContinue:
			bSomethingWasDone = true;
			TRACE_RUN << "\n";
			break;
		default:
			std::string err = "Unexpected return code from TokenItem::apply: ";
			err += std::to_string(aRet);
			MYTHROW(err);
		}
	}
	
	// Check if we need to continue split iteration
	if (activeSplitItem && activeSplitItem->hasMorePieces()) {
		// Write current output record
		if (pState.shouldWrite() && !pState.printSuppressed(g_printonly_rule)) {
			TRACE_RUN << " At SPLIT unit, writing output record:  \n" << 
				PS2MD(sb.outputRecord(),"OUTPUT", TRACE_BULLET_RED_FLAME);
			pState.getCurrentWriter()->Write(sb.GetString(), tmr);
		}
		
		// Advance to next piece and restore prefix
		activeSplitItem->nextPiece();
		TRACE_RUN << "\n---\n\n### Cycle " << pState.getIterationCount() << " - SPLIT Piece " << 
			activeSplitItem->currentPieceIndex()+1 << "\n";
		activeSplitItem->restorePrefix(&sb);
		
		// Reset for next iteration - restart from the split item itself
		bSomethingWasDone = false;
		processingContinue = true;
		i = splitPosition;
	} else {
		// No more split pieces, clean up and exit loop
		if (activeSplitItem) {
			activeSplitItem->resetSplit();
			activeSplitItem = nullptr;
		}
		break;
	}

	} while (true);

	if (__builtin_expect(g_bDebugAluRun && g_bDebugSpecsRun, false) && traceStringsAccumulated()) {
		TRACE_RUN << "\nAll done. Here are the traces from ALU evaluations:\n";
		traceStream() << traceReturnAccumulatedStrings();
	}

	return bSomethingWasDone;
}

void itemGroup::process(StringBuilder& sb, ProcessingState& pState, Reader& rd, classifyingTimer& tmr)
{
	static time_t progressTick = 0;
	PSpecString ps;
	unsigned int readerCounter = 1;  // we only got 1.

	while ((ps=rd.get(tmr, readerCounter))) {
		pState.setString(ps);
		pState.setFirst();
		pState.incrementCycleCounter();

		TRACE_RUN << "\n## Cycle " << pState.getIterationCount() <<  "\n\n### The Record\n" << 
			 PS2MD(ps, "INPUT", TRACE_BULLET_BLUE_DIAMOND);

		if (g_bShowProgress && (time(nullptr)!=progressTick)) {
			progressTick = time(nullptr);
			auto pv = mkValue(pState.getRecordCount());
			auto pvstr = AluFunc_pretty(pv, nullptr, nullptr, nullptr);
			std::cerr << "\n\tspecs: Read " << pvstr->getStr() << " records.\n";
		}

		if (processDo(sb,pState, &rd, tmr, readerCounter)) {
			bool bPrintSuppressed = pState.printSuppressed(g_printonly_rule);
			if (bPrintSuppressed && g_keep_suppressed_record) {
				pState.resetNoWrite();
			} else {
				PSpecString pOutString = sb.GetString();
				if (!bPrintSuppressed && pState.shouldWrite()) {
					TRACE_RUN << "\n### At cycle end\n" << 
						PS2MD(pOutString, "OUTPUT", TRACE_BULLET_RED_FLAME);
					pState.getCurrentWriter()->Write(pOutString, tmr);
				} else {
					TRACE_RUN << "\n### At cycle end\nWriting is suppressed\n";
					pState.resetNoWrite();
				}
			}
		}

		if (DEFAULT_READER_IDX != pState.getActiveInputStream()) {
			pState.setStream(DEFAULT_READER_IDX);
		}
		pState.setActiveWriter(1);
	}

	MYASSERT(readerCounter==0);
	pState.setEOF();

	if (!bNeedRunoutCycle) {
		tmr.changeClass(timeClassDraining);
		return;
	}

	// run-out cycle
	pState.setString(nullptr);
	pState.setFirst();
	if (processDo(sb, pState, &rd, tmr, readerCounter)) {
		pState.getCurrentWriter()->Write(sb.GetString(), tmr);
	}

	tmr.changeClass(timeClassDraining);
}

bool itemGroup::readsLines()
{
	bool bInRedo[MAX_DEPTH_CONDITION_STATEMENTS];
	unsigned int bInRedoIdx = 0;
	bInRedo[bInRedoIdx] = false;
	for (PItem pItem : m_items) {
		// Check if we need to go up or down a level
		PConditionItem pCond = std::dynamic_pointer_cast<ConditionItem>(pItem);
		if (pCond) {
			switch (pCond->pred()) {
			case ConditionItem::PRED_THEN:
			case ConditionItem::PRED_DO:
				MYASSERT_WITH_MSG((bInRedoIdx+1)<MAX_DEPTH_CONDITION_STATEMENTS, "Too many nested conditions");
				bInRedoIdx++;
				bInRedo[bInRedoIdx] = bInRedo[bInRedoIdx-1];
				break;
			case ConditionItem::PRED_DONE:
			case ConditionItem::PRED_ENDIF:
				MYASSERT_WITH_MSG(bInRedoIdx>0, "Too many ends of conditions");
				bInRedoIdx--;
				break;
			default:
				break;
			}
		}

		// Check if we are starting a REDO so all ranges can be ignored.
		PTokenItem pToken = std::dynamic_pointer_cast<TokenItem>(pItem);
		if (pToken && TokenListType__REDO==pToken->getToken()->Type()) {
			bInRedo[bInRedoIdx] = true;
		}

		if (!bInRedo[bInRedoIdx] && pItem->readsLines()) return true;
	}
	return false;
}

Item::Item() : m_originalIndex(g_currentTokenArgIndex)  {}

std::string Item::debugOutputPlacement(size_t outStart, size_t maxLength, outputAlignment alignment, char tailLabel)
{
	std::string ret;
	if (outStart==LAST_POS_END) {
		if (tailLabel) {
			ret = ret + tailLabel + ":";
		} else {
			ret += "None";
		}
	} else {
		if (outStart==POS_SPECIAL_VALUE_NEXT) {
			ret += "Next";
		} else if (outStart==POS_SPECIAL_VALUE_NEXTWORD) {
			ret += "NextWord";
		} else if (outStart==POS_SPECIAL_VALUE_NEXTFIELD) {
			ret += "NextField";
		} else if (outStart==POS_SPECIAL_VALUE_COMPOSED) {
			ret += "Composed";
		} else {
			ret += std::to_string(outStart);
		}
		if (maxLength!=LAST_POS_END && outStart!=POS_SPECIAL_VALUE_COMPOSED) {
			ret += '.' + std::to_string(maxLength);
		}
	}

	switch (alignment) {
	case outputAlignmentCenter: ret += " (centered)"; break;
	case outputAlignmentRight:  ret += " (right)"; break;
	default: ;
	}
	return ret;
}

TokenItem::TokenItem(Token& t)
{
	mp_Token = std::make_shared<Token>(t);
}

TokenItem::~TokenItem()
{
	if (mp_Token) {
		mp_Token = nullptr;
	}
}

std::string TokenItem::Debug()
{
	return mp_Token->Debug();
}

ApplyRet TokenItem::apply(ProcessingState& pState, StringBuilder* pSB)
{
	TRACE_RUN << "Token **" << TokenListType__2str(mp_Token->Type()) << "**; ";
	switch (mp_Token->Type()) {
	case TokenListType__FIELDSEPARATOR:
		pState.setFSChars(mp_Token->Literal());
		return ApplyRet__Continue;
	case TokenListType__WORDSEPARATOR:
		pState.setWSChars(mp_Token->Literal());
		return ApplyRet__Continue;
	case TokenListType__PAD:
		pState.setPadChar(mp_Token->Literal()[0]);
		return ApplyRet__Continue;
	case TokenListType__NOWRITE:
		pState.setNoWrite();
		return ApplyRet__Continue;
	case TokenListType__ABEND: {
		std::string err = "ABEND: " + mp_Token->Literal();
		MYABEND(err);
	}
		return ApplyRet__Continue;
	case TokenListType__READ:
		return ApplyRet__Read;
	case TokenListType__READSTOP:
		return ApplyRet__ReadStop;
	case TokenListType__WRITE:
		return ApplyRet__Write;
	case TokenListType__EOF:
		TRACE_RUN << (pState.isEOF() ? "" : "not ") << "yet end-of-file; ";
		return pState.isEOF() ? ApplyRet__Continue : ApplyRet__EOF;
	case TokenListType__UNREAD:
		return ApplyRet__UNREAD;
	case TokenListType__REDO:
		return ApplyRet__ReDo;
	case TokenListType__SCRATCH:
		return ApplyRet__Scratch;
	case TokenListType__CONTINUE:
		return ApplyRet__SkipToNext;
	default:
		std::string err = "Unhandled TokenItem type " + TokenListType__2str(mp_Token->Type());
		MYTHROW(err);
	}
}

bool TokenItem::readsLines() {
	switch (mp_Token->Type()) {
	case TokenListType__READ:
	case TokenListType__READSTOP:
	case TokenListType__EOF:
		return true;
	default:
		return false;
	}
}


SetItem::SetItem(std::string& _statement)
{
	m_rawExpression = _statement;
	AluVec expr;
	MYASSERT(parseAluStatement(_statement, m_key, &m_oper, expr));
	MYASSERT(convertAluVecToPostfix(expr, m_RPNExpression, true));
}

SetItem::~SetItem()
{
}

ApplyRet SetItem::apply(ProcessingState& pState, StringBuilder* pSB)
{
	auto pAss = std::make_shared<AluAssnOperator>(m_oper);
	TRACE_RUN << "Counter " << m_key << " with value " << g_counters.getStrSafe(m_key) << 
		"; operator "  << m_oper._identify(true) << "; ";
	ALUPerformAssignment(m_key, pAss, m_RPNExpression, &g_counters, m_rawExpression);
	TRACE_RUN << "result " << g_counters.getStrSafe(m_key) << "; ";
	return ApplyRet__Continue;
}

bool SetItem::readsLines()
{
	return AluExpressionReadsLines(m_RPNExpression);
}

SkipItem::SkipItem(std::string& _statement, bool bIsUntil)
{
	m_rawExpression = _statement;
	m_bIsUntil = bIsUntil;
	m_bSatisfied = false;
	AluVec expr;
	MYASSERT(parseAluExpression(_statement, expr));
	MYASSERT(convertAluVecToPostfix(expr, m_RPNExpression, true));
}

SkipItem::~SkipItem()
{
}

ApplyRet SkipItem::apply(ProcessingState& pState, StringBuilder* pSB)
{
	if (m_bSatisfied) {
		TRACE_RUN << "Already satisfied; ";
		return ApplyRet__Continue;
	}

	PValue exprResult = evaluateExpression(m_RPNExpression, &g_counters, m_rawExpression, true);

	TRACE_RUN << "Expression evaluates to " << exprResult->getStr() << "; ";

	// The condition below covers both cases:
	//   - This is an UNTIL condition and the condition is TRUE
	//   - This is a WHILE condition and the condition is FALSE
	// In both cases, we're done skipping.
	if (exprResult->getBool() == m_bIsUntil) {
		m_bSatisfied = true;
		TRACE_RUN << "satisfied; ";
		return ApplyRet__Continue;
	}

	return ApplyRet__SkipToNext;
}

bool SkipItem::readsLines()
{
	return true;
}

ConditionItem::ConditionItem(std::string& _statement)
{
	m_pred = PRED_IF;
	m_rawExpression = _statement;
	AluVec expr;
	MYASSERT(parseAluExpression(_statement, expr));
	if (expressionIsAssignment(expr)) {
		PUnit aUnit = expr[0];
		auto pCounterUnit = std::dynamic_pointer_cast<AluUnitCounter>(aUnit);
		MYASSERT(nullptr != pCounterUnit);
		m_counter = pCounterUnit->getKey();
		aUnit = nullptr;
		m_assnOp = std::dynamic_pointer_cast<AluAssnOperator>(expr[1]);
		MYASSERT(nullptr != m_assnOp);
		expr.erase(expr.begin(), expr.begin()+2);
		m_isAssignment = true;
	} else {
		m_isAssignment = false;
	}
	MYASSERT(convertAluVecToPostfix(expr, m_RPNExpression, true));
}

ConditionItem::ConditionItem(ConditionItem::predicate _p) : m_counter(0), m_assnOp(nullptr)
{
	MYASSERT(_p != PRED_IF);
	m_isAssignment = false;
	m_pred = _p;
}

ConditionItem::~ConditionItem()
{
}

std::string ConditionItem::Debug()
{
	static const std::string sThen("THEN");
	static const std::string sElse("ELSE");
	static const std::string sEndIf("ENDIF");
	static const std::string sDo("DO");
	static const std::string sDone("DONE");

	switch(m_pred) {
	case PRED_THEN:
		return sThen;
	case PRED_ELSE:
		return sElse;
	case PRED_ENDIF:
		return sEndIf;
	case PRED_DO:
		return sDo;
	case PRED_DONE:
		return sDone;
	case PRED_IF: {
		std::string ret = "IF (" + m_rawExpression + ")";
		return ret;
	}
	case PRED_ELSEIF: {
		std::string ret = "ELSEIF (" + m_rawExpression + ")";
		return ret;
	}
	case PRED_WHILE: {
		std::string ret = "WHILE (" + m_rawExpression + ")";
		return ret;
	}
	case PRED_ASSERT: {
		std::string ret = "ASSERT " + m_rawExpression;
		return ret;
	}
	}
	return std::string(""); // Issue #14
}

void ConditionItem::setElseIf()
{
	MYASSERT(PRED_IF == m_pred);
	m_pred = PRED_ELSEIF;
}

void ConditionItem::setWhile()
{
	MYASSERT(PRED_IF == m_pred);
	m_pred = PRED_WHILE;
}

void ConditionItem::setAssert()
{
	MYASSERT(PRED_IF == m_pred);
	m_pred = PRED_ASSERT;
}

bool ConditionItem::evaluate()
{
	bool ret;
	if (m_isAssignment) {
		ALUPerformAssignment(m_counter, m_assnOp, m_RPNExpression, &g_counters, m_rawExpression);
		ret = g_counters.getPointer(m_counter)->getBool();
	} else {
		PValue exprResult = evaluateExpression(m_RPNExpression, &g_counters, m_rawExpression, true);
		ret = exprResult->getBool();
	}

	if (PRED_WHILE == m_pred && false == g_bNoWhileGuard) {
		if (ret) {
			if (whileGuardRecordCounter != g_readRecordCounter) {
				whileGuardCount = 0;
				whileGuardRecordCounter = g_readRecordCounter;
			} else {
				whileGuardCount++; 
			}
		} else {
			whileGuardCount = 0;
		}
	}

	return ret;
}

ApplyRet ConditionItem::apply(ProcessingState& pState, StringBuilder* pSB)
{
	ApplyRet ret = ApplyRet__Continue;

	switch (m_pred) {
	case PRED_IF: {
		if (pState.needToEvaluate()) {
			bool res = evaluate();
			pState.setCondition(res);
			TRACE_RUN << "IF condition evaluates to " << (res ? "true" : "false") << "; ";
		} else {
			TRACE_RUN << "IF condition observed without evaluation; ";
			pState.observeIf();
		}
		break;
	}
	case PRED_ASSERT: {
		if (pState.needToEvaluate() && !evaluate()) {
			std::string err = "ASSERTION failed: " + m_rawExpression;
			MYABEND(err);
		}
		TRACE_RUN << "ASSERTION succeeded; ";
		break;
	}
	case PRED_THEN:
		break;
	case PRED_ELSE:
		TRACE_RUN << "ELSE observed; ";
		pState.observeElse();
		break;
	case PRED_ELSEIF: {
		bool bNeedToEvaluate;
		TRACE_RUN << "ELSEIF observed; ";
		pState.observeElseIf(bNeedToEvaluate);
		if (bNeedToEvaluate) {
			bool res = evaluate();
			TRACE_RUN << "ELSEIF condition evaluates to " << (res ? "true" : "false") << "; ";
			pState.setCondition(res);
		}
		break;
	}
	case PRED_ENDIF:
		TRACE_RUN << "ENDIF observed; ";
		pState.observeEndIf();
		break;
	case PRED_WHILE: {
		if (pState.needToEvaluate()) {
			bool res = evaluate();
			TRACE_RUN << "WHILE condition evaluates to " << (res ? "true" : "false") << "; ";
			if (res) {
				ret = ApplyRet__EnterLoop;
				if (whileGuardCount > int(g_WhileGuardLimit)) {
					std::string err = "Potentially endless while-loop detected in Token "
						+ std::to_string(m_originalIndex+1) + " with condition <" + m_rawExpression
						+ "> - looped " + std::to_string(whileGuardCount) + " times.";
					MYTHROW(err);
				}
			} else {
				pState.observeWhile();
			}
		} else {
			TRACE_RUN << "WHILE condition not evaluated; ";
			pState.observeWhile();
		}
		break;
	}
	case PRED_DO:
		TRACE_RUN << "DO observed; ";
		break;
	case PRED_DONE:
		if (pState.runningOutLoop()) {
			TRACE_RUN << "DONE observed, loop continues; ";
			pState.observeDone();
		} else {
			TRACE_RUN << "DONE observed, loop done; ";
			ret = ApplyRet__DoneLoop;
		}
		break;
	}

	return ret;
}

bool ConditionItem::readsLines()
{
	return AluExpressionReadsLines(m_RPNExpression);
}

BreakItem::BreakItem(char identifier)
{
	m_identifier = identifier;
}

std::string BreakItem::Debug()
{
	std::string ret("BREAK:");
	ret += m_identifier;
	return ret;
}

ApplyRet BreakItem::apply(ProcessingState& pState, StringBuilder* pSB)
{
	if (pState.breakEstablished(m_identifier)) {
		TRACE_RUN << "BREAK for `" << m_identifier << "` established; ";
		return ApplyRet__Continue;
	} else {
		TRACE_RUN << "BREAK for `" << m_identifier << "` not established; ";
		return ApplyRet__Break;
	}
}

SelectItem::SelectItem(std::string& st, bool bIsOutput)
{
	bOutput = bIsOutput;
	if (st=="FIRST") {
		MYASSERT(!bIsOutput);
		m_stream = STATION_FIRST;
	} else if (st=="SECOND") {
		MYASSERT(!bIsOutput);
		m_stream = STATION_SECOND;
	} else if (st=="err") {
		MYASSERT(bIsOutput);
		m_stream = STATION_STDERR;
	} else if (st.length()==1) {
		m_stream = st[0] - '0';
		MYASSERT(m_stream >= DEFAULT_READER_IDX);
		MYASSERT(m_stream <= MAX_INPUT_STREAMS);
	} else {
		std::string err = "Invalid ";
		if (bIsOutput)
			err += "output";
		else err += "input";
		err += " stream " + st;
		MYTHROW(err);
	}
}

std::string SelectItem::Debug()
{
	if (m_stream == STATION_SECOND) {
		MYASSERT(!bOutput);
		return "SELECT:SECOND";
	} else if (m_stream == STATION_STDERR) {
		MYASSERT(bOutput);
		return "OUTSTREAM:STDERR";
	}
	std::string ret;
	ret = bOutput ? "OUTSTREAM:" : "SELECT:";
	ret += std::to_string(m_stream);
	return ret;
}

ApplyRet SelectItem::apply(ProcessingState& pState, StringBuilder* pSB)
{
	if (m_stream == STATION_FIRST) {
		TRACE_RUN << "SELECT first station; ";
		pState.setFirst();
	} else if (m_stream == STATION_SECOND) {
		TRACE_RUN << "SELECT second station; ";
		pState.setSecond();
	} else if (m_stream>=0 && m_stream<=MAX_INPUT_STREAMS) {
		if (bOutput) {
			TRACE_RUN << "SELECT output stream " << m_stream << "; ";
			pState.setActiveWriter(m_stream);
		} else {
			MYASSERT(m_stream >= DEFAULT_READER_IDX);
			TRACE_RUN << "SELECT input stream " << m_stream << "; ";
			pState.setStream(m_stream);
		}
	} else {
		MYTHROW("Invalid SelectItem");
	}
	return ApplyRet__Continue;
}

ContextItem::ContextItem(int offset) : m_offset(offset) {}

std::string ContextItem::Debug()
{
	std::string ret = "CONTEXT ";
	if (m_offset >= 0) ret += "+";
	ret += std::to_string(m_offset);
	return ret;
}

ApplyRet ContextItem::apply(ProcessingState& pState, StringBuilder* pSB)
{
	MYASSERT_WITH_MSG(g_pReader != nullptr, "Rolling context requires a reader");
	PSpecString ps = g_pReader->peek(m_offset);
	TRACE_RUN << "Set context offset to " << m_offset << " and got this input record  \n" << PS2MD(ps, "context") << "\n";
	pState.setContextString(ps, m_offset);
	return ApplyRet__Continue;
}

#ifdef ndef
std::ostream& operator<< (std::ostream& os, const SpecString &str)
{
    str._serialize(os);

    return os;
}
#endif
