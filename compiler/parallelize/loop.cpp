/************************************************************************
 ************************************************************************
 FAUST compiler
    Copyright (C) 2003-2018 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This program is free software; you can redistribute it and/or modify
 it under the terms of the GNU Lesser General Public License as published by
 the Free Software Foundation; either version 2.1 of the License, or
 (at your option) any later version.

 This program is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU Lesser General Public License for more details.

 You should have received a copy of the GNU Lesser General Public License
 along with this program; if not, write to the Free Software
 Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 ************************************************************************
 ************************************************************************/

#include "loop.hh"

#include <algorithm>
#include <map>
#include <set>
#include <vector>

#include "Text.hh"
#include "global.hh"

using namespace std;

/**
 * Print a list of lines.
 * @param n number of tabs of indentation
 * @param lines list of lines to be printed
 * @param fout output stream
 */
/// The blocks of a condition, from the outermost to the innermost (statement.hh)
static vector<string> blocksOf(const string& condition)
{
    vector<string> blocks;
    if (condition.empty()) {
        return blocks;
    }
    size_t from = 0;
    for (size_t sep = condition.find(kBlockSeparator); sep != string::npos;
         sep        = condition.find(kBlockSeparator, from)) {
        blocks.push_back(condition.substr(from, sep - from));
        from = sep + 1;
    }
    blocks.push_back(condition.substr(from));
    return blocks;
}

/// true for the header of a selection of circuits, "switch n (s)", whose size and selector are
/// then given
static bool isSwitch(const string& block, int& n, string& selector)
{
    if (block.compare(0, 7, "switch ") != 0) {
        return false;
    }
    const size_t open = block.find('('), close = block.find(')');
    n                 = stoi(block.substr(7, open - 7));
    selector          = block.substr(open + 1, close - open - 1);
    return true;
}

/// The mark of the header of a selection whose selector does not change in the loop, "held k" (k
/// numbers the selectors), "" for another block
static string heldMark(const string& block)
{
    const size_t mark = block.find(" held ");
    return (block.compare(0, 7, "switch ") == 0 && mark != string::npos) ? block.substr(mark) : "";
}

static void printlines(int n, list<Statement>& lines, ostream& fout)
{
    // the blocks that are open : a statement closes those its condition does not have,
    // then opens those that are new
    struct Open {
        string      block;
        string      end;       // what closes it, "" for a block that is not printed
        int         size = 0;  // the number of cases of a selection, 0 for another block
        bool        complete = false;  // a selection whose cases are all there, each one in one piece
        set<string> cases;             // the cases of a selection already opened
    };
    vector<Open> open;
    auto         close = [&](size_t keep) {
        while (open.size() > keep) {
            const string end = open.back().end;
            open.pop_back();
            if (!end.empty()) {
                n--;
                tab(n, fout);
                fout << end;
            }
        }
    };
    vector<vector<string>> paths;
    for (const Statement& s : lines) {
        paths.push_back(blocksOf(s.condition()));
    }
    // true when the selection of 'size' circuits opened at the depth d by the statement k has all
    // its cases, each one in one piece, before another block or statement interrupts it
    auto isComplete = [&](size_t k, size_t d, int size) {
        const vector<string> head(paths[k].begin(), paths[k].begin() + d + 1);
        set<string>          cases;
        string               current;
        for (size_t l = k; l < paths.size() && paths[l].size() > d + 1 && equal(head.begin(), head.end(), paths[l].begin());
             l++) {
            const string& c = paths[l][d + 1];
            if (c != current && !cases.insert(c).second) {
                return false;
            }
            current = c;
        }
        return int(cases.size()) == size;
    };
    size_t line = 0;
    for (Statement& s : lines) {
        const vector<string>& blocks = paths[line];
        size_t                common = 0;
        while (common < open.size() && common < blocks.size() && open[common].block == blocks[common]) {
            common++;
        }
        if (common > 0 && common < blocks.size() && open[common - 1].size != 0 &&
            open[common - 1].cases.count(blocks[common])) {
            common--;  // a case that comes back : a second selection, a case has one place in each
        }
        close(common);
        for (size_t k = common; k < blocks.size(); k++) {
            int    size;
            string selector;
            if (isSwitch(blocks[k], size, selector)) {
                Open selection{blocks[k], (size == 2) ? "" : "}", size, isComplete(line, k, size), {}};
                open.push_back(selection);
                if (size == 2) {
                    continue;  // printed by its cases
                }
                tab(n, fout);
                fout << "switch (" << selector << ") {";
            } else if (k > 0 && isSwitch(blocks[k - 1], size, selector)) {
                const string number = blocks[k].substr(5);
                open.back().cases.insert(blocks[k]);
                const bool last = open.back().complete && int(open.back().cases.size()) == size;
                tab(n, fout);
                if (size == 2) {
                    fout << (last ? "else {" : "if (" + selector + " == " + number + ") {");
                    open.push_back({blocks[k], "}"});
                } else {
                    fout << (last ? "default: {" : "case " + number + ": {");
                    open.push_back({blocks[k], "} break;"});
                }
            } else {
                tab(n, fout);
                if (blocks[k].compare(0, 4, "for ") == 0) {
                    fout << blocks[k] << " {";
                } else {
                    fout << "if (" << blocks[k] << ") {";
                }
                open.push_back({blocks[k], "}"});
            }
            n++;
        }
        tab(n, fout);
        fout << s.code();
        line++;
    }
    close(0);
}

