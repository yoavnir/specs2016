#ifndef SPECS2016__UTILS__ALU_FUNC_ELIDED_ARG__H
#define SPECS2016__UTILS__ALU_FUNC_ELIDED_ARG__H

#include "utils/alu.h"
#include <stack>

// This class is used to locate elided function arguments that require
// specs to read the input. Since functions results can be arguments 
// to functions, we have to have a stack here that mirrors the stack of
// functions

#define EAS_STATE_INITIAL                       0
#define EAS_STATE_WAITING_FOR_OPEN_BRACKET  1
#define EAS_STATE_WAITING_FOR_FIRST_COMMA       2
#define EAS_STATE_WAITING_FOR_MORE_ARGS         3
class ElidedArgumentStack {
public:
	void NoticeFunction(PFunction pFunc);
	void NoticeOpenParenthesis();
	void NoticeComma();
	void ReportElision(bool bElided);
	void NoticeCloseParenthesis();
    unsigned int currentCoveredArgs();
	bool StackEmpty()  { return m_FunctionStack.empty();};
private:
	std::stack<PFunction> m_FunctionStack;
	std::stack<int> m_StateStack;
	int                   m_State{EAS_STATE_INITIAL};
};

bool elidedImpliesRead(std::string& funcName, unsigned int argIndex);

// Arguments that force reading of the input when elided

#define READ_FORCING_ARGUMENTS             \
    X(wordcount, 1, string)                \
    X(fieldcount, 1, string)               \
    X(substr, 1, str)                      \
    X(substrto, 1, str)                    \
    X(left, 1, str)                        \
    X(right, 1, str)                       \
    X(center, 1, str)                      \
    X(pos, 2, haystack)                    \
    X(lastpos, 2, haystack)                \
    X(includes, 1, haystack)               \
    X(includesall, 1, haystack)            \
    X(rmatch, 1, haystack)                 \
    X(rsearch, 1, haystack)                \
    X(rreplace, 1, haystack)               \
    X(countocc, 2, haystack)               \
    X(count, 2, haystack)                  \
    X(fromnth, 2, haystack)                \
    X(tonth, 2, haystack)                  \
    X(fromto, 3, haystack)                 \

// Non-Elidable Arguments

