
/*
 * The values here are the defaults.  They can be changed from other places in the code.
 */

#include <map>
#include <iostream>
#include <fstream>
#include <cstdlib>
#include <cstring>
#ifdef WIN64
#include <windows.h>
#else
#include <sys/ioctl.h>
#endif
#include "utils/platform.h"
#include "utils/TimeUtils.h"
#include "utils/PythonIntf.h"
#include "utils/aluRegex.h"
#include "utils/aluFunctions.h"
#include "utils/build_info.h"
#include "utils/trace.h"
#include "Config.h"

#define STRINGIFY2(x) #x
#define STRINGIFY(x) STRINGIFY2(x)
#define CONFIG_FILE_WARN "Invalid configuration file entry at line #" << lineNum << " -- "

#define X(nm,typ,defval,ssw,cliswitch,oval) typ g_##nm = defval;
CONFIG_PARAMS
#undef X

extern unsigned int g_WhileGuardLimit;

static std::map<std::string,std::string> ExternalLiterals;

static void useKeyValue(std::string& key, std::string& value, std::string& line, unsigned int lineNum)
{
	static std::map<std::string, unsigned int> ExternalLiteralLineMap;
	if (!key.empty() && ':'==key.back()) {
		key = key.substr(0,key.length() - 1);
		if (key == "timezone") {
			specTimeSetTimeZone(value);
		} else if (key == "locale") {
			if (value=="global") value = "";
			specTimeSetLocale(value);
			specPrettySetLocale(value);
		} else if (key == "regexType") {
			setRegexType(value);
		} else if (key == "regexWarn") {
			setRegexWarn(value);
		} else if (key == "while-guard-limit") {
			try {
				g_WhileGuardLimit = std::stoul(value);
			} catch (...) {
				std::cerr << CONFIG_FILE_WARN << "Bad while-guard-limit value <" << value << ">:\n\t" << line << "\n";
			}
		}
#if CPP_STD_LEVEL >= 20
		if (!ExternalLiterals.contains(key)) {
			ExternalLiterals[key] = value;
			ExternalLiteralLineMap[key] = lineNum;
		} else {
			std::cerr << CONFIG_FILE_WARN << "Key <" << key << "> redefined.\n\tPreviously defined in line #" 
				<< ExternalLiteralLineMap[key] << " with value <" << ExternalLiterals[key] << ">:\n\tNow: " << line << "\n";
		}
#else
		if (ExternalLiterals.find(key) == ExternalLiterals.end()) {
			ExternalLiterals[key] = value;
		}
#endif
	}
}

#ifdef WIN64
static std::string getConfigFileName() {
	if (g_configurationFile!="") {
		return g_configurationFile;
	}
	const char* hd = std::getenv("HOMEDRIVE");
	const char* hp = std::getenv("HOMEPATH");
	return std::string(hd ? hd : "") + (hp ? hp : "") + "\\specs.cfg";
}

std::string getPersistneceFileName() {
	const char* hd = std::getenv("HOMEDRIVE");
	const char* hp = std::getenv("HOMEPATH");
	return std::string(hd ? hd : "") + (hp ? hp : "") + "\\specs_persistent.sav";
}
#else
static std::string getConfigFileName() {
	if (g_configurationFile!="") {
		return g_configurationFile;
	}
	const char* home = std::getenv("HOME");
	return std::string(home ? home : "") + "/.specs";
}

std::string getPersistneceFileName() {
	const char* home = std::getenv("HOME");
	return std::string(home ? home : "") + "/.specs_persistent";
}
#endif

static bool is_whitespace(char c)
{
	return (c==' ' || c=='\t' || c=='\n');
}

static bool is_delimiter(char c)
{
	return (c=='/' || c=='"' || c=='\'');
}

static void alertInvalidLine(std::string& ln, unsigned int lineNum, const char* err)
{
	std::cerr << CONFIG_FILE_WARN << err << ":\n\t" << ln << "\n";
}