/**
 * Create a recursive loop.
 * @param recsymbol the recursive symbol defined in this loop
 * @param encl the enclosing loop
 * @param size the number of iterations of the loop
 */
Loop::Loop(Tree recsymbol, Loop* encl, const string& size)
    : fIsRecursive(true),
      fRecSymbolSet(singleton(recsymbol)),
      fEnclosingLoop(encl),
      fSize(size),
      fOrder(-1),
      fIndex(-1),
      fUseCount(0),
      fPrinted(0)
{
}

/**
 * Create a non recursive loop.
 * @param encl the enclosing loop
 * @param size the number of iterations of the loop
 */
Loop::Loop(Loop* encl, const string& size)
    : fIsRecursive(false),
      fRecSymbolSet(gGlobal->nil),
      fEnclosingLoop(encl),
      fSize(size),
      fOrder(-1),
      fIndex(-1),
      fUseCount(0),
      fPrinted(0)
{
}

/**
 * A loop with recursive dependencies can't be run alone.
 * It must be included into another loop.
 * returns true is this loop has recursive dependencies
 * and must be included in an enclosing loop
 */

bool Loop::hasRecDependencyIn(Tree S)
{
    Loop* l = this;
    while (l && isNil(setIntersection(l->fRecSymbolSet, S))) {
        l = l->fEnclosingLoop;
    }
    return l != 0;
}

/**
 * Test if a loop is empty that is if it contains no lines of code.
 * @return true if the loop is empty
 */
bool Loop::isEmpty()
{
    return fPreCode.empty() && fExecCode.empty() && fPostCode.empty() &&
           (fExtraLoops.begin() == fExtraLoops.end());
}

/**
 * Add a line of pre code (begin of the loop)
 */
void Loop::addPreCode(const Statement& stmt)
{
    // cerr << this << "->addExecCode " << str << endl;
    fPreCode.push_back(stmt);
}

/**
 * Add a line of exec code.
 */
void Loop::addExecCode(const Statement& stmt)
{
    // cerr << this << "->addExecCode " << str << endl;
    fExecCode.push_back(stmt);
}

/**
 * Add a line of post exec code (end of the loop).
 */
void Loop::addPostCode(const Statement& stmt)
{
    // cerr << this << "->addPostCode " << str << endl;
    fPostCode.push_front(stmt);
}

/**
 * Absorb a loop by copying its recursive dependencies, its loop dependencies
 * and its lines of exec and post exec code.
 * @param l the Loop to be absorbed
 */
void Loop::absorb(Loop* l)
{
    // the loops must have the same number of iterations
    // cerr << "Loop absorbtion : " << this << " absorb " << l << endl;
    faustassert(fSize == l->fSize);
    fRecSymbolSet = setUnion(fRecSymbolSet, l->fRecSymbolSet);

    // update loop dependencies by adding those from the absorbed loop
    fBackwardLoopDependencies.insert(l->fBackwardLoopDependencies.begin(),
                                     l->fBackwardLoopDependencies.end());

    // add the line of code of the absorbed loop
    fPreCode.insert(fPreCode.end(), l->fPreCode.begin(), l->fPreCode.end());
    fExecCode.insert(fExecCode.end(), l->fExecCode.begin(), l->fExecCode.end());
    fPostCode.insert(fPostCode.begin(), l->fPostCode.begin(), l->fPostCode.end());
}

/**
 * Print a loop (unless it is empty)
 * @param n number of tabs of indentation
 * @param fout output stream
 */
