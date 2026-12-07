"""Tests for shell-command construction and SVG/library actions."""

import tempfile
import unittest

from cpp_test_support import FACTORY_SOURCE, compile_and_run, definitions


STUBS = r'''
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <set>
#include <string>
#include <vector>
using namespace std;

#define FAUST_PDF_LIBRARY "library.pdf"
vector<string> posts;
void post(const char* format, ...) {
    char text[512];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    posts.push_back(text);
}

vector<string> commands;
vector<int> command_results;
int test_system(const char* command) {
    commands.push_back(command);
    if (command_results.empty()) return 0;
    int result = command_results.front();
    command_results.erase(command_results.begin());
    return result;
}
#define system test_system

// Stand-in for libfaust's generateAuxFilesFromString: records its call, draws the diagram
// ('-O' folder, '<name>-svg/process.svg') when 'draw_succeeds', writes the '-o' file, and
// returns false with no message, as libfaust does with '-e'
int aux_calls = 0;
bool draw_succeeds = true;
string aux_name, aux_source;
vector<string> aux_argv;
bool generateAuxFilesFromString(const string& name, const string& source, int argc, const char* argv[], string& error) {
    ++aux_calls;
    aux_name = name;
    aux_source = source;
    aux_argv.assign(argv, argv + argc);
    assert(argv[argc] == nullptr);
    string folder, output;
    for (int i = 0; i + 1 < argc; ++i) {
        if (string(argv[i]) == "-O") folder = argv[i + 1];
        if (string(argv[i]) == "-o") output = argv[i + 1];
    }
    ofstream(folder + "/" + output) << "expanded";
    if (draw_succeeds) {
        mkdir((folder + name + "-svg").c_str(), 0755);
        ofstream(folder + name + "-svg/process.svg") << "<svg/>";
    } else {
        error = "ERROR : undefined symbol : foo";
    }
    return false;
}
static bool exists(const string& path) { struct stat info; return stat(path.c_str(), &info) == 0; }

const char* TEXT_APPL_LIST[] = {
    "Visual\\ Studio\\ Code", "Atom", "Smultron", "TextWrangler", "TextExit", ""
};

struct dsp_factory {};
using llvm_dsp_factory = dsp_factory;
using interpreter_dsp_factory = dsp_factory;
int llvm_deletions = 0;
int interpreter_deletions = 0;
void deleteDSPFactory(llvm_dsp_factory* factory) { if (factory) ++llvm_deletions; delete factory; }
void deleteInterpreterDSPFactory(interpreter_dsp_factory* factory) {
    if (factory) ++interpreter_deletions;
    delete factory;
}

class faustgen_factory {
public:
    string fDrawPath;
    int fFaustNumber = 0;
    set<string> fLibraryPath;
    vector<string> fOptions;
    char** fSourceCode = nullptr;
    long fSourceCodeSize = 0;
    bool fSVGReady = false;

    bool try_open_svg();
    void open_svg();
    void remove_svg();
    bool generate_svg();
    bool open_file(const char*);
    bool open_file(const char*, const char*);
    void display_svg();
    void display_documentation();
    void display_libraries_aux(const char*);
    void display_libraries();
};
'''


