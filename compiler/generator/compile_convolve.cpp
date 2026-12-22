/************************************************************************
 ************************************************************************
    FAUST compiler
    Copyright (C) 2026 GRAME, Centre National de Creation Musicale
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

/**
 * The code of convolve("label", N, M) in the scalar code of -lang ocpp (LA-CONVOLUTION-PARTITIONNEE).
 *
 * The element of user interface is a field of the class, Convolve fConvolveK : the architecture
 * writes the number of the current response, the number of prepared responses and their data. At
 * the start of each block, compute reads them once : the data, the count (0 without data) and the
 * number bounded by integers (-1 without data, a silence).
 *
 * A channel is an object of the struct FaustConvolveM<M>, written once per length M : the head (the
 * first coefficients in direct form at every instant), the segments (FaustConvSegment, convolve_code.hh)
 * and the tables of their schedule. Its tick, called once per sample, returns the output of the
 * instant ; at the end of each grain it runs the work of the segments and sums their outputs of the
 * next grain.
 *
 * The data of a response are, per channel, CBYTES bytes : the HH coefficients of the head in reverse
 * order, then the spectra of the parts of each segment. The method prepare writes them from the
 * coefficients, N channels of M doubles, and reads nothing of the instance.
 */

#include <cstdio>
#include <sstream>

#include "compile_scal.hh"
#include "convolve_code.hh"
#include "computeForm.hh"
#include "convolve_schedule.hh"
#include "exception.hh"
#include "floats.hh"
#include "global.hh"
#include "sigclock.hh"

using namespace std;

// The name of the struct of the channels of a convolution of m coefficients
static string convolveKindName(int m)
{
    return subst("FaustConvolveM$0", T(m));
}

// a table of integers as the body of a static function
static string intTable(const string& name, const vector<int>& tab)
{
    stringstream code;
    code << "static const int* " << name << "() {\n\tstatic const int t[" << tab.size() << "] = {";
    for (size_t i = 0; i < tab.size(); i++) {
        code << (i == 0 ? "" : ", ") << ((i % 24 == 0) ? "\n\t\t" : "") << tab[i];
    }
    code << "};\n\treturn t;\n}";
    return code.str();
}

/**
 * The struct of a channel of a convolution of m coefficients, once per m : its segments, its head and
 * the tables of the schedule.
 */