static std::string getTerminalRowsAndColumns(bool bGetRows)
{
	static bool alreadyRan = false;
	static size_t rows = 0;
	static size_t cols = 0;

	if (!alreadyRan) {
#ifdef WIN64
		CONSOLE_SCREEN_BUFFER_INFO csbi;
		if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &csbi)) {
			rows = csbi.srWindow.Bottom - csbi.srWindow.Top + 1;
			cols = csbi.srWindow.Right - csbi.srWindow.Left + 1;
		} else {
			rows = 24;
			cols = 80;
		}
#else
		/*
		 * Ask whichever standard stream is a terminal, so that the size is
		 * still known when standard output is redirected. If none is, fall
		 * back to $LINES / $COLUMNS, and then to 24x80.
		 */
		struct winsize w = {};
		if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &w) != 0 &&
				ioctl(STDERR_FILENO, TIOCGWINSZ, &w) != 0 &&
				ioctl(STDIN_FILENO, TIOCGWINSZ, &w) != 0) {
			const char* envRows = std::getenv("LINES");
			const char* envCols = std::getenv("COLUMNS");
			w.ws_row = envRows ? (unsigned short)std::strtoul(envRows, nullptr, 10) : 24;
			w.ws_col = envCols ? (unsigned short)std::strtoul(envCols, nullptr, 10) : 80;
		}

		/* sanity */

		if (w.ws_row < 10) {
			w.ws_row = 10;
		} else if (w.ws_row > 120) {
			w.ws_row = 120;
		}

		if (w.ws_col < 40) {
			w.ws_col = 40;
		} else if (w.ws_col > 480) {
			w.ws_col = 480;
		}

		rows = w.ws_row;
		cols = w.ws_col;
#endif
		alreadyRan = true;
	}

	if (bGetRows) {
		return std::to_string(rows);
	} else {
		return std::to_string(cols);
	}

}