void Loop::println(int n, ostream& fout)
{
    for (Loop* l : fExtraLoops) {
        l->println(n, fout);
    }

    if (fExtraLoops.size() > 0) {
        tab(n, fout);
        fout << "// Extra loops: ";
        for (Loop* l : fExtraLoops) {
            fout << l << " ";
        }
    }

    tab(n, fout);
    fout << "// Backward loops: ";
    bool emptyflag = true;
    for (Loop* l : fBackwardLoopDependencies) {
        emptyflag = false;
        fout << l << " ";
    }  ///< Loops that must be computed before this one
    if (emptyflag) {
        fout << "WARNING empty";
    }

    if (fForwardLoopDependencies.size() > 0) {
        tab(n, fout);
        fout << "// Forward loops: ";
        for (Loop* l : fForwardLoopDependencies) {
            fout << l << " ";
        }
    }

    tab(n, fout);
    fout << "// " << ((fIsRecursive) ? "Recursive" : "Vectorizable") << " loop: " << this;

    if (fPreCode.size() + fExecCode.size() + fPostCode.size() > 0) {
        if (fPreCode.size() > 0) {
            tab(n, fout);
            fout << "// pre processing";
            printlines(n, fPreCode, fout);
        }

        tab(n, fout);
        fout << "// exec code";
        tab(n, fout);
        fout << "for (int i=0; i<" << fSize << "; i++) {";
        printlines(n + 1, fExecCode, fout);
        tab(n, fout);
        fout << "}";

        if (fPostCode.size() > 0) {
            tab(n, fout);
            fout << "// post processing";
            printlines(n, fPostCode, fout);
        }
        tab(n, fout);
    } else {
        fout << "// empty loop " << this;
    }
}

/**
 * Print a parallel loop (unless it is empty). Should be called only for loop.
 * without pre and post processing
 * @param n number of tabs of indentation
 * @param fout output stream
 */
void Loop::printParLoopln(int n, ostream& fout)
{
    for (list<Loop*>::const_iterator s = fExtraLoops.begin(); s != fExtraLoops.end(); s++) {
        tab(n, fout);
        fout << "#pragma omp single";
        tab(n, fout);
        fout << "{";
        (*s)->println(n + 1, fout);
        tab(n, fout);
        fout << "}";
    }

    if (fPreCode.size() + fExecCode.size() + fPostCode.size() > 0) {
        tab(n, fout);
        fout << "// LOOP " << this;
        if (fPreCode.size() > 0) {
            tab(n, fout);
            fout << "#pragma omp single";
            tab(n, fout);
            fout << "{";
            tab(n + 1, fout);
            fout << "// pre processing";
            printlines(n + 1, fPreCode, fout);
            tab(n, fout);
            fout << "}";
        }

        tab(n, fout);
        fout << "// exec code";
        tab(n, fout);
        fout << "#pragma omp for";
        tab(n, fout);
        fout << "for (int i=0; i<" << fSize << "; i++) {";
        printlines(n + 1, fExecCode, fout);
        tab(n, fout);
        fout << "}";

        if (fPostCode.size() > 0) {
            tab(n, fout);
            fout << "#pragma omp single";
            tab(n, fout);
            fout << "{";
            tab(n + 1, fout);
            fout << "// post processing";
            printlines(n + 1, fPostCode, fout);
            tab(n, fout);
            fout << "}";
        }
        tab(n, fout);
    }
}

static void collectIdentifiers(const string& code, set<string>& identifiers)
{
    auto isPart = [](unsigned char c) { return isalnum(c) || c == '_'; };
    for (size_t i = 0; i < code.size();) {
        size_t j = i;
        while (j < code.size() && isPart(code[j])) {
            j++;
        }
        if (j > i && !isdigit((unsigned char)code[i])) {
            identifiers.insert(code.substr(i, j - i));
        }
        i = max(j, i + 1);
    }
}

/// The parts of the body of a loop
struct LoopBody {
    list<Statement> pre, exec, post;
    size_t          size() const { return pre.size() + exec.size() + post.size(); }
};

static void printLoop(int n, ostream& fout, const string& size, LoopBody& body, const list<Statement>* head)
{
    if (body.size() + (head ? head->size() : 0) > 0) {
        tab(n, fout);
        fout << "for (int i=0; i<" << size << "; i++) {";
        if (body.pre.size() > 0) {
            tab(n + 1, fout);
            fout << "// pre processing";
            printlines(n + 1, body.pre, fout);
        }
        if (head) {
            printlines(n + 1, const_cast<list<Statement>&>(*head), fout);
        }
        printlines(n + 1, body.exec, fout);
        if (body.post.size() > 0) {
            tab(n + 1, fout);
            fout << "// post processing";
            printlines(n + 1, body.post, fout);
        }
        tab(n, fout);
        fout << "}";
    }
}

/**
 * A loop with a selection of circuits whose selector does not change in the loop, a control, is
 * printed as one loop for each circuit, in the cases of a switch : the test is done once, and each
 * loop holds in registers the states of one circuit. The statements outside the selection are
 * printed in each loop : this is done when they are few, 'budget' statements more in all. The
 * other selections of the same selector follow it. 'around' prints what encloses each loop.
 */