string ScalarCompiler::generateConvolveKind(int m)
{
    const string name = convolveKindName(m);
    if (fConvolveKinds.count(m)) {
        return name;
    }
    fConvolveKinds.insert(m);
    if (gGlobal->gFloatSize != 1 && gGlobal->gFloatSize != 2) {
        throw faustexception("ERROR : convolve(label, N, M) is compiled in single or double precision only\n");
    }
    if (fConvolveKinds.size() == 1) {
        fClass->addIncludeFile("<cmath>");
        fClass->addIncludeFile("<vector>");
        declareFFTKernel();
        fClass->addDeclCode(kFaustConvolveCode);
    }
    const bool             oneBlock = global::isOpt("FAUST_CONV_ONE_BLOCK");
    const ConvolveSchedule sch      = convolveSchedule(m, oneBlock);
    const int              ns       = int(sch.segs.size());

    stringstream code;
    code << "// one channel of a convolution of " << m << " coefficients : a head of " << sch.head
         << " coefficients and " << ns << " segment(s)";
    for (const ConvolveSegment& sg : sch.segs) {
        code << " (L " << sg.L << ", P " << sg.P << ", at " << sg.o << ")";
    }
    if (const char* forced = convolveForcedPartition()) {
        code << "\n// the partition is forced by FAUST_CONV_PARTITION=\"" << forced << "\", for the measure only";
    }
    code << "\nstruct " << name << " {\n";
    code << "\ttypedef " << ifloat() << " T;\n";
    code << "\tstatic const int HH = " << sch.head << ", GR = " << sch.grain << ", LMAX = " << sch.lmax
         << ", NR = " << sch.nr << ";\n";
    int wmax = 1;
    for (int k = 0; k < ns; k++) {
        const ConvolveSegment& sg = sch.segs[k];
        wmax                      = std::max(wmax, sg.L + 1 + 64);
        code << "\ttypedef FaustConvSegment<T, " << sg.L << ", " << sg.P << ", " << sg.o << ", " << sg.nf << ", "
             << sg.na << ", GR, " << sg.spang << ", LMAX, NR> S" << k << ";\n";
    }
    // the places of the head and of the spectra of each segment in the data of a channel
    code << "\tstatic const long OFF0 = long((sizeof(T) * HH + 63) / 64 * 64);\n";
    for (int k = 0; k < ns; k++) {
        code << "\tstatic const long OFF" << k + 1 << " = OFF" << k << " + S" << k << "::BYTES;\n";
    }
    code << "\tstatic const long CBYTES = (OFF" << ns << " + 63) / 64 * 64;\n";
    // the same places, computed here for the description of the element : the segment's BYTES of
    // convolve_code.hh, in exact integer arithmetic
    {
        const size_t tsize = (gGlobal->gFloatSize == 1) ? 4 : 8;
        auto         up64  = [](size_t v) { return (v + 63) / 64 * 64; };
        size_t       off   = up64(tsize * size_t(sch.head));
        for (const ConvolveSegment& sg : sch.segs) {
            off += up64(tsize * 2 * size_t(sg.P) * size_t(sg.L + 1 + 64));
        }
        fConvolveChannelBytes[m] = up64(off);
    }
    for (int k = 0; k < ns; k++) {
        const ConvolveSegment& sg = sch.segs[k];
        vector<int>            tab;
        const int              nst = int(sg.stageKind.size());
        tab.push_back(nst);
        tab.insert(tab.end(), sg.stageKind.begin(), sg.stageKind.end());
        tab.insert(tab.end(), sg.stageQ.begin(), sg.stageQ.end());
        tab.insert(tab.end(), sg.stagePart.begin(), sg.stagePart.end());
        tab.push_back(sg.nfwd);
        tab.insert(tab.end(), sg.start.begin(), sg.start.end());
        for (const vector<int>* v : {&sg.entStage, &sg.entB0, &sg.entB1, &sg.entK0, &sg.entK1}) {
            tab.insert(tab.end(), v->begin(), v->end());
        }
        code << intTable(subst("table$0", T(k)), tab) << "\n";
    }
    for (int k = 0; k < ns; k++) {
        code << "\tS" << k << " s" << k << ";\n";
    }
    code << R"(	alignas(64) T cm[HH];
	alignas(64) T hist[2 * HH];
	T xg[GR];
	T ys[GR];
	int nums[NR];
	int hp;
	long now;
)";
    code << "\tvoid init() {";
    for (int k = 0; k < ns; k++) {
        code << " s" << k << ".init(table" << k << "());";
    }
    code << " }\n";
    code << "\tvoid clear() {";
    for (int k = 0; k < ns; k++) {
        code << " s" << k << ".clear();";
    }
    code << R"(
		for (int j = 0; j < HH; j++) { cm[j] = 0; }
		for (int j = 0; j < 2 * HH; j++) { hist[j] = 0; }
		for (int j = 0; j < GR; j++) { xg[j] = 0; ys[j] = 0; }
		for (int j = 0; j < NR; j++) { nums[j] = -1; }
		hp = 0;
		now = 0;
	}
	// the head coefficients of the response rn, reversed ; none when rn is not a response given now
	static const T* headOf(const char* base, long dbytes, int nb, int rn) { return (rn < 0 || rn >= nb) ? nullptr : (const T*)(base + long(rn) * dbytes); }
	// cm[j] is the coefficient HH - 1 - j of the number of the sample of age HH - 1 - j : rebuilt at
	// the start of a period, then changed, at each instant, where a period starts
	void rebuild(long t, const char* base, long dbytes, int nb) {
		for (int j = 0; j < HH; j++) {
			const long s = t - (HH - 1 - j);
			const T* h = s < 0 ? nullptr : headOf(base, dbytes, nb, nums[(s / LMAX) % NR]);
			cm[j] = h ? h[j] : T(0);
		}
	}
	void advance(long t, long ps, const char* base, long dbytes, int nb) {
		for (long u = ps; u > t - HH && u >= 0; u -= LMAX) {
			const int j = int(HH - 1 - (t - u));
			const T* h = headOf(base, dbytes, nb, nums[(u / LMAX) % NR]);
			cm[j] = h ? h[j] : T(0);
		}
	}
	// the output of the instant : x the input, cur the number of the block, base the data of the
	// channel (nullptr when nb = 0), dbytes the bytes of a response, nb the number of responses
	FAUST_CONV_INLINE T tick(T x, int cur, const char* base, long dbytes, int nb) {
		const long t = now;
		const long ps = t - t % LMAX;
		if (t == ps) {
			// a period starts : the number of its samples is frozen
			nums[(t / LMAX) % NR] = cur;
			rebuild(t, base, dbytes, nb);
		} else if (t - ps < HH) {
			advance(t, ps, base, dbytes, nb);
		}
		hp = hp + 1 == HH ? 0 : hp + 1;
		hist[hp] = hist[hp + HH] = x;
		const T* __restrict v = hist + hp + 1;
		T s[8] = {0, 0, 0, 0, 0, 0, 0, 0};
		for (int j = 0; j < HH; j += 8) { for (int i = 0; i < 8; i++) { s[i] += cm[j + i] * v[j + i]; } }
		const int k = int(t % GR);
		const T y = (((s[0] + s[1]) + (s[2] + s[3])) + ((s[4] + s[5]) + (s[6] + s[7]))) + ys[k];
		xg[k] = x;
		if (k == GR - 1) {
			// the end of a grain : the inputs of the grain, the work of the frames, the outputs of the
			// next grain
			const long t0 = t - (GR - 1);
)";
    for (int k = 0; k < ns; k++) {
        code << "\t\t\ts" << k << ".input(t0, xg);\n";
    }
    for (int k = 0; k < ns; k++) {
        code << "\t\t\ts" << k << ".work(t, nb > 0 ? base + OFF" << k << " : nullptr, dbytes, nb, nums);\n";
    }
    code << "\t\t\tfor (int j = 0; j < GR; j++) { ys[j] = 0; }\n";
    for (int k = 0; k < ns; k++) {
        code << "\t\t\ts" << k << ".output(t + 1, ys);\n";
    }
    code << R"(		}
		now = t + 1;
		return y;
	}
	// the data of a channel from its htotal coefficients h : CBYTES bytes at block, 64-aligned
	static void prepare(const double* h, long htotal, char* block) {
		T* hc = (T*)block;
		for (int j = 0; j < HH; j++) { hc[j] = HH - 1 - j < htotal ? T(h[HH - 1 - j]) : T(0); }
)";
    if (ns > 0) {
        code << "\t\tstd::vector<T> scratch(" << 2 * wmax << ");\n";
    }
    for (int k = 0; k < ns; k++) {
        code << "\t\tS" << k << "::prepare(table" << k << "(), h, htotal, block + OFF" << k << ", scratch.data());\n";
    }
    code << "\t}\n};";
    fClass->addDeclCode(code.str());
    return name;
}

