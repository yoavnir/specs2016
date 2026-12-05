
#ifndef SPECS_NO_PYTHON

#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <algorithm>  // for std::find_if
#include <cctype>     // for std::isspace
#include <utils/platform.h>
#include "PythonIntf.h"
#include "ErrorReporting.h"
#include "aluFunctions.h"
#include "processing/Config.h"
#include <vector>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <filesystem>

// Some defines for compatibility
#ifdef PYTHON_VER_3
static const char emptyString[]="";
#define PyInt_Check(x)         false
#define PyInt_AsLong(x)           0L
#define PyString_Check(x)      false
#define PyString_AS_STRING(x) ((char*)(emptyString))
#endif

enum externalFunctionErrorHandling {
	externalFunctionError__Throw,
	externalFunctionError__NaN,
	externalFunctionError__Zero,
	externalFunctionError__NullStr
};

externalFunctionErrorHandling g_errorHandling = externalFunctionError__Throw;

class PythonFuncArg {
public:
	PythonFuncArg(char* name) : m_name(name), m_default(counterType__None) {}
	PythonFuncArg(char* name, char* def) :
		m_name(name),m_default(counterType__Str),m_defStr(def)  {}
	PythonFuncArg(char* name, long def) :
		m_name(name),m_default(counterType__Int),m_defInt(def)  {}
	PythonFuncArg(char* name, double def) :
		m_name(name),m_default(counterType__Float),m_defFloat(def) {}
	std::string     getStr() {
		std::string dequoted_name = m_name.size() >= 2 ? m_name.substr(1,m_name.size()-2) : m_name;
		switch (m_default) {
		case counterType__Str:
			return dequoted_name + "='" + m_defStr + "'";
		case counterType__Int:
			return dequoted_name + "=" + std::to_string(m_defInt);
		case counterType__Float:
			return dequoted_name + "=" + std::to_string(m_defFloat);
		default:
			return dequoted_name;
		}
	}

	// It's all left public because it's all used only here
	std::string     m_name;
	ALUCounterType  m_default;
	std::string     m_defStr;
	long            m_defInt;
	double          m_defFloat;
};

class PythonFuncRec : public ExternalFunctionRec {
public:
	PythonFuncRec(std::string& _name, PyObject* _pFunc) : m_name(_name), m_pFuncPtr(_pFunc), m_pTuple(nullptr) {
		Py_INCREF(m_pFuncPtr);
	}
	
	virtual ~PythonFuncRec() {
		Py_DECREF(m_pFuncPtr);
		ResetArgs();
	}

	void addArg(char* name) {
		m_args.push_back(PythonFuncArg(name));
	}

	void addArg(char* name, char* def) {
		m_args.push_back(PythonFuncArg(name,def));
	}

	void addArg(char* name, long def) {
		m_args.push_back(PythonFuncArg(name,def));
	}

	void addArg(char* name, double def) {
		m_args.push_back(PythonFuncArg(name,def));
	}

	size_t GetArgCount() {
		return m_args.size();
	}

	PyObject* GetFuncPtr() {
		return m_pFuncPtr;
	}

	void ResetArgs() {
		if (m_pTuple) {
			Py_DECREF(m_pTuple);
			m_pTuple = nullptr;
		}
	}

	void setDoc(const char* cstr) { m_doc = cstr; }

	void setArgTypeExact(bool v) { m_argTypeExact = v; }
	bool isArgTypeExact() const { return m_argTypeExact; }

	void setArgValue(size_t idx, PValue pValue) {
		PyObject* pValObj;
		size_t argCount = GetArgCount();

		MYASSERT(idx < argCount);

		if (!m_pTuple) {
			m_pTuple = PyTuple_New(argCount);
		}

		if (!pValue) {   // NULL passed - use default or None
			ALUValue v;
			PythonFuncArg& arg = m_args[idx];
			switch (arg.m_default) {
			case counterType__None:
				v.set();
				break;
			case counterType__Str:
				v.set(arg.m_defStr);
				break;
			case counterType__Int:
				v.set(ALUInt(arg.m_defInt));
				break;
			case counterType__Float:
				v.set(ALUFloat(arg.m_defFloat));
				break;
			}
			pValue = std::make_shared<ALUValue>(v);
		}

		switch (pValue->getType()) {
		case counterType__Int:
			pValObj = PyLong_FromLongLong(pValue->getInt());
			break;
		case counterType__Float:
			pValObj = PyFloat_FromDouble(pValue->getFloat());
			break;
		case counterType__Str:
			pValObj = PyUnicode_FromString(pValue->getStr().c_str());
			break;
		default:
			pValObj = Py_None;
			Py_INCREF(Py_None);
		}

		// If arg_type=exact, wrap the value as a (value, exactness) tuple
		if (m_argTypeExact) {
			PyObject* pExactness = pValue->isExact() ? Py_True : Py_False;
			Py_INCREF(pExactness);
			PyObject* pArgTuple = PyTuple_New(2);
			PyTuple_SetItem(pArgTuple, 0, pValObj);
			PyTuple_SetItem(pArgTuple, 1, pExactness);
			pValObj = pArgTuple;
		}

		PyTuple_SetItem(m_pTuple, idx, pValObj);
	}