void readConfigurationFile(useKeyValueCB cb)
{
	std::string line;
	unsigned int lineCounter = 0;
	std::string configFileName = getConfigFileName();
	TRACE_ANY << "- Reading config file " << configFileName << "\n";
	std::ifstream configFile(configFileName);
	if (configFile.is_open())
	{
		while (getline(configFile,line)) {
			lineCounter++;
			unsigned int idx = 0;
			// skip over initial whitespace
			while (idx < line.length() && is_whitespace(line[idx])) idx++;
			if (idx==line.length()) continue; // separator line - continue
			if (line[idx]=='#') continue;     // comment

			unsigned int idx2 = idx+1;
			while (idx2 < line.length() && !is_whitespace(line[idx2])) idx2++;
			if (idx2==line.length()) {
				alertInvalidLine(line, lineCounter, "Key extends to end of line.");
				continue;
			}
			std::string key = line.substr(idx,idx2-idx);

			// skip over some more whitespace
			while (idx2 < line.length() && is_whitespace(line[idx2])) idx2++;
			if (idx2==line.length()) {
				alertInvalidLine(line, lineCounter, "No value found");
				continue;
			}

			// result is either one word or delimited by one of a few delimiters
			std::string value;
			idx = idx2 + 1;
			if (is_delimiter(line[idx2])) {
				while (idx<line.length() && line[idx]!=line[idx2]) idx++;
				if (line[idx]!=line[idx2]) {
					alertInvalidLine(line, lineCounter, "Delimited value not terminated.");
					continue;
				}
				value = line.substr(idx2+1, idx-idx2-1);
			} else {
				while (idx<line.length() && !is_whitespace(line[idx])) idx++;
				value = line.substr(idx2, idx-idx2);
			}

			TRACE_ANY << "  - Key `" << key << "` maps to value `" << value << "`\n";

			if (cb) {
				(*cb)(key, value);
			} else {
				useKeyValue(key, value, line, lineCounter);
			}
		}
	}

	// Some built-in stuff
	TRACE_ANY << "- Generated literals:\n";	
#ifdef GITTAG
	ExternalLiterals["version"] = dequote(STRINGIFY(GITTAG));
	TRACE_ANY << "  - version: `" << ExternalLiterals["version"] << "`\n"; 
#endif
#ifdef LITERAL_PLATFORM
	ExternalLiterals["platform"] = dequote(STRINGIFY(LITERAL_PLATFORM));
	TRACE_ANY << "  - platform: `" << ExternalLiterals["platform"] << "`\n"; 
#endif
	ExternalLiterals["python"] = pythonInterfaceEnabled() ? "Enabled" : "Disabled";
	TRACE_ANY << "  - python: `" << ExternalLiterals["python"] << "`\n"; 

#if CPP_STD_LEVEL >= 20
	if (!ExternalLiterals.contains("cols")) {
		ExternalLiterals["cols"] = getTerminalRowsAndColumns(false);
		TRACE_ANY << "  - cols: `" << ExternalLiterals["cols"] << "`\n";
	}
	if (!ExternalLiterals.contains("rows")) {
		ExternalLiterals["rows"] = getTerminalRowsAndColumns(true);
		TRACE_ANY << "  - rows: `" << ExternalLiterals["rows"] << "`\n";
	}
#else
	if (0==ExternalLiterals.count("cols")) {
		ExternalLiterals["cols"] = getTerminalRowsAndColumns(false);
		TRACE_ANY << "  - cols: `" << ExternalLiterals["cols"] << "`\n";
	}
	if (0==ExternalLiterals.count("rows")) {
		ExternalLiterals["rows"] = getTerminalRowsAndColumns(true);
		TRACE_ANY << "  - rows: `" << ExternalLiterals["rows"] << "`\n";
	}
#endif

	// Build information
	ExternalLiterals["build-commit"] = dequote(STRINGIFY(SPECS_BUILD_COMMIT));
	ExternalLiterals["build-branch"] = dequote(STRINGIFY(SPECS_BUILD_BRANCH));
	ExternalLiterals["build-time"] = dequote(STRINGIFY(SPECS_BUILD_TIME));
	ExternalLiterals["build-source"] = dequote(STRINGIFY(SPECS_BUILD_SOURCE));
	ExternalLiterals["build-number"] = dequote(STRINGIFY(SPECS_BUILD_NUMBER));
	ExternalLiterals["build-runid"] = dequote(STRINGIFY(SPECS_BUILD_RUNID));
	ExternalLiterals["build-url"] = dequote(STRINGIFY(SPECS_BUILD_URL));

	// Compose build-info
	std::string build_info = "Built ";
	if (ExternalLiterals["build-source"] == "github") {
	    build_info += "on GitHub (id " + ExternalLiterals["build-runid"];
		if (!ExternalLiterals["build-number"].empty()) {
		    build_info += "; build " + ExternalLiterals["build-number"];
		}
		build_info += ")";
	} else {
	    build_info += "locally";
	}
	if (!ExternalLiterals["build-commit"].empty()) {
        build_info += " from commit " + ExternalLiterals["build-commit"];
		if (!ExternalLiterals["build-branch"].empty()) {
			if (ExternalLiterals["build-branch"]=="dev" || ExternalLiterals["build-branch"]=="stable") {
				build_info += " of version " + ExternalLiterals["version"];
			} else {
			    build_info += " on branch " + ExternalLiterals["build-branch"];
			}
		}
	}
	build_info += " at " + ExternalLiterals["build-time"] + (ExternalLiterals["build-source"] == "github" ? " UTC" : " local");
	ExternalLiterals["build-info"] = build_info;

	if (g_bTraceAny) {
		traceStream() << 
			"  - build-commit: `" << ExternalLiterals["build-commit"] << "`\n" <<
			"  - build-branch: `" << ExternalLiterals["build-branch"] << "`\n" <<
			"  - build-time: `" << ExternalLiterals["build-time"] << "`\n" <<
			"  - build-source: `" << ExternalLiterals["build-source"] << "`\n";
		if (!ExternalLiterals["build-number"].empty()) traceStream() <<
				"  - build-number: `" << ExternalLiterals["build-number"] << "`\n" <<
				"  - build-runid: `" << ExternalLiterals["build-runid"] << "`\n" <<
				"  - build-url: `" << ExternalLiterals["build-url"] << "`\n";
		traceStream() << "  - build-info: `" << ExternalLiterals["build-info"] << "`\n";
	}
}