/**
 * The element of user interface of a convolution, once per path : its field, its reading at the
 * start of each block, its widget, and its case in the method prepare.
 */
string ScalarCompiler::generateConvolveZone(Tree sig, Tree path, int n, int m)
{
    auto z = fConvolveZones.find(path);
    if (z != fConvolveZones.end()) {
        if (z->second.n != n || z->second.m != m) {
            stringstream error;
            error << "ERROR : two convolve elements have the same label and path, " << tree2str(hd(path))
                  << ", with different numbers of channels or lengths (" << z->second.n << ", " << z->second.m
                  << " and " << n << ", " << m << ")\n";
            throw faustexception(error.str());
        }
        return z->second.name;
    }
    const string kind = generateConvolveKind(m);
    const string name = getFreshID("fConvolve");
    fConvolveZones[path] = ConvolveZone{name, n, m};

    // the trees are created in separate statements, left to right
    Tree uipath   = reverse(tl(path));
    Tree uiname   = tree(name);
    Tree uiwidget = uiWidget(hd(path), uiname, sig);
    fUITree.addUIWidget(uipath, uiwidget);
    fClass->addDeclCode(subst("Convolve \t$0 = {0, 0, nullptr};", name));
    // read once per block : the count of responses (0 without data), the data, the number
    fClass->addZone2(subst("const int \t$0Count = ($0.fData != nullptr && $0.fCount > 0) ? $0.fCount : 0;", name));
    fClass->addZone2(subst("const char* \t$0Data = $0Count > 0 ? (const char*)$0.fData : nullptr;", name));
    fClass->addZone2(subst("const int \t$0Current = $0Count == 0 ? -1 : ($0.fCurrent < 0 ? 0 : ($0.fCurrent >= $0Count ? "
                           "$0Count - 1 : $0.fCurrent));",
                           name));
    fConvolvePrepare.push_back(
        subst("if (zone == &$0) {\n\tfor (int c = 0; c < $1; c++) { $2::prepare(coefficients + long(c) * $3, $3, "
              "(char*)data + long(c) * $2::CBYTES); }\n\treturn true;\n}",
              name, T(n), kind, T(m)));
    return name;
}

/**
 * Channel c of a convolution : an object of the struct of its length, ticked at every sample.
 */
string ScalarCompiler::generateConvolve(Tree sig)
{
    Tree       path, x;
    int        c, n, m;
    const bool conv = isSigConvolve(sig, path, c, n, m, x);
    faustassert(conv);
    const string zone = generateConvolveZone(sig, path, n, m);
    const string kind = convolveKindName(m);
    const string obj  = getFreshID("fConvolveChan");
    fClass->addDeclCode(subst("$0 \t$1;", kind, obj));
    fClass->addInitCode(subst("$0.init();", obj));
    fClass->addClearCode(subst("$0.clear();", obj));
    const string value = CS(x);
    const string vname = getFreshID("fConvolveY");
    const string base =
        c == 0 ? subst("$0Data", zone) : subst("($0Data ? $0Data + $1L * $2::CBYTES : nullptr)", zone, T(c), kind);
    fClass->addExecCode(Statement(getConditionCode(sig),
                                  subst("$0 \t$1 = $2.tick($0($3), $4Current, $5, $6L * $7::CBYTES, $4Count);",
                                        std::vector<string>{ifloat(), vname, obj, value, zone, base, T(n), kind})));
    return generateCacheCode(sig, vname);
}

