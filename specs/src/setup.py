import os,sys,argparse,subprocess,sysconfig

python_cflags=""
python_ldflags=""
python_version=0

def run_the_cmd(cmd):
	global platform
	with open("xx.txt","w") as o:
		rc = subprocess.call(cmd,shell=True,stdout=o.fileno(), stderr=o.fileno())
	return rc

def get_the_version(doPrint):
	global explicit_branch
	if explicit_branch == "":
		test_version_cmd = "git branch --show-current > git_output.txt"
		rc = run_the_cmd(test_version_cmd)
		if 0==rc:
			with open("git_output.txt", "r") as output:
				gittag = output.read().strip()
				if doPrint:
					sys.stdout.write("Found git branch <{}>...".format(gittag))
					sys.stdout.flush()
		else:
			if doPrint:
				sys.stdout.write("git not present. Going with <unknown>...")
				sys.stdout.flush()
			gittag = "unknown"

		if platform=="NT":
			os.system("del git_output.txt")
		else:
			os.system("/bin/rm git_output.txt")
	else:
		gittag = explicit_branch
		sys.stdout.write("Set explicitly to <{}>...".format(explicit_branch))
		sys.stdout.flush()

	if gittag.startswith("dev-"):
		if doPrint:
			sys.stdout.write("Yes, going with that.")
		return gittag
	
	base_version = os.environ.get("SPECS_VERSION", "").strip()
	if base_version == "":
		try:
			with open("../../VERSION", "r") as version_file:
				base_version = version_file.read().strip()
				sys.stdout.write("Got version {} from file VERSION...".format(base_version))
		except OSError:
			base_version = ""
	else:
		sys.stdout.write("Got version {} from env variable...".format(base_version))
	if base_version.startswith("v"):
		base_version = base_version[1:]
	if base_version == "":
		sys.stderr.write("\nCould not determine the base version from SPECS_VERSION or VERSION\n")
		exit(-4)
		
	if base_version.endswith("-alpha") or base_version.endswith("-beta"):
		is_prerelease = True
	else:
		is_prerelease = False

	if gittag == "dev":
		ret = base_version if is_prerelease else "{}-beta".format(base_version)
		if doPrint:
			sys.stdout.write("Setting to <{}>".format(ret))
		return ret
	elif gittag == "stable":
		if is_prerelease:
			sys.stderr.write("\nGot prerelease version {} in the stable branch\n".format(base_version))
			exit(-4)
		if doPrint:
			sys.stdout.write("Setting to <{}>".format(base_version))
		return base_version
	elif gittag == "":
		if doPrint:
			sys.stdout.write("No git branch; Going with {}".format(base_version))
		return base_version
	else:
		if doPrint:
			sys.stdout.write("Non-standard git branch; Going with {}({})".format(gittag,base_version))
		return "{}({})".format(gittag,base_version)

def cleanup_after_compile():
	global compiler_cleanup_cmd,platform
	with open("yy.txt","w") as o:
		subprocess.call(compiler_cleanup_cmd,shell=True,stdout=o.fileno(), stderr=o.fileno())
	if platform=="NT":
		os.system("del yy.txt")
	else:
		os.system("/bin/rm yy.txt")

def cleanup_after_python():
	global platform
	if platform=="NT":
		os.system("del test_script.py")
	else:
		os.system("/bin/rm test_script.py")

def python_search(arg):
	global python_cflags,python_ldflags,python_version,full_python_version,variation
	
	# Get python version
	script = '''
import platform
with open("xx.txt","w") as v:
	v.write(platform.python_version())
'''
	with open("test_script.py","w") as scriptf:
		scriptf.write(script)
	cmd = "{} test_script.py".format(arg)
	rc = run_the_cmd(cmd)
	cleanup_after_python()
	if rc!=0:
		sys.stdout.write("No -- could not get python version from {}.\n".format(arg))
		return False
	with open("xx.txt", "r") as vers:
		version_string = vers.read().strip()
		if version_string[0]=="2":
			python_version=2
		elif version_string[0]=="3":
			python_version=3
		else:
			sys.stdout.write("No -- {} is an unrecognized Python version.\n".format(version_string))
			return False
		full_python_version = version_string
	
	# Get the result of python-config --cflags
	cmd = "{}-config --cflags".format(arg)
	rc = run_the_cmd(cmd)
	if rc!=0:
		sys.stdout.write("No -- could not get cflags from {}-config.\n".format(arg))
		return False
	with open("xx.txt", "r") as flags:
		filtered_flags = ['-g', '-O0', '-O1', '-O2', '-O3', '-Wstrict-prototypes']
		filtered_flags_debug = ['-g', '-O0', '-O1', '-O2', '-O3', '-Wstrict-prototypes', '-Wp,-D_FORTIFY_SOURCE=2', '-D_FORTIFY_SOURCE=2']
		# Multi-word flags to filter: list of (flag, value) tuples to remove
		# For example: ('-arch', 'x86_64') will remove "-arch x86_64" but keep "-arch arm64"
		filtered_multi_flags = [('-arch', 'x86_64')]
		cflags=flags.read().strip().split()
		filter = filtered_flags_debug if variation=="DEBUG" else filtered_flags
		filtered_cflags = []
		i = 0
		while i < len(cflags):
			flag = cflags[i]
			# Check if this flag should be filtered out
			should_filter = False
			if flag in filter:
				should_filter = True
			else:
				# Check multi-word flags
				for multi_flag, multi_value in filtered_multi_flags:
					if flag == multi_flag and i + 1 < len(cflags) and cflags[i + 1] == multi_value:
						should_filter = True
						i += 1  # Skip the next token (the value)
						break
			
			if not should_filter:
				filtered_cflags.append(flag)
			i += 1
		python_cflags = " ".join(filtered_cflags) + " -Wno-deprecated-register -fPIC"
	
	# Get the result of python-config --ldflags
	cmd = "{}-config --ldflags --embed".format(arg)  # first try with --embed needed for python 3.8
	rc = run_the_cmd(cmd)
	if rc!=0:
		cmd = "{}-config --ldflags".format(arg)
		rc = run_the_cmd(cmd)
	if rc!=0:
		sys.stdout.write("No -- could not get ldflags from {}-config.\n".format(arg))
		return False
	with open("xx.txt", "r") as flags:
		python_ldflags=flags.read().strip()
	
	sys.stdout.write("Yes - found version {}.\n".format(full_python_version))
	return True