bool configSpecLiteralExists(std::string& key)
{
	auto it = ExternalLiterals.find(key);
	return it != ExternalLiterals.end() && !it->second.empty();
}

bool configSpecLiteralDefined(std::string& key)
{
	auto it = ExternalLiterals.find(key);
	return it != ExternalLiterals.end();
}

std::string& configSpecLiteralGet(std::string& key)
{
	return ExternalLiterals[key];
}

std::string& configSpecLiteralGetWithDefault(std::string& key, std::string& _default)
{
	return ExternalLiterals[key].empty() ? _default : ExternalLiterals[key];
}

void configSpecLiteralSet(std::string& key, std::string& value)
{
	ExternalLiterals[key] = value;
}

bool anyNonPrimaryInputStreamDefined()
{
	static bool ret = false;
	static bool firstRun = true;

	if (firstRun) {
		ret = (g_inputStream2 != "")
				|| (g_inputStream3 != "")
				|| (g_inputStream4 != "")
				|| (g_inputStream5 != "")
				|| (g_inputStream6 != "")
				|| (g_inputStream7 != "")
				|| (g_inputStream8 != "");
	}

	return ret;
}

bool inputStreamIsDefined(int i)
{
	switch (i) {
	case 1: return true;
	case 2: return (g_inputStream2!="");
	case 3: return (g_inputStream3!="");
	case 4: return (g_inputStream4!="");
	case 5: return (g_inputStream5!="");
	case 6: return (g_inputStream6!="");
	case 7: return (g_inputStream7!="");
	case 8: return (g_inputStream8!="");
	default:
		return false;
	}
}

const char* getFullSpecPath()
{
	static std::string res("");
	static bool ran_once = false;

	if (!ran_once) {
		static std::string pathConfigString("SPECSPATH");

		// add the path from the environment variable
		char* envpath = getenv(pathConfigString.c_str());
		if (envpath && envpath[0]) {
			char* envpath_copy = strdup(envpath);
			char* envpath_ctx = envpath_copy;
			char* onePath = strtok_r(envpath_copy, PATH_LIST_SEPARATOR, &envpath_ctx);
			while (onePath) {
				if (res.length()>0) res += PATH_LIST_SEPARATOR;
				res += onePath;
				onePath = strtok_r(nullptr, PATH_LIST_SEPARATOR, &envpath_ctx);
			}
			free(envpath_copy);
		}

		// Also add from the configuration string
		if (configSpecLiteralExists(pathConfigString)) {
			char* configPath = strdup(configSpecLiteralGet(pathConfigString).c_str());
			char* configPath_ctx = configPath;
			char* onePath = strtok_r(configPath, PATH_LIST_SEPARATOR, &configPath_ctx);
			while (onePath) {
				if (res.length()>0) res += PATH_LIST_SEPARATOR;
				res += onePath;
				onePath = strtok_r(nullptr, PATH_LIST_SEPARATOR, &configPath_ctx);
			}
			free(configPath);
		}

		// Use the default if all else fails
		if (res.empty()) {
			char* parentPath = getenv(DEFAULT_SPECS_PARENT_DIR);
			if (parentPath && parentPath[0]) {
				res += parentPath;
			} else {
				res += FALLBACK_SPECS_PARENT_DIR;
			}
			res += PATHSEP;
			res += "specs";
		}

		ran_once = true;
	}

	return res.c_str();
}