static void printUnswitched(int n, ostream& fout, const string& size, LoopBody& body, int budget,
                            const Loop::Around& around)
{
    // the selectors : their cases, and the number of statements in them
    struct Selection {
        string           selector;
        map<int, string> cases;  // by number
        int              inside = 0;
    };
    map<string, Selection> selections;
    for (const list<Statement>* part : {&body.pre, &body.exec, &body.post}) {
        for (const Statement& s : *part) {
            const vector<string> path = blocksOf(s.condition());
            const string         mark = path.empty() ? "" : heldMark(path[0]);
            if (!mark.empty()) {
                Selection& sel = selections[mark];
                int        count;
                isSwitch(path[0], count, sel.selector);
                sel.cases[stoi(path[1].substr(5))] = path[1];
                sel.inside++;
            }
        }
    }
    string best;
    int    more = 0;
    for (const auto& [mark, sel] : selections) {
        const int extra = (int(sel.cases.size()) - 1) * (int(body.size()) - sel.inside);
        if (sel.cases.size() >= 2 && extra <= budget && (best.empty() || sel.inside > selections[best].inside)) {
            best = mark;
            more = extra;
        }
    }
    if (best.empty()) {
        set<string> identifiers;
        for (const list<Statement>* part : {&body.pre, &body.exec, &body.post}) {
            for (const Statement& s : *part) {
                collectIdentifiers(s.condition(), identifiers);
                collectIdentifiers(s.code(), identifiers);
            }
        }
        around(
            n, [&](int m) { printLoop(m, fout, size, body, nullptr); },
            [&](const string& id) { return identifiers.count(id) > 0; });
        return;
    }
    const Selection& sel = selections[best];
    // the body when the circuit 'c' is chosen
    auto specialized = [&](const list<Statement>& part, const string& c) {
        list<Statement> kept;
        for (const Statement& s : part) {
            const vector<string> path = blocksOf(s.condition());
            if (path.empty() || heldMark(path[0]) != best) {
                kept.push_back(s);
            } else if (path[1] == c) {
                string rest;
                for (size_t k = 2; k < path.size(); k++) {
                    rest += (k > 2 ? string(1, kBlockSeparator) : "") + path[k];
                }
                kept.push_back(Statement(rest, s.code()));
            }
        }
        return kept;
    };
    const bool two  = sel.cases.size() == 2;
    size_t     done = 0;
    if (!two) {
        tab(n, fout);
        fout << "switch (" << sel.selector << ") {";
        n++;
    }
    for (const auto& [number, c] : sel.cases) {
        const bool last = ++done == sel.cases.size();
        LoopBody     one{specialized(body.pre, c), specialized(body.exec, c), specialized(body.post, c)};
        tab(n, fout);
        if (two) {
            fout << (last ? "else {" : "if (" + sel.selector + " == " + to_string(number) + ") {");
        } else {
            fout << (last ? "default: {" : "case " + to_string(number) + ": {");
        }
        printUnswitched(n + 1, fout, size, one, (budget - more) / int(sel.cases.size()), around);
        tab(n, fout);
        fout << (two ? "}" : "} break;");
    }
    if (!two) {
        n--;
        tab(n, fout);
        fout << "}";
    }
}

/**
 * Print a single loop (unless it is empty).
 * @param n number of tabs of indentation
 * @param fout output stream
 */
void Loop::printoneln(int n, ostream& fout, const list<Statement>* head)
{
    if (head) {
        LoopBody body{fPreCode, fExecCode, fPostCode};
        printLoop(n, fout, fSize, body, head);
    } else {
        printoneln(n, fout, [](int m, const function<void(int)>& loop, const function<bool(const string&)>&) { loop(m); });
    }
}

void Loop::printoneln(int n, ostream& fout, const Around& around)
{
    LoopBody body{fPreCode, fExecCode, fPostCode};
    printUnswitched(n, fout, fSize, body, max(64, int(body.size()) / 4), around);
}

bool Loop::hasHeldSelection() const
{
    return any_of(fExecCode.begin(), fExecCode.end(),
                  [](const Statement& s) { return !heldMark(s.condition()).empty(); });
}

//-------------------------------------------------------
void Loop::concat(Loop* l)
{
    faustassert(l->fUseCount == 1);
    faustassert(fBackwardLoopDependencies.size() == 1);
    faustassert((*fBackwardLoopDependencies.begin()) == l);

    fExtraLoops.push_front(l);
    fBackwardLoopDependencies = l->fBackwardLoopDependencies;
}