	PValue Call() {
		PValue pRet = nullptr;
		bool exactnessSpecified = false;
		bool exactness = true;

		// Check that all values were passed, complete those that haven't
		for (size_t i=0 ; i<GetArgCount() ; i++) {
			if (nullptr==PyTuple_GetItem(m_pTuple, i)) {
				setArgValue(i, PValue(nullptr));
			}
		}

		PyObject* pResult = PyObject_CallObject(m_pFuncPtr, m_pTuple);
		if (pResult) {
			// Check if result is a tuple that might contain (value, exactness)
			if (PyTuple_Check(pResult)) {
				Py_ssize_t tupleSize = PyTuple_Size(pResult);
				if (tupleSize == 2) {
					PyObject* pSecond = PyTuple_GetItem(pResult, 1);
					if (PyBool_Check(pSecond)) {
						// Valid (value, exactness) tuple - unwrap it
						PyObject* pValue = PyTuple_GetItem(pResult, 0);
						Py_INCREF(pValue);
						Py_DECREF(pResult);
						pResult = pValue;
						exactnessSpecified = true;
						exactness = (pSecond == Py_True);
					} else {
						// Tuple with 2 elements but second is not bool
						std::string err = "Invalid exactness value returned from function ";
						err += m_name;
						err += " - must be Bool";
						if (g_bVerbose) {
							PyObject* pRepr = PyObject_Repr(pResult);
							err += ". Content is ";
							err += PyUnicode_AsUTF8(pRepr);
							Py_DECREF(pRepr);
						}
						Py_DECREF(pResult);
						MYTHROW(err);
					}
				} else {
					// Tuple with wrong number of elements
					std::string err = "Invalid tuple returned from function ";
					err += m_name;
					err += " - only a (value, exactness) pair is supported";
					if (g_bVerbose) {
						PyObject* pRepr = PyObject_Repr(pResult);
						err += ". Content is ";
						err += PyUnicode_AsUTF8(pRepr);
						Py_DECREF(pRepr);
					}
					Py_DECREF(pResult);
					MYTHROW(err);
				}
			}

			// Now process the (possibly unwrapped) result
			if (PyLong_Check(pResult)) {
				pRet = mkValue(ALUInt(PyLong_AsLong(pResult)));
			} else if (PyInt_Check(pResult)) {
				pRet = mkValue(ALUInt(PyInt_AsLong(pResult)));
			} else if (PyFloat_Check(pResult)) {
				pRet = mkValue(ALUFloat(PyFloat_AsDouble(pResult)));
			} else if (PyUnicode_Check(pResult)) {
				PyObject* pDefBytes = PyUnicode_AsASCIIString(pResult);
				if (pDefBytes) {
					pRet = mkValue(PyBytes_AS_STRING(pDefBytes));
					Py_DECREF(pDefBytes);
				} else {
					PyErr_Clear();
					pRet = mkValue(std::string(""));
				}
			} else if (PyString_Check(pResult)) {
				pRet = mkValue(PyUnicode_AsUTF8(pResult));
			} else if (Py_None == pResult){
				pRet = mkValue0();  // NaN
			} else {
				std::string err = "Invalid return type <";
				err += Py_TYPE(pResult)->tp_name;
				err += "> from function ";
				err += m_name;
				if (g_bVerbose) {
					PyObject* pRepr = PyObject_Repr(pResult);
					err += " with content ";
					err += PyUnicode_AsUTF8(pRepr);
					Py_DECREF(pRepr);
				}
				Py_DECREF(pResult);
				MYTHROW(err);
			}
			Py_DECREF(pResult);

			// Apply exactness if it was specified in the tuple
			if (exactnessSpecified && pRet) {
				pRet->setExact(exactness);
			}
		} else {
			if (PyErr_Occurred()) {
				switch (g_errorHandling) {
				case externalFunctionError__NaN:
					pRet = mkValue0();
					break;
				case externalFunctionError__NullStr:
					pRet = mkValue("");
					break;
				case externalFunctionError__Zero:
					pRet = mkValue(ALUInt(0));
					break;
				default:
					if (g_bVerbose) {
						PyErr_Print();
					} else {
						PyErr_Clear();
					}
					MYTHROW("Error in external function");
				}
			}
			else pRet = mkValue0(); // NaN
		}

		return pRet;
	}