CASES = r'''
int main() {
    faustgen_factory factory;
    factory.fFaustNumber = 7;
    factory.fDrawPath = "/tmp/faust draw/";

    assert(factory.try_open_svg());
#ifdef WIN32
    assert(commands.back() == "type \"file:////tmp/faust draw/faustgen-7-svg/process.svg\"");
#else
    assert(commands.back() == "open \"file:///tmp/faust draw/faustgen-7-svg/process.svg\"");
#endif
    size_t commands_before = commands.size();
    factory.fDrawPath = "/tmp/$unsafe/";
    assert(!factory.try_open_svg());
    factory.open_svg();
    factory.remove_svg();
    assert(commands.size() == commands_before);

    factory.fDrawPath = "/tmp/faust draw/";
    factory.open_svg();
#ifdef WIN32
    assert(commands.back() == "start \"\" \"file:////tmp/faust draw/faustgen-7-svg/process.svg\"");
#else
    assert(commands.back() == "open \"file:///tmp/faust draw/faustgen-7-svg/process.svg\"");
#endif
    factory.remove_svg();
#ifdef WIN32
    assert(commands.back() == "rmdir /S/Q \"/tmp/faust draw/faustgen-7-svg\"");
#else
    assert(commands.back() == "rm -r \"/tmp/faust draw/faustgen-7-svg\"");
#endif

    // Unsafe search paths are skipped; safe paths are tried until one succeeds.
    factory.fLibraryPath = {"/bad;/", "/good path/", "/other/"};
    command_results = {1, 0};
    commands_before = commands.size();
    assert(factory.open_file("filters.lib"));
    assert(commands.size() == commands_before + 2);
    assert(commands[commands_before].find("/bad;/") == string::npos);
    assert(commands[commands_before].find("/good path/filters.lib") != string::npos);
    assert(commands[commands_before + 1].find("/other/filters.lib") != string::npos);

    factory.fLibraryPath = {"/safe/"};
    command_results.clear();
    assert(factory.open_file("Atom", "maths.lib"));
#ifdef WIN32
    assert(commands.back() == "start \"\" Atom \"/safe/maths.lib\"");
#else
    assert(commands.back() == "open -a Atom \"/safe/maths.lib\"");
#endif

    factory.display_documentation();
    assert(commands.back().find("https://faustdoc.grame.fr/manual/introduction") != string::npos);

    // The diagram is drawn only when asked, without compiling: '-e' and the expanded source
    // removed at once, the library paths and the options but '-opt'; then it is opened
    char cwd[1024];
    assert(getcwd(cwd, sizeof(cwd)));
    string draw = string(cwd) + "/draw/";
    mkdir(draw.c_str(), 0755);
    factory.fDrawPath = draw;
    factory.fLibraryPath = {"/libs/"};
    factory.fOptions = {"-pn", "p2", "-opt", "3", "-single"};
    char source[] = "process = _;";
    char* handle = source;
    factory.fSourceCode = &handle;
    factory.fSourceCodeSize = long(strlen(source));
    command_results.clear();
    factory.display_svg();
    assert(aux_calls == 1 && factory.fSVGReady);
    assert(aux_name == "faustgen-7" && aux_source == "process = _;");
    assert((aux_argv == vector<string>{"-svg", "-e", "-O", draw, "-o", "faustgen-7-expanded.dsp",
                                       "-I", "/libs/", "-pn", "p2", "-single"}));
    assert(exists(draw + "faustgen-7-svg/process.svg") && !exists(draw + "faustgen-7-expanded.dsp"));
#ifdef WIN32
    assert(commands.back() == "start \"\" \"file:///" + draw + "faustgen-7-svg/process.svg\"");
#else
    assert(commands.back() == "open \"file://" + draw + "faustgen-7-svg/process.svg\"");
#endif
    // Asked again for the same DSP: opened as it is
    factory.display_svg();
    assert(aux_calls == 1);
    // Removed meanwhile (cannot be opened), or the DSP changed: drawn again
    command_results = {1};
    factory.display_svg();
    assert(aux_calls == 2 && factory.fSVGReady);
    factory.fSVGReady = false;
    factory.display_svg();
    assert(aux_calls == 3 && factory.fSVGReady);
    // Not drawn (an error in the source): reported with the message, nothing opened
    factory.fFaustNumber = 9;
    factory.fSVGReady = false;
    draw_succeeds = false;
    size_t before_failure = commands.size();
    factory.display_svg();
    assert(aux_calls == 4 && !factory.fSVGReady);
    assert(posts.back() == "SVG diagram cannot be generated : ERROR : undefined symbol : foo");
    assert(commands.size() == before_failure + 1 && commands.back().find("faustgen-9-svg") != string::npos);  // remove_svg only
    assert(!exists(draw + "faustgen-9-expanded.dsp"));
    // No source, or no draw path: nothing drawn
    factory.fSourceCodeSize = 0;
    factory.display_svg();
    assert(aux_calls == 4 && !factory.fSVGReady);
    factory.fSourceCodeSize = long(strlen(source));
    factory.fDrawPath = "";
    factory.display_svg();
    assert(aux_calls == 4 && !factory.fSVGReady);
    factory.fFaustNumber = 7;

    // The complete bundled library list is traversed, from all.lib to webaudio.lib.
    commands_before = commands.size();
    command_results.clear();
    factory.fLibraryPath = {"/bundle/"};
    factory.display_libraries();
    vector<string> library_commands(commands.begin() + commands_before, commands.end());
    assert(library_commands.size() >= 42);
    bool saw_all = false, saw_stdfaust = false, saw_webaudio = false;
    for (const auto& command : library_commands) {
        saw_all |= command.find("all.lib") != string::npos;
        saw_stdfaust |= command.find("stdfaust.lib") != string::npos;
        saw_webaudio |= command.find("webaudio.lib") != string::npos;
    }
    assert(saw_all && saw_stdfaust && saw_webaudio);

    cout << "safe commands, SVG lifecycle, documentation, and libraries: OK\n";
}
'''


class FactoryCommandsTest(unittest.TestCase):
    def test_commands_for_all_platform_and_backend_branches(self):
        source = FACTORY_SOURCE.read_text()
        code = definitions(
            source,
            (
                "static bool isSafePathSegment",
                "bool faustgen_factory::try_open_svg",
                "void faustgen_factory::open_svg",
                "void faustgen_factory::remove_svg",
                "bool faustgen_factory::generate_svg",
                "void faustgen_factory::display_svg",
                "bool faustgen_factory::open_file(const char* file)",
                "bool faustgen_factory::open_file(const char* appl",
                "void faustgen_factory::display_documentation",
                "void faustgen_factory::display_libraries_aux",
                "void faustgen_factory::display_libraries()",
            ),
        )
        configurations = (
            ("unix-llvm", ()),
            ("unix-interpreter", ("-DINTERP_BACKEND",)),
            ("windows-llvm", ("-DWIN32",)),
            ("windows-interpreter", ("-DWIN32", "-DINTERP_BACKEND")),
        )
        with tempfile.TemporaryDirectory(prefix="faustgen-commands-") as temporary:
            for name, flags in configurations:
                with self.subTest(configuration=name):
                    compile_and_run(STUBS + code + CASES, temporary, name, flags)


if __name__ == "__main__":
    unittest.main()