# The {} placeholder is filled in with the chosen C++ standard flag (e.g.
# --std=c++20 or --std=c++17) once compiler support has been probed below.
cppflags_gcc = "-Werror $(CONDCOMP) {} -I ."
cppflags_clang = "-Werror $(CONDCOMP) {} -I ."
cppflags_vs = "$(CONDCOMP) {} /nologo /I."

body1 = \
"""
CCSRC = $(wildcard cli/*.cc) \
		$(wildcard specitems/*.cc) \
		$(wildcard processing/*.cc) \
		$(wildcard utils/*.cc)
		
# Files that must use tabs (not spaces) for leading whitespace. Add more
# files/globs here as they are brought into compliance; the goal is to
# eventually cover all of CCSRC and its headers.
FORMAT_FILES = utils/PythonIntf.cc utils/PythonIntf.h

TESTSRC = $(wildcard test/*.cc)
TESTS = $(notdir $(basename $(TESTSRC)))
TEST_EXES = $(addprefix $(EXE_DIR)/,$(TESTS))
		
LIBOBJS = $(CCSRC:.cc=.{})
TESTOBJS = $(TESTSRC:.cc=.{})

# build_info.h is regenerated only when one of the core objects would be
# rebuilt (Config.o is excluded to avoid a cycle, since Config.cc includes
# build_info.h).  This keeps an up-to-date tree a no-op instead of forcing a
# spurious header regeneration, Config.o recompile and relink on every build.
BUILD_INFO_DEPS = $(filter-out processing/Config.o processing/Config.obj,$(LIBOBJS))

#default goal
some: check-format directories $(EXE_DIR)/specs $(EXE_DIR)/specs-autocomplete $(BOOK_ALL) $(DOCS_DIR)/manpage

all: check-format directories $(TEST_EXES) $(BOOK_ALL) $(DOCS_DIR)/manpage

specs: check-format directories $(EXE_DIR)/specs

# Fails (without modifying anything) if any file in FORMAT_FILES has a line
# whose leading whitespace (the run of spaces/tabs before the first
# non-blank character) contains a space. Only that leading run is ever
# touched - the rest of each line, and everyone's chosen editor/tool, is
# left alone. Run "make format" to fix in place.
# This is implemented directly in awk (POSIX-specified, present unchanged on
# both Linux and macOS/BSD) rather than via the "unexpand" utility, whose
# option names and default column-stop behavior differ enough between GNU
# and BSD/macOS builds that no single invocation works reliably on both.
CHECK_LEAD_AWK = '{{ \
	line = $$0; \
	n = match(line, /[^ \\t]/); \
	lead = (n > 0) ? substr(line, 1, n - 1) : line; \
	if (index(lead, " ") > 0) {{ bad = 1 }} \
}} \
END {{ exit (bad ? 1 : 0) }}'

FIX_LEAD_AWK = '{{ \
	line = $$0; \
	n = match(line, /[^ \\t]/); \
	if (n > 0) {{ lead = substr(line, 1, n - 1); rest = substr(line, n) }} \
	else {{ lead = line; rest = "" }} \
	col = 0; \
	for (i = 1; i <= length(lead); i++) {{ \
		c = substr(lead, i, 1); \
		if (c == "\\t") {{ col = int(col / tw + 1) * tw }} else {{ col++ }} \
	}} \
	ntabs = int(col / tw); \
	nspaces = col % tw; \
	newlead = ""; \
	for (i = 0; i < ntabs; i++) newlead = newlead "\\t"; \
	for (i = 0; i < nspaces; i++) newlead = newlead " "; \
	print newlead rest \
}}'

.PHONY: check-format
check-format:
	@status=0; \
	for f in $(FORMAT_FILES); do \
		if ! awk $(CHECK_LEAD_AWK) "$$f"; then \
			echo "$$f: leading whitespace uses spaces instead of tabs (run 'make format' to fix)" >&2; \
			status=1; \
		fi; \
	done; \
	exit $$status

.PHONY: format
format:
	@for f in $(FORMAT_FILES); do \
		awk -v tw=4 $(FIX_LEAD_AWK) "$$f" > "$$f.tmp" && mv "$$f.tmp" "$$f"; \
	done

%.obj : %.cc
	$(CXX) $(CPPFLAGS) /Fo$@ /c $<

"""

# GCC/Clang only: build the unit-test harnesses without optimization.  The
# optimizer dominates compile time for the large, macro-heavy test sources
# (e.g. ALUUnitTest.cc takes ~48s at -O3 vs ~5s at -O0, ProcessingTest.cc ~24s
# vs ~3s) and the test executables are never shipped, so optimization buys us
# nothing - the library code they exercise is still built at -O3.  This applies
# to every object in test/ EXCEPT the shipped specs / specs-autocomplete
# binaries (selected via filter-out), so it stays correct even if new tests are
# added.  The trailing -O0 overrides the -O3 in CONDCOMP.  _FORTIFY_SOURCE
# requires an optimizing build (it emits a #warning otherwise, which -Werror
# turns fatal) and its runtime buffer checks are irrelevant for the test
# binaries, so undefine it here.
test_opt_override = \
"""
NONSHIP_TEST_OBJS = $(filter-out test/specs.o test/specs-autocomplete.o,$(TESTOBJS))
$(NONSHIP_TEST_OBJS): test/%.o : test/%.cc
\t$(CXX) $(CPPFLAGS) -Wp,-U_FORTIFY_SOURCE -O0 -c $< -o $@
"""

make_depends = \
"""
DEPS = $(LIBOBJS:.o=.d) $(TESTOBJS:.o=.d)

%.d: %.cc
	@$(CXX) $(CPPFLAGS) $< -MM -MT $(@:.d=.o) >$@
	
-include $(DEPS)
"""

cached_depends = "-include Makefile.cached_depends"

cached_depends_vs = "-include Makefile.cached_depends_vs"