	std::string getStr(bool fullDoc = true) {
		std::ostringstream strm;
		strm << m_name << " (";
		bool first = true;
		for (auto& arg : m_args) {
			if (first) {
				first = false;
			} else {
				strm << ", ";
			}
			strm << arg.getStr();
		}
		strm << ")";
		if (m_argTypeExact) {
			strm << " [arg_type=exact]";
		}
		if (m_doc.length() > 0) {
			if (fullDoc) {
				if (m_doc.find("\n") != std::string::npos) {
					strm << " :\n" << m_doc << "\n";
				} else {
					strm << " : " << m_doc;
				}
			} else {
				strm << " : " << firstNonBlankLine();
			}
		}
		return strm.str();
	}
private:
	static void ltrim(std::string& s) {
		s.erase(
			s.begin(),
			std::find_if(s.begin(), s.end(), [](char c) {
				return 0 == std::isspace(static_cast<unsigned char>(c));
			}));
	}

	// Returns the first non-blank line of m_doc (a "blank" line is one that is
	// empty or contains only whitespace). Returns an empty string if m_doc
	// consists entirely of blank lines.
	std::string firstNonBlankLine() {
		std::istringstream strm(m_doc);
		std::string line;
		while (std::getline(strm, line)) {
			if (line.find_first_not_of(" \t\r\n") != std::string::npos) {
				ltrim(line);
				return line;
			}
		}
		return "";
	}

	std::string                m_name;
	PyObject*                  m_pFuncPtr;
	std::vector<PythonFuncArg> m_args;
	PyObject*                  m_pTuple;
	std::string                m_doc;
	bool                       m_argTypeExact = false;
};

typedef std::shared_ptr<PythonFuncRec> PPythonFuncRec;

class PythonFunctionCollection : public ExternalFunctionCollection {
public:
	PythonFunctionCollection() : m_Initialized(false) {}

	~PythonFunctionCollection() {
		if (Py_IsInitialized()) {
			m_Functions.clear();
#ifdef PYTHON_VER_3
			int res = Py_FinalizeEx();
			if (g_bVerbose) {
				std::cerr << "Python Interface: Unloaded (res=" << res << ")" << std::endl;
			}
#else
			Py_Finalize();
			if (g_bVerbose) {
				std::cerr << "Python Interface: Unloaded" << std::endl;
			}
#endif
		}
	}