#define NON_ELIDABLE_ARGUMENTS             \
    X(abs, 1, op)                          \
    X(pow, 1, base)                        \
    X(pow, 2, exponent)                    \
    X(sqrt, 1, square)                     \
    X(c2u, 1, op)                          \
    X(c2d, 1, op)                          \
    X(c2f, 1, op)                          \
    X(frombin, 1, op)                      \
    X(tobine, 1, op)                       \
    X(tobine, 2, bits)                     \
    X(tobin, 1, op)                        \
    X(length, 1, op)                       \
    X(word, 1, index)                      \
    X(field, 1, index)                     \
    X(fieldindex, 1, index)                \
    X(fieldend, 1, index)                  \
    X(fieldlength, 1, index)               \
    X(wordstart, 1, index)                 \
    X(wordend, 1, index)                   \
    X(wordlen, 1, index)                   \
    X(tf2mcs, 1, formatted_time)           \
    X(tf2mcs, 2, format)                   \
    X(mcs2tf, 1, time_value)               \
    X(mcs2tf, 2, format)                   \
    X(tf2s, 1, formatted_time)             \
    X(tf2s, 2, format)                     \
    X(s2tf, 1, time_value)                 \
    X(s2tf, 2, format)                     \
    X(left, 2, length)                     \
    X(right, 2, length)                    \
    X(center, 2, length)                   \
    X(pos, 1, needle)                      \
    X(splus, 1, searchString)              \
    X(splus, 2, offset)                    \
    X(wplus, 1, searchString)              \
    X(wplus, 2, offset)                    \
    X(fplus, 1, searchString)              \
    X(fplus, 2, offset)                    \
    X(lastpos, 1, needle)                  \
    X(includes, 2, needle)                 \
    X(includesall, 2, needle)              \
    X(rmatch, 2, regExp)                   \
    X(rsearch, 2, regExp)                  \
    X(rreplace, 2, regExp)                 \
    X(rreplace, 3, format)                 \
    X(conf, 1, key)                        \
    X(d2x, 1, decValue)                    \
    X(x2d, 1, hexValue)                    \
    X(c2x, 1, charValue)                   \
    X(x2ch, 1, hexValue)                   \
    X(ucase, 1, string)                    \
    X(lcase, 1, string)                    \
    X(bswap, 1, string)                    \
    X(break, 1, fieldIdentifier)           \
    X(present, 1, fieldIdentifier)         \
    X(sum, 1, fieldIdentifier)             \
    X(min, 1, fieldIdentifier)             \
    X(max, 1, fieldIdentifier)             \
    X(average, 1, fieldIdentifier)         \
    X(variance, 1, fieldIdentifier)        \
    X(stddev, 1, fieldIdentifier)          \
    X(stderrmean, 1, fieldIdentifier)      \
    X(floor, 1, x)                         \
    X(round, 1, x)                         \
    X(ceil, 1, x)                          \
    X(sin, 1, x)                           \
    X(cos, 1, x)                           \
    X(tan, 1, x)                           \
    X(arcsin, 1, x)                        \
    X(arccos, 1, x)                        \
    X(arctan, 1, x)                        \
    X(dsin, 1, x)                          \
    X(dcos, 1, x)                          \
    X(dtan, 1, x)                          \
    X(arcdsin, 1, x)                       \
    X(arcdcos, 1, x)                       \
    X(arcdtan, 1, x)                       \
    X(exp, 1, x)                           \
    X(log, 1, x)                           \
    X(fact, 1, x)                          \
    X(combinations, 1, n)                  \
    X(combinations, 1, k)                  \
    X(permutations, 1, n)                  \
    X(permutations, 1, k)                  \
    X(fmap_nelem, 1, fieldIdentifier)      \
    X(fmap_nsamples, 1, fieldIdentifier)   \
    X(fmap_count, 1, fieldIdentifier)      \
    X(fmap_count, 2, s)                    \
    X(fmap_frac, 1, fieldIdentifier)       \
    X(fmap_frac, 2, s)                     \
    X(fmap_pct, 1, fieldIdentifier)        \
    X(fmap_pct, 2, s)                      \
    X(fmap_common, 1, fieldIdentifier)     \
    X(fmap_rare, 1, fieldIdentifier)       \
    X(fmap_sample, 1, fieldIdentifier)     \
    X(fmap_sample, 2, s)                   \
    X(fmap_dump, 1, fieldIdentifier)       \
    X(string, 1, x)                        \
    X(substitute, 1, haystack)             \
    X(substitute, 2, needle)               \
    X(substitute, 3, subst)                \
    X(sfield, 1, str)                      \
    X(sfield, 2, count)                    \
    X(lvalue, 1, str)                      \
    X(rvalue, 1, str)                      \
    X(sword, 1, str)                       \
    X(sword, 2, count)                     \
    X(abbrev, 1, information)              \
    X(abbrev, 2, info)                     \
    X(bitand, 1, s1)                       \
    X(bitand, 2, s2)                       \
    X(bitor, 1, s1)                        \
    X(bitor, 2, s2)                        \
    X(bitxor, 1, s1)                       \
    X(bitxor, 2, s2)                       \
    X(compare, 1, s1)                      \
    X(compare, 2, s2)                      \
    X(copies, 1, string)                   \
    X(copies, 2, times)                    \
    X(delstr, 1, string)                   \
    X(delstr, 2, start)                    \
    X(delword, 1, string)                  \
    X(delword, 2, start)                   \
    X(delword, 3, length)                  \
    X(find, 1, string)                     \
    X(find, 2, phrase)                     \
    X(index, 1, haystack)                  \
    X(index, 2, needle)                    \
    X(insert, 1, string)                   \
    X(insert, 2, target)                   \
    X(justify, 1, string)                  \
    X(justify, 2, length)                  \
    X(overlay, 1, string1)                 \
    X(overlay, 2, string1)                 \
    X(reverse, 1, str)                     \
    X(sign, 1, number)                     \
    X(not, 1, number)                      \
    X(space, 1, string)                    \
    X(strip, 1, string)                    \
    X(subword, 1, string)                  \
    X(subword, 2, start)                   \
    X(translate, 1, string)                \
    X(verify, 1, string)                   \
    X(verify, 1, reference)                \
    X(wordindex, 1, string)                \
    X(wordindex, 2, wordno)                \
    X(wordlength, 1, string)               \
    X(wordlength, 2, wordno)               \
    X(wordpos, 1, phrase)                  \
    X(wordpos, 2, string)                  \
    X(words, 1, string)                    \
    X(fmt, 1, value)                       \
    X(pretty, 1, value)                    \
    X(countocc,  1,  needle)               \
    X(countocc_get,  1,  needle)           \
    X(defined, 1, confString)              \
    X(pget, 1, variableName)               \
    X(pdefined, 1, variableName)           \
    X(pclear, 1, variableName)             \
    X(pset, 1, variableName)               \
    X(pset, 2, value)                      \
    X(exec, 1, command)                    \
    X(exc1, 1, command)                    \
    X(getenv, 1, variableName)


#endif