body2 = \
"""	
.PHONY: specs

utils/build_info.h: $(BUILD_INFO_DEPS)
	@python3 generate_build_info.py

run_tests: $(TEST_EXES)
	$(EXE_DIR)/TokenTest
	$(EXE_DIR)/ProcessingTest
	$(EXE_DIR)/ALUUnitTest
	python3 $(TESTS_DIR)/valgrind_specs.py --no_valgrind
	python3 $(TESTS_DIR)/cli_arg_tests.py
	python3 $(TESTS_DIR)/recfm_tests.py

# Run the full clean -> build -> test cycle with the three phases strictly
# serialized, while still compiling in parallel within the build phase.
# Prefer "make -j N ci" over "make -j N clean all run_tests": Make schedules
# the goals named on the command line concurrently under -j, so clean races the
# compiles in all and run_tests can start before all has finished.  Running the
# phases as sequential sub-makes enforces the ordering; each $(MAKE) inherits -j
# through the jobserver, so the all phase still builds in parallel.
.PHONY: ci
ci:
	$(MAKE) clean
	$(MAKE) all
	$(MAKE) run_tests

directories: $(EXE_DIR)

$(EXE_DIR):
	$(MKDIR_C) $@
	
$(EXE_DIR)/%: test/%.{} $(LIBOBJS)
	$(LINKER) {}$@{} {} $^ $(CONDLINK)
		
install_mac: $(EXE_DIR)/specs specs.1.gz
	$(MKDIR_C) /usr/local/bin
	cp $(EXE_DIR)/specs /usr/local/bin/
	cp $(EXE_DIR)/specs-autocomplete /usr/local/bin/
	/bin/rm */*.d
	$(MKDIR_C) /usr/local/share/man/man1
	cp specs.1.gz /usr/local/share/man/man1/
	/bin/rm specs.1.gz
	$(MKDIR_C) /usr/local/share/zsh/site-functions
	cp ../../.github/packaging/specs-completion.zsh /usr/local/share/zsh/site-functions/_specs
	/bin/bash ../../.github/packaging/postinstall_macos
	if [ -f $(DOCS_DIR)/guidebook.pdf ]; then $(MKDIR_C) /usr/local/share/doc/specs && cp $(DOCS_DIR)/guidebook.pdf /usr/local/share/doc/specs/; fi

install_linux: $(EXE_DIR)/specs specs.1.gz
	$(MKDIR_C) /usr/local/bin
	cp $(EXE_DIR)/specs /usr/local/bin/
	cp $(EXE_DIR)/specs-autocomplete /usr/local/bin/
	/bin/rm */*.d
	$(MKDIR_C) /usr/local/share/man/man1
	cp specs.1.gz /usr/local/share/man/man1/
	/bin/rm specs.1.gz
	$(MKDIR_C) /etc/bash_completion.d
	cp ../../.github/packaging/specs-completion.bash /etc/bash_completion.d/specs
	if [ -f $(DOCS_DIR)/guidebook.pdf ]; then $(MKDIR_C) /usr/local/share/doc/specs && cp $(DOCS_DIR)/guidebook.pdf /usr/local/share/doc/specs/; fi

install_win: $(EXE_DIR)/specs.exe
	echo "Please copy the file specs.exe in the EXE dir to a location on the PATH"

uninstall_mac:
	/bin/rm -f /usr/local/bin/specs
	/bin/rm -f /usr/local/bin/specs-autocomplete
	/bin/rm -f /usr/local/share/man/man1/specs.1.gz
	/bin/rm -f /usr/local/share/zsh/site-functions/_specs
	/bin/rm -f /usr/local/share/doc/specs/guidebook.pdf
	/bin/bash ../../.github/packaging/postuninstall_macos

uninstall_linux:
	/bin/rm -f /usr/local/bin/specs
	/bin/rm -f /usr/local/bin/specs-autocomplete
	/bin/rm -f /usr/local/share/man/man1/specs.1.gz
	/bin/rm -f /etc/bash_completion.d/specs
	/bin/rm -f /usr/local/share/doc/specs/guidebook.pdf

uninstall_win:
	echo "Installation on Windows only copies specs.exe to the PATH; nothing to uninstall. Please manually remove specs.exe if desired."
"""

clear_clean_posix = \
"""
clean:
	/bin/rm -rf $(EXE_DIR) */*.d */*.o specs.1.gz $(DOCS_DIR)/guidebook_tmp.md $(DOCS_DIR)/guidebook.pdf $(DOCS_DIR)/manpage
	
clear:
	/bin/rm */*.d */*.o
"""

clear_clean_nt = \
"""
clean:
	del /S *.d *.o *.obj
	del /q $(EXE_DIR)\\*
	rmdir $(EXE_DIR)
	
clear:
	del /S *.d *.o *.obj
"""

manpart = \
"""
$(DOCS_DIR)/manpage: $(DOCS_DIR)/manpage.src $(EXE_DIR)/specs
	$(EXE_DIR)/specs -i $(DOCS_DIR)/manpage.src -o $(DOCS_DIR)/manpage -f $(DOCS_DIR)/resources/manpage_prepare

specs.1.gz: $(DOCS_DIR)/manpage
	cp $(DOCS_DIR)/manpage specs.1
	gzip specs.1
"""

book_part = \
"""
.PHONY: book
book: $(DOCS_DIR)/guidebook.pdf

# The recipe runs $(EXE_DIR)/specs, so it must depend on it - otherwise a
# parallel "make -j all" can start generating the guidebook before specs has
# been linked ("specs: Command not found").
$(DOCS_DIR)/guidebook.pdf: $(DOCS_DIR)/guidebook.md $(DOCS_DIR)/resources/header.tex $(UTILS_DIR)/specs.xml $(UTILS_DIR)/specs.theme $(EXE_DIR)/specs
	$(EXE_DIR)/specs --set docsdir=../docs -i $(DOCS_DIR)/guidebook.md -o $(DOCS_DIR)/guidebook_tmp.md -f $(DOCS_DIR)/resources/guidebook_prepare
	pandoc $(DOCS_DIR)/guidebook_tmp.md -o $(DOCS_DIR)/guidebook.pdf --pdf-engine=xelatex --highlight-style $(UTILS_DIR)/specs.theme --syntax-definition=$(UTILS_DIR)/specs.xml -H $(DOCS_DIR)/resources/header.tex
	/bin/rm $(DOCS_DIR)/guidebook_tmp.md
"""