/**
 * The method prepare of the class, when it has convolutions : the data of a response for the element
 * at zone, from its coefficients (N channels of M doubles, the channel c at c M). False for a zone that
 * is not one of the class.
 */
void ScalarCompiler::generateConvolvePrepare()
{
    if (fConvolvePrepare.empty()) {
        return;
    }
    stringstream code;
    code << "virtual bool prepare(Convolve* zone, const double* coefficients, void* data) {";
    for (const string& s : fConvolvePrepare) {
        // a case is written on several lines : its inner lines are indented
        code << "\n\t";
        for (char ch : s) {
            code << ch;
            if (ch == '\n') {
                code << '\t';
            }
        }
    }
    code << "\n\treturn false;\n}";
    // printed at the indentation of a method : its inner lines one level deeper
    string text = code.str(), out;
    for (char ch : text) {
        out += ch;
        if (ch == '\n') {
            out += '\t';
        }
    }
    fClass->addPublicCode(out);
}

/**
 * The bytes of one prepared response of a convolve of n channels of m coefficients, once the struct of
 * the length m is emitted.
 */
size_t ScalarCompiler::convolveDataBytes(int n, int m)
{
    auto it = fConvolveChannelBytes.find(m);
    faustassert(it != fConvolveChannelBytes.end());
    return size_t(n) * it->second;
}

/**
 * -fftfir : whether the FIR sig is computed by the construction, and then its response h and the
 * delay d of its first non-zero coefficient : the computation form chose it (isFFTFir), and it is at
 * the rate of the samples, under no condition, in the class of the program ; otherwise it keeps the
 * direct form.
 */
bool ScalarCompiler::fftFirChosen(Tree sig, std::vector<double>& h, int& d)
{
    if (!isFFTFir(sig) || fClass != fClass->getTopParentKlass()) {
        return false;
    }
    if (fZones) {
        Tree clock   = fZones->signalClock(sig);
        Tree samples = clkSamples();
        if (clock != samples) return false;
    } else if (!getConditionCode(sig).empty()) {
        return false;
    }
    return fftFirResponse(sig, h, d);
}

/**
 * -fftfir : y(t) = sum h[k] x(t - d - k), computed by a channel of the construction of convolve, its
 * one response h a table of the class, prepared once, by the first classInit (the constant response,
 * LA-CONVOLUTION-PARTITIONNEE). The input of the channel is x@d, read in the delay line of x.
 */
string ScalarCompiler::generateFFTFir(Tree sig, Tree x, const std::vector<double>& h, int d)
{
    const int    m    = int(h.size());
    const string kind = generateConvolveKind(m);
    const string base = getFreshID("fFFTFir");
    fFFTFirCount++;

    stringstream code;
    code << "// the response of a FIR of " << m << " coefficients after " << d << " zero(s)\n";
    code << "static const double* " << base << "Coefs() {\n\tstatic const double t[" << m << "] = {";
    char buf[40];
    for (int i = 0; i < m; i++) {
        std::snprintf(buf, sizeof(buf), "%.17g", h[i]);
        code << (i == 0 ? "" : ", ") << ((i % 8 == 0) ? "\n\t\t" : "") << buf;
    }
    code << "};\n\treturn t;\n}";
    fClass->addDeclCode(code.str());
    fClass->addDeclCode(
        subst("// the prepared response, written once, by the first classInit\nstatic const char* $0Data() {\n\talignas(64) "
              "static char block[$1::CBYTES];\n\tstatic const bool ready = ($1::prepare($0Coefs(), $2, block), true);\n\t(void)"
              "ready;\n\treturn block;\n}",
              base, kind, T(m)));
    fClass->addStaticInitCode(subst("$0Data();", base));

    const string chan = base + "Chan";
    fClass->addDeclCode(subst("$0 \t$1;", kind, chan));
    fClass->addInitCode(subst("$0.init();", chan));
    fClass->addClearCode(subst("$0.clear();", chan));
    fClass->addZone2(subst("const char* \t$0Block = $0Data();", base));
    const string xd    = generateDelayAccessRaw(sig, x, d);
    const string vname = getFreshID("fFFTFirY");
    fClass->addExecCode(Statement(getConditionCode(sig),
                                  subst("$0 \t$1 = $2.tick($0($3), 0, $4Block, $5::CBYTES, 1);",
                                        std::vector<string>{ifloat(), vname, chan, xd, base, kind})));
    fStoredFirs.insert(sig);  // stored : an IIR reading it does not fuse it (fusableFirInput)
    return generateCacheCode(sig, vname);
}