	virtual void  Initialize(const char* _path) {
		static std::string disableOption = "pythonDisable";
		static std::string zero = "0";
		if ("1" == configSpecLiteralGetWithDefault(disableOption, zero)) {
			m_Initialized = true;
			return;
		}
		// Initialize Python environment
#if defined(WIN64)
		// On Windows the MSI bundles the stdlib next to specs.exe (in a "Lib"
		// subdirectory) together with pythonXY.dll, so the program runs without
		// any system Python installation. Point Python's home at the executable's
		// directory when that bundled layout is present; otherwise fall back to
		// the default search (e.g. a developer build using a system Python).
		bool bundledStdlibInitialized = false;
		{
			wchar_t exePath[MAX_PATH];
			DWORD exePathLen = GetModuleFileNameW(NULL, exePath, MAX_PATH);
			if (exePathLen > 0 && exePathLen < MAX_PATH) {
				std::filesystem::path exeDir = std::filesystem::path(exePath).parent_path();
				if (std::filesystem::exists(exeDir / "Lib")) {
					PyConfig config;
					PyConfig_InitPythonConfig(&config);
					PyConfig_SetString(&config, &config.home, exeDir.wstring().c_str());
					Py_InitializeFromConfig(&config);
					PyConfig_Clear(&config);
					bundledStdlibInitialized = true;
				}
			}
		}
		if (!bundledStdlibInitialized) {
			Py_Initialize();
		}
#elif defined(PYTHON_STDLIB_PATH)
		// When Python is bundled (either statically linked or as a shared library
		// with rpath), use PyConfig to set the home directory to our bundled stdlib
		// (Py_SetPythonHome was deprecated in Python 3.11).
		// Only set the home path if the bundled directory actually exists.
		bool use_bundled_stdlib = std::filesystem::exists(PYTHON_STDLIB_PATH);
		if (use_bundled_stdlib) {
			PyConfig config;
			PyConfig_InitPythonConfig(&config);
			PyConfig_SetBytesString(&config, &config.home, PYTHON_STDLIB_PATH);
			Py_InitializeFromConfig(&config);
			PyConfig_Clear(&config);
		} else {
			Py_Initialize();
		}
#else
		Py_Initialize();
#endif

		// update the python path
		if (_path && _path[0]) {
#ifdef PYTHON_VER_3
			PyObject* pSysMod = PyImport_ImportModule("sys");
			MYASSERT_NOT_NULL(pSysMod);
			PyObject* pPath = PyObject_GetAttrString(pSysMod, "path");
			MYASSERT_NOT_NULL(pPath);
			auto pPathElement = PyUnicode_FromString(_path);
			MYASSERT_NOT_NULL(pPathElement);
			auto rc = PyList_Insert(pPath,0,pPathElement);
			Py_DECREF(pPathElement);
			MYASSERT(rc==0);
			rc = PyObject_SetAttrString(pSysMod, "path", pPath);
			Py_DECREF(pPath);
			MYASSERT(rc==0);
			Py_DECREF(pSysMod);
#else
			std::string newPath = std::string(Py_GetPath()) + PATH_LIST_SEPARATOR + std::string(_path);
			PySys_SetPath((char*)newPath.c_str());
#endif
		}

		// Get the argument parsing function getfullargspec/getargspec
		PyObject* pInspectMod = PyImport_ImportModule("inspect");
		MYASSERT_NOT_NULL(pInspectMod);

		// load the local functions at localfuncs.py
		m_LocalMod = PyImport_ImportModule("localfuncs");
		if (!m_LocalMod) {
			// TODO: When we support only 3.6+, PyExc_ModuleNotFoundError is a more specialized error
			if (PyErr_GivenExceptionMatches(PyErr_Occurred(), PyExc_ImportError)) {
				if (g_bVerbose) {
					std::cerr << "Python Interface: Local functions not found" << std::endl;
				}
				PyErr_Clear();
				
				m_Initialized = true;
				return;
			} else {
				std::cerr << "Python Interface:\n";
				PyErr_Print();
				MYTHROW("Error loading local functions");
			}
		}

		PyObject* pArgSpecFunc = PyObject_GetAttrString(pInspectMod,"getfullargspec");
		if (!pArgSpecFunc) {
			if (g_bVerbose) {
				std::cerr << "Python Interface: ";
				PyErr_Print();
			} else {
				PyErr_Clear();
			}

			pArgSpecFunc = PyObject_GetAttrString(pInspectMod,"getargspec");
			MYASSERT_NOT_NULL(pArgSpecFunc);
		}

		// Get a dictionary of all the module's functions
		PyObject* pModuleDictionary = PyModule_GetDict(m_LocalMod);
		MYASSERT_NOT_NULL(pModuleDictionary);

		PyObject* pModuleKeyList = PyDict_Keys(pModuleDictionary);
		MYASSERT_NOT_NULL(pModuleKeyList);
		auto keyListSize = PyList_Size(pModuleKeyList);

		for (Py_ssize_t i = 0 ; i < keyListSize ; i++) {
			PyObject* pKey = PyList_GetItem(pModuleKeyList, i);
			PyObject* pRepr = PyObject_Repr(pKey);
#ifdef PYTHON_VER_2
			const char *pKeyName = PyString_AS_STRING(pRepr);
#else
			PyObject* pStr = PyUnicode_AsEncodedString(pRepr, "utf-8", "~E~");
			const char *pKeyName = PyBytes_AS_STRING(pStr);
#endif
			std::string funcName = pKeyName+1; // get rid of first quote
			funcName.resize(funcName.size()-1);

			if (funcName[0]!='_') {
				PyObject *pFunc = PyDict_GetItem(pModuleDictionary, pKey);
				MYASSERT_NOT_NULL(pFunc);
				if (!PyCallable_Check(pFunc)) {
					Py_DECREF(pRepr);
#ifdef PYTHON_VER_3
					Py_DECREF(pStr);
#endif
					continue;
				}

				// Set up arguments for the getargspec function
				PyObject *pTuple = PyTuple_New(1);
				Py_INCREF(pFunc);
				PyTuple_SetItem(pTuple, 0, pFunc);

				PyObject* pArgSpec = PyObject_CallObject(pArgSpecFunc, pTuple);
				if (!pArgSpec) {
					// getargspec failed (e.g., for built-in C functions) - skip this function
					PyErr_Clear();
					Py_DECREF(pRepr);
#ifdef PYTHON_VER_3
					Py_DECREF(pStr);
#endif
					Py_DECREF(pTuple);
					continue;
				}

				PyObject* pArgList = PyObject_GetAttrString(pArgSpec, "args");
				MYASSERT_NOT_NULL(pArgList);

				PyObject* pDefaultList = PyObject_GetAttrString(pArgSpec, "defaults");
				Py_ssize_t firstWithDefault = (Py_None==pDefaultList) ? MAX_FUNC_OPERANDS :
						PyObject_Length(pArgList) - PyObject_Length(pDefaultList);

				auto pFuncRec = std::make_shared<PythonFuncRec>(funcName, pFunc);

				for (Py_ssize_t i = 0 ; i < PyObject_Length(pArgList) ; i++) {
					char* pArgName;
					PyObject* pArg = PyList_GetItem(pArgList,i);
					PyObject* pRepr = PyObject_Repr(pArg);
#ifdef PYTHON_VER_2
					pArgName = PyString_AS_STRING(pRepr);
#else
					PyObject* pUnicode = PyUnicode_AsEncodedString(pRepr, "utf-8", "~E~");
					pArgName = PyBytes_AS_STRING(pUnicode);
#endif

					if (i>=firstWithDefault) {
						PyObject* pDef = PyTuple_GetItem(pDefaultList, i-firstWithDefault);
						if (PyLong_Check(pDef)) {
							pFuncRec->addArg(pArgName, PyLong_AsLong(pDef));
						} else if (PyInt_Check(pDef)) {
							pFuncRec->addArg(pArgName, PyInt_AsLong(pDef));
						} else if (PyFloat_Check(pDef)) {
							pFuncRec->addArg(pArgName, PyFloat_AsDouble(pDef));
						} else if (PyUnicode_Check(pDef)) {
							PyObject* pDefBytes = PyUnicode_AsASCIIString(pDef);
							if (pDefBytes) {
								pFuncRec->addArg(pArgName, PyBytes_AS_STRING(pDefBytes));
								Py_DECREF(pDefBytes);
							} else {
								PyErr_Clear();
								pFuncRec->addArg(pArgName, (char*)"");
							}
						} else if (PyString_Check(pDef)) {
							pFuncRec->addArg(pArgName, PyString_AS_STRING(pDef));
						} else {
							std::string err = std::string("Invalid default argument ") +
									std::string(pArgName) +
									" for function " + funcName;
							MYTHROW(err);
						}
					} else {
						pFuncRec->addArg(pArgName);
					}
					Py_DECREF(pRepr);
#ifdef PYTHON_VER_3
					Py_DECREF(pUnicode);
#endif
				}
				m_Functions[funcName] = pFuncRec;
				Py_DECREF(pTuple);

				PyObject* pDoc = PyObject_GetAttrString(pFunc, "__doc__");
				if (pDoc != nullptr && pDoc != Py_None) {
					if (PyObject_Length(pDoc) >= 0) {
#ifdef PYTHON_VER_2
						pFuncRec->setDoc(PyString_AS_STRING(pDoc));
#else
						PyObject* pUnicode = PyUnicode_AsEncodedString(pDoc, "utf-8", "~E~");
						pFuncRec->setDoc(PyBytes_AS_STRING(pUnicode));
#endif
					}
					Py_DECREF(pDoc);
				}

				// Check for arg_type attribute
				if (PyObject_HasAttrString(pFunc, "arg_type")) {
					PyObject* pArgType = PyObject_GetAttrString(pFunc, "arg_type");
					MYASSERT_NOT_NULL(pArgType);
					
					// Check if it's a string equal to "exact"
					bool isExact = false;
#ifdef PYTHON_VER_2
					if (PyString_Check(pArgType)) {
						if (0 == strcmp(PyString_AS_STRING(pArgType), "exact")) {
							isExact = true;
						}
					}
#else
					if (PyUnicode_Check(pArgType)) {
						PyObject* pArgTypeBytes = PyUnicode_AsASCIIString(pArgType);
						if (pArgTypeBytes) {
							if (0 == strcmp(PyBytes_AS_STRING(pArgTypeBytes), "exact")) {
								isExact = true;
							}
							Py_DECREF(pArgTypeBytes);
						}
					}
#endif
					
					if (isExact) {
						pFuncRec->setArgTypeExact(true);
					} else {
						// arg_type exists but is not "exact" - error
						std::string err = "Invalid arg_type value for function ";
						err += funcName;
						err += " - must be \"exact\"";
						if (g_bVerbose) {
							PyObject* pRepr = PyObject_Repr(pArgType);
							err += ". Got: ";
							err += PyUnicode_AsUTF8(pRepr);
							Py_DECREF(pRepr);
						}
						Py_DECREF(pArgType);
						MYTHROW(err);
					}
					Py_DECREF(pArgType);
				}
			}
			Py_DECREF(pRepr);
#ifdef PYTHON_VER_3
			Py_DECREF(pStr);
#endif
		}
		Py_DECREF(pModuleKeyList);

		if (g_bVerbose) {
			std::cerr << "Python Interface: Loaded" << std::endl;
		}

		m_Initialized = true;

		// release the functions from inspect module
		Py_DECREF(pArgSpecFunc);
		Py_DECREF(pInspectMod);
	}
	virtual void SetErrorHandling(std::string& smethod) {
		if (0 == strcasecmp(smethod.c_str(), EXTERNAL_FUNC_ERR_THROW)) {
			g_errorHandling = externalFunctionError__Throw;
		} else if (0 == strcasecmp(smethod.c_str(), EXTERNAL_FUNC_ERR_NAN)) {
			g_errorHandling = externalFunctionError__NaN;
		} else if (0 == strcasecmp(smethod.c_str(), EXTERNAL_FUNC_ERR_ZERO)) {
			g_errorHandling = externalFunctionError__Zero;
		} else if (0 == strcasecmp(smethod.c_str(), EXTERNAL_FUNC_ERR_NULLSTR)) {
			g_errorHandling = externalFunctionError__NullStr;
		} else {
			std::string err = "Invalid error handling directive: " + smethod;
			MYTHROW(err);
		}
	}
	virtual bool IsInitialized() {
		return m_Initialized;
	}
	virtual size_t CountFunctions() {
		return m_Functions.size();
	}
	virtual PExternalFunctionRec GetFunctionByName(std::string fname) {
		return m_Functions[fname];
	}