valid_compilers = ["GCC", "CLANG", "VS"]
valid_variations = ["RELEASE", "DEBUG", "PROF"]
valid_platforms = ["POSIX","NT"]

default_platform = os.name.upper()

if default_platform=="POSIX":
	default_compiler = "GCC"
elif default_platform=="NT":
	default_compiler = "VS"
else:
	sys.stderr.write("Unsupported platform: {}; Assuming POSIX\n".format(platform))
	default_platform = "POSIX"
	default_compiler = "GCC"
	
parser = argparse.ArgumentParser(description="Parse compiler and variation flags")
parser.add_argument("-c", dest="compiler", action="store", default=default_compiler, 
					help="Compiler to be used. Options: {}".format(", ".join(valid_compilers)))
parser.add_argument("-p", dest="platform", action="store", default=default_platform, 
					help="Platform to target. Options: {}".format(", ".join(valid_platforms)))
parser.add_argument("-v", dest="variation", action="store", default="RELEASE", 
					help="Variation to be used. Options: {}".format(", ".join(valid_variations)))
parser.add_argument("--use_cached_depends", dest="ucd", action="store_true", default=None,
					help="Use Cached Depends rather than re-calculating. Necessary for VS")
parser.add_argument("--fast_random", dest="nocrypt", action="store_true", default=None,
					help="Avoid cryptographic random number generators")
parser.add_argument("--os_version", dest="osversion", action="store", default="",
					help="OS version to link against. Available only in Mac OS")
parser.add_argument("--static", dest="static_link", action="store_true", default=False,
                    help="Statically link libstdc++ and, if Python is enabled, libpython")
parser.add_argument("--static_libstdcxx", dest="static_libstdcxx", action="store_true", default=False,
                    help="Statically link libstdc++ only")
parser.add_argument("--no_book", dest="no_book", action="store_true", default=False,
                    help="Avoid building the specs guidebook PDF")
parser.add_argument("--python", dest="pyprefix", action="store", default="",
                    help="Python prefix to use. 'python' is the default, optional if unspecified; 'no' means no.  Examples: 'python', 'python2', 'python3.7', 'no'")
parser.add_argument("--branch", dest="expbranch", action="store", default="",
                    help="branch to use. Useful when building without git. Examples: 'dev', 'stable', 'dev-1.2.0')")
parser.add_argument("--force_cpp17", dest="force_cpp17", action="store_true", default=False,
                    help="Force the C++17 standard even if the compiler supports C++20 (for testing)")
parser.add_argument("--no_alu_debug", dest="no_alu_debug", action="store_true", default=False,
                    help="Do not define ALU_DUMP, so --trace-alu-comp/--trace-alu-run produce no output (GCC/Clang only; Windows VS builds are unaffected)")
args = parser.parse_args()

compiler = args.compiler.upper()
variation = args.variation.upper()
platform = args.platform.upper()
osversion = args.osversion if sys.platform=="darwin" else ""
use_cached_depends = args.ucd
avoid_cryptographic_random = args.nocrypt
python_prefix = args.pyprefix
explicit_branch = args.expbranch
force_cpp17 = args.force_cpp17
no_alu_debug = args.no_alu_debug

# default for use_cached_depends depends on the choice of compiler
if use_cached_depends is None:
	if compiler=="VS":
		use_cached_depends = True
	else:
		use_cached_depends = False
		
if compiler=="VS":
	def_prefix = " /D"
	inc_prefix = "/I"
	lp_prefix = "/LIBPATH"
else:
	def_prefix = " -D"
	inc_prefix = "-I"
	lp_prefix = "-L"

if compiler not in valid_compilers:
	sys.stderr.write("compiler {} is not a valid compiler for specs.\nValid compilers are: {}\n".format(compiler, ", ".join(valid_compilers)))
	exit(-4)

if variation not in valid_variations:
	sys.stderr.write("Variation {} is not a valid variation for specs.\nValid variations are: {}\n".format(variation, ", ".join(valid_variations)))
	exit(-4)

if platform not in valid_platforms:
	sys.stderr.write("Platform {} is not a valid platform for specs.\nValid platforms are: {}\n".format(platform, ", ".join(valid_platforms)))
	exit(-4)
	
sys.stderr.write("Platform={}; Compiler={}; Variation={}; Cached Dependencies={}\n".format(platform,compiler,variation,use_cached_depends))

if compiler=="GCC":
	cxx = "g++"
	if variation=="RELEASE":
		condlink = "-O3"
		condcomp = "-O3"
	elif variation=="DEBUG":
		condlink = "-g"
		condcomp = "-g -DDEBUG"
	else:
		condlink = "-O3 -g"
		condcomp = "-O3 -g"	
elif compiler=="CLANG":
	cxx = "clang++"
	if variation=="RELEASE":
		condlink = "-O3"
		condcomp = "-O3"
	elif variation=="DEBUG":
		condlink = "-g"
		condcomp = "-g -DDEBUG"
	else:
		condlink = "-O3 -g"
		condcomp = "-O3 -g"	
elif compiler=="VS":
	cxx = "cl.exe"
	if variation=="RELEASE":
		condlink = ""
		condcomp = "/O2 /EHsc"
	elif variation=="DEBUG":
		condlink = "/MAP /DEBUG"
		condcomp = "/Zi /EHsc /DDEBUG /DALU_DUMP"
	else:
		condlink = "/Zi /MAP /DEBUG"
		condcomp = "/O2 /Zi /EHsc"	

if args.static_link or args.static_libstdcxx:
	condlink = condlink + " -static-libstdc++"
	
if platform=="NT":
	condcomp = condcomp + "{}WIN64".format(def_prefix)

# ALU_DUMP enables the --trace-alu-comp / --trace-alu-run output.
# --no_alu_debug suppresses it.
# For Windows builds using MSBuild rather than make, it is enabled
# in DEBUG builds but not in RELEASE builds.
if not no_alu_debug:
	condcomp = condcomp + "{}ALU_DUMP".format(def_prefix)

# Other compilers switches go here

