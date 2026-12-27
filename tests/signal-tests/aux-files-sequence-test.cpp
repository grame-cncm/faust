/************************************************************************
 FAUST compiler
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This program is free software; you can redistribute it and/or modify
 it under the terms of the GNU Lesser General Public License as published by
 the Free Software Foundation; either version 2.1 of the License, or
 (at your option) any later version.
 ************************************************************************/

// Repeated generateAuxFilesFromString calls writing a textual backend to a file (-o), in one
// libfaust context, must each succeed and write what one call writes in a fresh process.
//
//   aux-files-sequence-test seq <rounds> <lang>...   every round of every case in one context
//   aux-files-sequence-test one <lang> [-double]     one case alone
//
// A case is a program, a backend and a precision. seq stops nowhere : it reports every call
// that is refused or writes a file that differs from the first call of its case, exits 1 if
// there is one, and prints the first file of each case. The Makefile target
// check-aux-files-sequence compares this print with the outputs of fresh processes, and
// check-aux-files-vptr runs seq against a libfaust whose backend containers are built with
// -fsanitize=vptr, which reports a stream used as a type it is not.

#include <stdlib.h>
#include <unistd.h>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "libfaust.h"

using namespace std;

static const vector<pair<const char*, const char*>> kPrograms = {
    {"id", "process = _;"},
    // a table, filled at init and read in compute
    {"table", "process = _ <: _, rdtable(16, +(1)~_, int(_)&15) :> _;"},
};
// the clock regions, whose zones are trees with symbols of their own
static const vector<pair<const char*, const char*>> kRegions = {
    {"regions", "process = _ <: ondemand(+(1)~_)(_ > 0), upsampling(+~*(0.5))(2), interleaved(1, 1, (_, *(2)));"},
    {"selection", "process = (int, _) : oneof(1, 1, (+~_, *(0.5), mem));"},
    {"spectral", "process = spectral(8, 2, 4, par(i, 10, _ <: _, _' :> *(0.5)));"},
};

// the programs that a backend compiles
static vector<pair<const char*, const char*>> programs(const string& lang)
{
    vector<pair<const char*, const char*>> res = kPrograms;
    if (lang == "cpp" || lang == "c" || lang == "ocpp" || lang == "wast") {
        res.insert(res.end(), kRegions.begin(), kRegions.end());
    }
    return res;
}

static string gDir;

// the file written by one call, or "REFUSED <first line of the error>"
static string generate(const char* name, const char* code, const string& lang, bool dbl,
                       const string& file, bool& ok)
{
    string              path = gDir + "/" + file;
    vector<const char*> argv = {"-lang", lang.c_str(), "-o", path.c_str()};
    if (dbl) {
        argv.push_back("-double");
    }
    string err;
    ok = generateAuxFilesFromString(name, code, int(argv.size()), argv.data(), err) && err.empty();
    if (!ok) {
        unlink(path.c_str());
        return "REFUSED " + err.substr(0, err.find('\n')) + "\n";
    }
    ifstream      in(path);
    stringstream text;
    text << in.rdbuf();
    unlink(path.c_str());
    return text.str();
}

static string header(const char* name, const string& lang, bool dbl)
{
    return string("== ") + name + " -lang " + lang + (dbl ? " -double" : "") + "\n";
}

static bool makeDir()
{
    const char* tmp = getenv("TMPDIR");
    string      tpl = string((tmp && *tmp) ? tmp : "/tmp") + "/faust-aux-XXXXXX";
    vector<char> buf(tpl.begin(), tpl.end());
    buf.push_back(0);
    if (!mkdtemp(buf.data())) {
        cerr << "cannot create a temporary directory" << endl;
        return false;
    }
    gDir = buf.data();
    return true;
}

int main(int argc, char** argv)
{
    string mode = (argc > 1) ? argv[1] : "";
    if (mode == "seq" && argc > 3 && atoi(argv[2]) > 0 && makeDir()) {
        int            rounds = atoi(argv[2]);
        vector<string> langs(argv + 3, argv + argc);
        vector<string> first;
        int            calls = 0, bad = 0;
        for (int r = 1; r <= rounds; r++) {
            size_t c = 0;
            for (const auto& lang : langs) {
                for (bool dbl : {false, true}) {
                    for (const auto& p : programs(lang)) {
                        // the output path changes length from call to call, as a client
                        // naming its files after a counter or a time does
                        string file = "g" + to_string(++calls) + "." + lang;
                        bool   ok;
                        string text = generate(p.first, p.second, lang, dbl, file, ok);
                        if (r == 1) {
                            first.push_back(text);
                        }
                        if (!ok || text != first[c]) {
                            bad++;
                            cout << "call " << calls << ", round " << r << ", "
                                 << header(p.first, lang, dbl).substr(3)
                                 << (ok ? "differs from the first call\n" : text);
                        }
                        c++;
                    }
                }
            }
        }
        rmdir(gDir.c_str());
        size_t c = 0;
        for (const auto& lang : langs) {
            for (bool dbl : {false, true}) {
                for (const auto& p : programs(lang)) {
                    cout << header(p.first, lang, dbl) << first[c++];
                }
            }
        }
        cerr << calls << " calls in one context, " << bad << " refused or different" << endl;
        return bad ? 1 : 0;
    }
    if (mode == "one" && argc > 2 && makeDir()) {
        string lang = argv[2];
        bool   dbl  = (argc > 3) && string(argv[3]) == "-double";
        int    bad  = 0;
        for (const auto& p : programs(lang)) {
            bool ok;
            cout << header(p.first, lang, dbl) << generate(p.first, p.second, lang, dbl, "g.out", ok);
            bad += !ok;
        }
        rmdir(gDir.c_str());
        return bad ? 1 : 0;
    }
    cerr << "usage : aux-files-sequence-test seq <rounds> <lang>... | one <lang> [-double]"
         << endl;
    return 1;
}