	virtual void Debug() {
		MYASSERT(m_Initialized);
		if (m_Functions.empty()) {
			std::cerr << "Python Interface: No Python functions loaded." << std::endl;
			return;
		}

		std::cerr << "\nPython Interface Functions: \n===========================\n";
		for (auto it = m_Functions.begin() ; it != m_Functions.end() ; it++) {
			std::cerr << "- " << it->second->getStr(false) << "\n";
		}
		std::cerr << std::endl;
	}

#if CPP_STD_LEVEL >= 20
	virtual bool DebugOne(std::string& funcName) {
		MYASSERT(m_Initialized);
		if (m_Functions.contains(funcName)) {
			std::cerr << m_Functions[funcName]->getStr() << "\n";
			return true;
		} else return false;
	}
#else
	virtual bool DebugOne(std::string& funcName) {
		MYASSERT(m_Initialized);
		if (m_Functions.find(funcName) == m_Functions.end()) return false;
		std::cerr << m_Functions[funcName]->getStr() << "\n";
		return true;
	}
#endif

private:
	std::map<std::string,PPythonFuncRec> m_Functions;
	bool                                 m_Initialized;
	PyObject*                            m_LocalMod;
};

bool pythonInterfaceEnabled()
{
	return true;
}

static PythonFunctionCollection gFunctionCollection;

ExternalFunctionCollection* p_gExternalFunctions = &gFunctionCollection;

std::string pythonInterfaceErrorHandling()
{
	switch (g_errorHandling) {
		case externalFunctionError__Throw: 
			return std::string("Python function error throws an excpetion (default)");
		case externalFunctionError__Zero: 
			return std::string("Python function error returns zero");
		case externalFunctionError__NaN: 
			return std::string("Python function error returns NaN");
		case externalFunctionError__NullStr: 
			return std::string("Python function error returns empty string");
	}
	return std::string("Huh?");
}

#else  // SPECS_NO_PYTHON
#include "PythonIntf.h"

bool pythonInterfaceEnabled()
{
	return false;
}

std::string pythonInterfaceErrorHandling()
{
	return std::string("Python not supported");
}
#endif