if platform=="POSIX":
	mkdir_c = "mkdir -p"
	exe_dir = "../exe"
	tests_dir = "../tests"
	docs_dir = "../docs"
	utils_dir = "../utils"
	clear_clean_part = clear_clean_posix
	compiler_cleanup_cmd = "/bin/rm xx.cc xx.o xx.exe xx.txt a.out"
	bashrc = "/etc/bash.bashrc" if os.path.isfile("/etc/bash.bashrc") else "/etc/bashrc"
elif platform=="NT":
	mkdir_c = "mkdir"
	exe_dir = "..\\exe"
	tests_dir = "..\\tests"
	docs_dir = "..\\docs"
	utils_dir = "..\\utils"
	clear_clean_part = clear_clean_nt
	compiler_cleanup_cmd = "del xx.cc xx.o xx.exe xx.txt"
	bashrc = "/dev/null"
else:
	sys.stderr.write("Logic error: platform {} is not supported.\n".format(platform))
	exit(-4)

body2 = body2.replace("BASHRC", bashrc)

# C++ standard flags, per compiler. cppflags_test_base is the set of flags
# (other than the standard flag) used when probing compiler features below.
if compiler=="VS":
	std_flag_20 = "/std:c++20"
	std_flag_17 = "/std:c++17"
	cppflags_test_base = "/EHsc /nologo"
elif compiler=="CLANG":
	std_flag_20 = "-std=c++20"
	std_flag_17 = "-std=c++17"
	cppflags_test_base = ""
else:
	std_flag_20 = "--std=c++20"
	std_flag_17 = "--std=c++17"
	cppflags_test_base = ""

def cppflags_test_for(std_flag):
	return "{} {}".format(cppflags_test_base, std_flag).strip()

# Test if the compiler exists.  This is probed without pinning a C++ standard
# so that a missing compiler and an unsupported standard are reported as
# distinct failures (the standard is probed right after).
test_compiler_exists_cmd = "{} {} -o xx.o -c xx.cc".format(cxx,cppflags_test_base)
with open("xx.cc", "w") as testfile:
	testfile.write('void iefbr14() {}\n')
sys.stdout.write("Testing compiler exists...")
sys.stdout.flush()
rc = run_the_cmd(test_compiler_exists_cmd)
cleanup_after_compile()
if 0==rc:
	sys.stdout.write("Yes.\n")
else:
	sys.stdout.write("No.  Aborting...\n")
	exit(-4)

# Get compiler version
sys.stdout.write("Getting compiler version...")
sys.stdout.flush()
if compiler == "VS":
	version_cmd = cxx
else:
	version_cmd = "{} --version".format(cxx)
run_the_cmd(version_cmd)
cxx_version = ""
try:
	import re
	with open("xx.txt", "r") as f:
		version_output = f.read()
	m = re.search(r'(\d+\.\d+(?:\.\d+)*)', version_output)
	if m:
		cxx_version = m.group(1)
		sys.stdout.write("{}\n".format(cxx_version))
	else:
		sys.stdout.write("unknown\n")
except:
	sys.stdout.write("unknown\n")

# Determine which C++ standard to build with. C++20 is preferred; the build
# falls back to C++17 if the compiler does not support C++20. --force_cpp17
# skips the C++20 probe (for testing the C++17 code path). If neither standard
# is supported, configuration fails.
#
# The C++20 probe deliberately requires std::format to compile, not just that
# the -std=c++20 flag is accepted. std::format is the last-landing common C++20
# library feature (GCC 13, Apple Clang 15, libc++ 17, MSVC 16.10), so a
# toolchain can accept -std=c++20 yet lack it (e.g. GCC 11/12). Gating on it
# means CPP_STD_LEVEL>=20 is a reliable guard for *all* C++20 features,
# including std::format; toolchains without full C++20 use the C++17 path.
testprog = """
#include <cstddef>
#include <iostream>

int main(int argc, char** argv) 
{
    std::byte b{5};
    std::cout << std::to_integer<int>(b) << std::endl;
    return 0;
}
"""
testprog_cpp20 = """
#include <cstddef>
#include <format>
#include <string>

int main(int argc, char** argv)
{
    std::byte b{5};
    std::string s = std::format("{}", std::to_integer<int>(b));
    return s.empty() ? 1 : 0;
}
"""
def compiler_compiles(std_flag, program):
	with open("xx.cc", "w") as testfile:
		testfile.write(program)
	cmd = "{} {} -o xx.o -c xx.cc".format(cxx,cppflags_test_for(std_flag))
	rc = run_the_cmd(cmd)
	cleanup_after_compile()
	return 0==rc

cpp_std_level = 0
if force_cpp17:
	sys.stdout.write("Testing C++17 support (forced).....")
	sys.stdout.flush()
	if compiler_compiles(std_flag_17, testprog):
		sys.stdout.write("Yes.\n")
		cpp_std_level = 17
	else:
		sys.stdout.write("No.  Aborting...\n")
		exit(-4)
else:
	sys.stdout.write("Testing C++20 support (including std::format).....")
	sys.stdout.flush()
	if compiler_compiles(std_flag_20, testprog_cpp20):
		sys.stdout.write("Yes.\n")
		cpp_std_level = 20
	else:
		sys.stdout.write("No. Testing C++17 support...")
		sys.stdout.flush()
		if compiler_compiles(std_flag_17, testprog):
			sys.stdout.write("Yes.\n")
			cpp_std_level = 17
		else:
			sys.stdout.write("No.  Neither C++20 nor C++17 is supported.  Aborting...\n")
			exit(-4)

sys.stdout.write("Building with C++{}.\n".format(cpp_std_level))
chosen_std_flag = std_flag_20 if cpp_std_level==20 else std_flag_17
cppflags_test = cppflags_test_for(chosen_std_flag)
if compiler=="VS":
	cppflags = cppflags_vs.format(chosen_std_flag)
elif compiler=="CLANG":
	cppflags = cppflags_clang.format(chosen_std_flag)
else:
	cppflags = cppflags_gcc.format(chosen_std_flag)

# Test if the -lstdc++fs linkage flag is needed
testprog = """
#include <iostream>
#include <filesystem>
int main(int argc, char** argv)
{
    std::filesystem::path sp{"."};
    for (auto const& d : std::filesystem::directory_iterator(sp)) {
        std::cout << d.path().stem().string() << "\\n";
    }
    return 0;
}
"""
if compiler == "GCC":
	sys.stdout.write("Testing linkage without the -lstdc++fs flag....")
	sys.stdout.flush()
	with open("xx.cc", "w") as testfile:
		testfile.write(testprog)
	test_fslib_cmd = "{} {} xx.cc".format(cxx,chosen_std_flag)
	rc = run_the_cmd(test_fslib_cmd)
	cleanup_after_compile()
	if 0==rc:
		sys.stdout.write("Success\n")
	else:
		sys.stdout.write("Failed, rc={}\n".format(rc))
		condlink = condlink + " -lstdc++fs"

# Find the version of the code
sys.stdout.write("Figuring out code version...")
sys.stdout.flush()
gittag = get_the_version(True)
sys.stdout.write("\n")

# Test if the compiler supports put_time
test_put_time_cmd = "{} {} -o xx.o -c xx.cc".format(cxx,cppflags_test)
with open("xx.cc", "w") as testfile:
	testfile.write('#include <iomanip>\nvoid x() { std::put_time(NULL,""); }\n')
sys.stdout.write("Testing std::put_time()...")
sys.stdout.flush()
if 0==run_the_cmd(test_put_time_cmd):
	sys.stdout.write("Supported.\n")
	CFG_put_time = True
else:
	sys.stdout.write("not supported.\n")
	CFG_put_time = False
cleanup_after_compile()

# Test if regex_search and regex_replace are supported
test_advanced_regex_cmd = "{} {} -o xx.exe xx.cc".format(cxx,cppflags_test)
with open("xx.cc", "w") as testfile:
	testfile.write('#include <regex>\n')
	testfile.write('int main(int argc, char** argv) {\n')
	testfile.write('    static const char st[]="this subject has a submarine as a subsequence";\n')
	testfile.write('    std::regex e ("\\\\b(sub)([^ ]*)");   // matches words beginning by "sub"\n')
	testfile.write('    bool b = std::regex_search(st,e);\n')
	testfile.write('    return b ? 0 : -4;\n')
	testfile.write('}\n')
sys.stdout.write("Testing std::regex_search()...")
sys.stdout.flush()
if 0==run_the_cmd(test_advanced_regex_cmd):
	sys.stdout.write("Compiled...")
	sys.stdout.flush()
	test_advanced_regex_cmd = "./xx.exe" if platform!="NT" else "xx.exe"
	if 0==run_the_cmd(test_advanced_regex_cmd):
		sys.stdout.write("Supported\n")
		CFG_advanced_regex = True
	else:
		sys.stdout.write("Not supported\n")
		CFG_advanced_regex = False
else:
	sys.stdout.write("Internal error.\n")
	exit(-4)
cleanup_after_compile()
	
# Test if the environment supports a Spanish locale
test_spanish_locale_cmd = "{} {} -o xx.exe xx.cc".format(cxx,cppflags_test)
with open("xx.cc", "w") as testfile:
	testfile.write('#include <locale>\nint main(int argc, char** argv){std::locale l("es_ES"); return 0;}')
sys.stdout.write("Testing Spanish locale (for unit tests)...")
sys.stdout.flush()
if 0==run_the_cmd(test_spanish_locale_cmd):
	sys.stdout.write("Compiled...")
	sys.stdout.flush()
	test_spanish_locale_cmd = "./xx.exe" if platform!="NT" else "xx.exe"
	if 0==run_the_cmd(test_spanish_locale_cmd):
		sys.stdout.write("Supported\n")
		CFG_spanish_locale = True
	else:
		sys.stdout.write("Not supported\n")
		CFG_spanish_locale = False
else:
	sys.stdout.write("Internal error.\n")
	exit(-4)
cleanup_after_compile()

# Test what kind of German locale the environment supports.
test_german_locale_cmd = "{} {} -o xx.exe xx.cc".format(cxx,cppflags_test)
with open("xx.cc", "w") as testfile:
	testfile.write('#include <locale>\n')
	testfile.write('#include <iostream>\n')
	testfile.write('int main(int argc, char** argv) {\n')
	testfile.write('    std::locale l("de_DE");\n')
	testfile.write('    const std::numpunct<char>& facet = std::use_facet<std::numpunct<char> >(l);\n')
	testfile.write('    std::string s = facet.grouping();\n')
	testfile.write('    if (s[0] == 127) {\n')
	testfile.write('        std::cout << "NO-SEP\\n";\n')
	testfile.write('    } else {\n')
	testfile.write('        std::cout << "SEP\\n";\n')
	testfile.write('    }\n')
	testfile.write('    return 0;\n')
	testfile.write('}\n')
sys.stdout.write("Testing German locale (for unit tests)...")
sys.stdout.flush()
if 0==run_the_cmd(test_german_locale_cmd):
	sys.stdout.write("Compiled...")
	sys.stdout.flush()
	test_spanish_locale_cmd = "./xx.exe" if platform!="NT" else "xx.exe"
	if 0==run_the_cmd(test_spanish_locale_cmd):
		with open("xx.txt", "r") as output:
			sep = output.read().strip()
			if sep=="NO-SEP":
				sys.stdout.write("No thousands separator in German locale\n")
				CFG_german_locale = "nosep"
			else:
				sys.stdout.write("Uses thousands separator in German locale\n")
				CFG_german_locale = "sep"
	else:
		sys.stdout.write("Not supported\n")
		CFG_german_locale = False
else:
	sys.stdout.write("Internal error.\n")
	exit(-4)
cleanup_after_compile()

# Test if the environment contains a random number generator
found_random_source = False
rand_source = "rand"

test_rand_cmd = "{} {} -o xx.o -c xx.cc".format(cxx,cppflags_test)
with open("xx.cc", "w") as testfile:
	testfile.write("#include <CommonCrypto/CommonRandom.h>\nvoid x() {}\n")
sys.stdout.write("Testing if the CommonCrypto library is available...")
sys.stdout.flush()
if 0==run_the_cmd(test_rand_cmd):
	sys.stdout.write("Yes.\n")
	if not avoid_cryptographic_random:
		rand_source="CommonCrypto"
		found_random_source = True
else:
	sys.stdout.write("No.\n")
cleanup_after_compile()

test_rand_cmd = "{} {} -o xx.o -c xx.cc".format(cxx,cppflags_test)
with open("xx.cc", "w") as testfile:
	testfile.write("#include <windows.h>\n#include <wincrypt.h>\nvoid x() {}\n")
sys.stdout.write("Testing if the wincrypt library is available...")
sys.stdout.flush()
if 0==run_the_cmd(test_rand_cmd):
	sys.stdout.write("Yes.\n")
	if not found_random_source and not avoid_cryptographic_random:
		rand_source="wincrypt"
		found_random_source = True
else:
	sys.stdout.write("No.\n")
cleanup_after_compile()
	
test_rand_cmd = "{} {} -o xx.o -c xx.cc".format(cxx,cppflags_test)
with open("xx.cc", "w") as testfile:
	testfile.write("#include <stdlib.h>\nint x() { return drand48_r(NULL, NULL); }\n")
sys.stdout.write("Testing if the rand48 extension to stdlib is available...")
sys.stdout.flush()
if 0==run_the_cmd(test_rand_cmd):
	sys.stdout.write("Yes.\n")
	if not found_random_source:
		rand_source="rand48"
		found_random_source = True
else:
	sys.stdout.write("No.\n")
cleanup_after_compile()
	
#
# Python support
sys.stdout.write("Testing if Python support is available...")	
sys.stdout.flush()
if platform=="NT":
	if python_prefix=="no":
		sys.stdout.write("Python support configured off.\n")
		CFG_python = False
	else:
		cv = sysconfig.get_config_vars()
		python_prefix = cv['prefix']
		python_ver = cv['py_version_nodot']
		full_python_version = cv['py_version']
		python_version = int(python_ver[0])
		python_cflags = '{} "{}\\include"'.format(inc_prefix,python_prefix)
		python_ldflags = '"{}\\libs\\python{}.lib"'.format(python_prefix,python_ver)
		sys.stdout.write("configured for Python version {}.\n".format(cv['py_version']))
		CFG_python = True
else:
	python_yes = (python_prefix=="yes")
	if python_prefix=="" or python_prefix=="yes":
		try:
			python_prefix = sys.executable.split('/')[-1]
			if len(python_prefix) < len("python"):
				python_prefix = "python"
		except:
			python_prefix = "python"
		CFG_python = python_search(python_prefix)
		os.system("/bin/rm xx.txt")
		if python_yes and not CFG_python:
			sys.stdout.write("Python support not found.\n")
			exit(-4)

	elif python_prefix=="no":
		sys.stdout.write("Python support configured off.\n")
		CFG_python = False
		full_python_version = "N/A"
	else:
		rc = python_search(python_prefix)
		os.system("/bin/rm xx.txt")
		if rc:
			CFG_python = True
		else:
			sys.stdout.write("\nFailed to make Makefile. Python support is not properly configured.\n")
			exit(-4)

# RegEx different grammars.
# std::regex behaves differently across standard library implementations for
# the non-ECMAScript grammars (basic/extended/awk/grep/egrep). REGEX_GRAMMARS
# is set to a platform name so that aluRegex.cc can decide, at runtime, which
# of those grammars are currently known to produce non-conformant results and
# should trigger a warning.
if sys.platform=="darwin":
	regex_grammars_platform = "mac"
elif compiler=="VS":
	regex_grammars_platform = "windows"
else:
	regex_grammars_platform = "linux"
condcomp = condcomp + '{}REGEX_GRAMMARS="{}"'.format(def_prefix,regex_grammars_platform)
	
condcomp = condcomp + '{}GITTAG="{}"'.format(def_prefix,gittag)

# Expose the C++ standard level to the code so features can be written in two
# versions (e.g. #if CPP_STD_LEVEL >= 20).
condcomp = condcomp + "{}CPP_STD_LEVEL={}".format(def_prefix,cpp_std_level)

if CFG_put_time:
	condcomp = condcomp + "{}PUT_TIME__SUPPORTED".format(def_prefix)
	
if CFG_spanish_locale:
	condcomp = condcomp + "{}SPANISH_LOCALE_SUPPORTED".format(def_prefix)

if CFG_german_locale == "sep":
	condcomp = condcomp + "{}GERMAN_LOCALE_HAS_SEP".format(def_prefix)

if CFG_advanced_regex:
	condcomp = condcomp + "{}ADVANCED_REGEX_FUNCTIONS".format(def_prefix)
	
if rand_source is not None:
	condcomp = condcomp + "{}ALURAND_{}".format(def_prefix,rand_source)

cxx_display = "{} {}".format(cxx, cxx_version) if cxx_version else cxx
if (CFG_python==True) & (full_python_version!="N/A"):
	literalPlatform = "{} ({}) system using the {} compiler with C++{} and Python {} - {} variation".format(platform,sys.platform,cxx_display,cpp_std_level,full_python_version,variation.lower())
else:
	literalPlatform = "{} ({}) system using the {} compiler with C++{} and no Python - {} variation".format(platform,sys.platform,cxx_display,cpp_std_level,variation.lower())
condcomp = condcomp + '{}LITERAL_PLATFORM="{}"'.format(def_prefix,literalPlatform)

if CFG_python:
	condcomp = condcomp + " " + python_cflags + "{}PYTHON_VER_{}".format(def_prefix,python_version) \
	                                   + "{}PYTHON_FULL_VER={}".format(def_prefix,full_python_version)
	
	# Determine if we should bundle Python (only on GitHub CI builds)
	bundle_python = (os.environ.get("SPECS_BUILD_SOURCE", "local") == "github") and CFG_python
	
	if args.static_link and platform!="NT":
		# Statically link libpython so the binary works regardless of the
		# Python version installed on the target system.
		# Also define the path where the bundled stdlib will be installed.
		# Py_SetPythonHome expects a prefix; Python looks for lib/python3.X/ under it.
		condcomp = condcomp + '{}PYTHON_STDLIB_PATH=\\"/usr/lib/specs/python\\"'.format(def_prefix)
		static_pyldflags = []
		for flag in python_ldflags.split():
			if flag.startswith("-lpython"):
				static_pyldflags.append("-Wl,-Bstatic")
				static_pyldflags.append(flag)
				static_pyldflags.append("-Wl,-Bdynamic")
			else:
				static_pyldflags.append(flag)
		# The static libpython archive includes built-in extension modules
		# (pyexpat, zlib, etc.) that depend on these system libraries.
		static_pyldflags.extend(["-lexpat", "-lz"])
		# Older libpython static archives may not be PIE-compatible, so disable PIE
		static_pyldflags.append("-no-pie")
		condlink = condlink + " " + " ".join(static_pyldflags)
	elif bundle_python and platform!="NT":
		# Bundle the shared libpython and stdlib, and point the binary at them.
		# The install prefix differs per platform: the macOS .pkg installs under
		# /usr/local, while the Linux RPM/DEB packages install under /usr.
		if sys.platform=="darwin":
			bundle_prefix = "/usr/local/lib/specs/python"
		else:
			bundle_prefix = "/usr/lib/specs/python"
		# The rpath must match the platlibdir of the Python being bundled
		# (e.g. "lib" on Debian/Ubuntu, "lib64" on Fedora/RHEL) so that the
		# dynamic linker finds libpython in the correct subdirectory.
		platlibdir = sys.platlibdir
		# Define the path where the bundled stdlib will be installed
		condcomp = condcomp + '{}PYTHON_STDLIB_PATH=\\"{}\\"'.format(def_prefix, bundle_prefix)
		# Add rpath so the bundled libpython is found first.
		# On Linux, --disable-new-dtags emits DT_RPATH instead of DT_RUNPATH;
		# DT_RPATH is searched before ld.so.cache, ensuring the bundled
		# libpython takes precedence over any system-installed libpython3.12.
		# macOS uses Apple ld which does not support --disable-new-dtags, and
		# does not need it (install_name_tool rewrites the dylib reference).
		if sys.platform=="darwin":
			rpath_flags = "-Wl,-rpath,{}/lib".format(bundle_prefix)
		else:
			rpath_flags = "-Wl,--disable-new-dtags,-rpath,{}/{}".format(bundle_prefix, platlibdir)
		condlink = condlink + " " + rpath_flags + " " + python_ldflags
	else:
		condlink = condlink + " " + python_ldflags
else:
	condcomp = condcomp + "{}SPECS_NO_PYTHON".format(def_prefix) \
	                                   + "{}PYTHON_FULL_VER=N/A".format(def_prefix)
	
if osversion != "":
	condlink = condlink + " -mmacosx-version-min={}".format(osversion)

# Add pytest.py to run_tests if Python support is available
if CFG_python:
	body2 = body2.replace(
		"python3 $(TESTS_DIR)/recfm_tests.py",
		"python3 $(TESTS_DIR)/recfm_tests.py\n\tpython3 $(TESTS_DIR)/pytest.py"
	)

sys.stdout.write("Testing is pandoc, xelatex and soul.sty are available...")
sys.stdout.flush()
if args.no_book:
	sys.stdout.write("Doesn't matter. Guidebook generation is configured off.\n")
	CFG_book = False
else:
	# Test if the guidebook PDF can be built (requires both pandoc and the
	# xelatex engine).  The "book" target is always written to the Makefile, but
	# it is only added to "all" and "some" when both tools are available.
	CFG_pandoc = (0 == run_the_cmd("pandoc --version"))
	sys.stdout.write("Yes," if CFG_pandoc else "No,")

	CFG_xelatex = (0 == run_the_cmd("xelatex --version"))
	sys.stdout.write(" yes" if CFG_xelatex else " no")
	
	CFG_soul = (0 == run_the_cmd("kpsewhich soul.sty"))
	sys.stdout.write(" and yes. " if CFG_soul else " and no. ")

	if os.path.isfile("xx.txt"):
		os.remove("xx.txt")

	CFG_book = CFG_pandoc and CFG_xelatex and CFG_soul
	sys.stdout.write("Guidebook generation is {}.\n".format("enabled" if CFG_book else "disabled"))

# Generate build_info.h (so it exists before the first compile; it is
# regenerated on every build by the utils/build_info.h Makefile target)
subprocess.call([sys.executable, "generate_build_info.py"])

with open("Makefile", "w") as makefile:
	makefile.write("CXX={}\n".format(cxx))
	makefile.write("LINKER={}\n".format("link.exe" if (compiler=="VS") else cxx))
	makefile.write("CONDCOMP={}\n".format(condcomp))
	makefile.write("CONDLINK={}\n".format(condlink))
	makefile.write("MKDIR_C={}\n".format(mkdir_c))
	makefile.write("EXE_DIR={}\n".format(exe_dir))
	makefile.write("TESTS_DIR={}\n".format(tests_dir))
	makefile.write("DOCS_DIR={}\n".format(docs_dir))
	makefile.write("UTILS_DIR={}\n".format(utils_dir))
	makefile.write("BOOK_ALL={}\n".format("book" if CFG_book else ""))
	makefile.write("CPPFLAGS = {}\n".format(cppflags))
	
	if compiler=="VS":
		body1fmt = body1.format("obj","obj")
		body2fmt = body2.format("obj","/OUT:",".exe","advapi32.lib")
	elif compiler=="CLANG":
		body1fmt = body1.format("o","o")
		body2fmt = body2.format("o", "-o ", "", "-pthread")
	else:
		body1fmt = body1.format("o","o")
		body2fmt = body2.format("o", "-o ", "", "-pthread")
	
	makefile.write("{}\n".format(body1fmt))
	if compiler!="VS":
		makefile.write("{}\n".format(test_opt_override))
	if use_cached_depends:
		if compiler=="VS":
			makefile.write("\n{}\n".format(cached_depends_vs))
		else:
			makefile.write("\n{}\n".format(cached_depends))
	else:
		makefile.write("\n{}\n".format(make_depends))
	makefile.write("{}\n".format(body2fmt))
	makefile.write("{}\n".format(clear_clean_part))
	makefile.write("{}\n".format(book_part))

	if sys.platform=="darwin":
		makefile.write("{}\n\ninstall: install_mac\n\nuninstall: uninstall_mac\n".format(manpart))
	elif platform=="NT":
		makefile.write("install: install_win\n\nuninstall: uninstall_win\n")
	else:
		makefile.write("{}\n\ninstall: install_linux\n\nuninstall: uninstall_linux\n".format(manpart))

sys.stderr.write("Makefile created.\n")
