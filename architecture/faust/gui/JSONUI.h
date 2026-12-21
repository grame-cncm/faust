/************************** BEGIN JSONUI.h *****************************
 FAUST Architecture File
 Copyright (C) 2003-2022 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This program is free software; you can redistribute it and/or modify
 it under the terms of the GNU Lesser General Public License as published by
 the Free Software Foundation; either version 2.1 of the License, or
 (at your option) any later version.
 
 This program is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 GNU Lesser General Public License for more details.
 
 You should have received a copy of the GNU Lesser General Public License
 along with this program; if not, write to the Free Software
 Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.
 
 EXCEPTION : As a special exception, you may create a larger work
 that contains this FAUST architecture section and distribute
 that work under terms of your choice, so long as this FAUST
 architecture section is not modified.
 ************************************************************************/

#ifndef FAUST_JSONUI_H
#define FAUST_JSONUI_H

#include <vector>
#include <map>
#include <string>
#include <cstdio>
#include <iomanip>
#include <sstream>
#include <algorithm>
#include <limits>
#include <iterator>
#include <cstring>
#include <locale>

#include "faust/gui/UI.h"
#include "faust/gui/PathBuilder.h"
#include "faust/gui/meta.h"

/*******************************************************************************
 * JSONUI : Faust User Interface
 * This class produces a complete JSON description of the DSP instance.
 *
 * Since 'shortname' can only be computed when all paths have been created,
 * the fAllUI vector is progressively filled with partially built UI items,
 * which are finally created in the JSON(...) method.
 ******************************************************************************/

// Instruction complexity statistics
struct InstComplexity {
    
    int fLoad = 0;
    int fStore = 0;
    int fBinop = 0;
    int fMathop = 0;
    int fNumbers = 0;
    int fDeclare = 0;
    int fCast = 0;
    int fSelect = 0;
    int fLoop = 0;
    
    std::map<std::string, int> fFunctionSymbolTable;
    std::map<std::string, int> fBinopSymbolTable;
   
    InstComplexity operator+(const InstComplexity& icomp)
    {
        fLoad += icomp.fLoad;
        fStore += icomp.fStore;
        fBinop += icomp.fBinop;
        fMathop += icomp.fMathop;
        fNumbers += icomp.fNumbers;
        fDeclare += icomp.fDeclare;
        fCast += icomp.fCast;
        fSelect += icomp.fSelect;
        fLoop += icomp.fLoop;
        return *this;
    }
};

// DSP or field name, type, size, size-in-bytes, reads, writes
struct MemoryLayoutItem {
    std::string name;
    std::string type;
    int size;
    int size_bytes;
    int read;
    int write;
    
    static std::map<std::string, std::string> gStringType;
};

typedef std::vector<MemoryLayoutItem> MemoryLayoutType;
typedef std::map<std::string, int> PathTableType;

/*
    Build a JSON description of the DSP.
 */
template <typename REAL>
class FAUST_API JSONUIReal : public PathBuilder, public Meta, public UIReal<REAL> {

    protected:
    
        std::stringstream fUI;
        std::vector<std::string> fAllUI;
        std::stringstream fMeta;
        std::vector<std::pair <std::string, std::string> > fMetaAux;
        std::string fVersion;           // Compiler version
        std::string fCompileOptions;    // Compilation options
        std::vector<std::string> fLibraryList;
        std::vector<std::string> fIncludePathnames;
        std::string fName;
        std::string fFileName;
        std::string fExpandedCode;
        std::string fSHAKey;
        std::string fJSON;
        int fDSPSize;                   // In bytes
        PathTableType fPathTable;
        MemoryLayoutType fMemoryLayout;
        InstComplexity fIComp;
        bool fExtended;
    
        char fCloseUIPar;
        char fCloseMetaPar;
        int fTab;
    
        int fInputs, fOutputs, fSRIndex;
         
        void tab(int n, std::ostream& fout) noexcept
        {
            fout << '\n';
            while (n-- > 0) {
                fout << '\t';
            }
        }
    
        // Escape a string so that it can be emitted between double quotes in a JSON document
        static std::string escapeJSON(const std::string& src)
        {
            std::string dst;
            dst.reserve(src.size());
            for (size_t i = 0; i < src.size(); i++) {
                unsigned char c = (unsigned char)src[i];
                switch (c) {
                    case '"':  dst += "\\\""; break;
                    case '\\': dst += "\\\\"; break;
                    case '\n': dst += "\\n"; break;
                    case '\r': dst += "\\r"; break;
                    case '\t': dst += "\\t"; break;
                    case '\b': dst += "\\b"; break;
                    case '\f': dst += "\\f"; break;
                    default:
                        if (c < 0x20) {
                            char buf[8];
                            snprintf(buf, sizeof(buf), "\\u%04x", c);
                            dst += buf;
                        } else {
                            dst += (char)c;
                        }
                        break;
                }
            }
            return dst;
        }
    
        std::string flatten(const std::string& src) const
        {
            std::string dst;
            for (size_t i = 0; i < src.size(); i++) {
                switch (src[i]) {
                    case '\n':
                    case '\t':
                        break;
                    default:
                        dst += src[i];
                        break;
                }
            }
            return dst;
        }
    
        void addMeta(int tab_val, bool quote = true)
        {
            if (fMetaAux.size() > 0) {
                tab(tab_val, fUI); fUI << "\"meta\": [";
                std::string sep = "";
                for (size_t i = 0; i < fMetaAux.size(); i++) {
                    fUI << sep;
                    tab(tab_val + 1, fUI); fUI << "{ \"" << escapeJSON(fMetaAux[i].first) << "\": \"" << escapeJSON(fMetaAux[i].second) << "\" }";
                    sep = ",";
                }
                tab(tab_val, fUI); fUI << ((quote) ? "],": "]");
                fMetaAux.clear();
            }
        }
    
        int getAddressIndex(const std::string& path)
        {
            return (fPathTable.find(path) != fPathTable.end()) ? fPathTable[path] : -1;
        }

        // Whether the text s reads back as the value v
        template <typename T>
        static bool readsBackAs(const std::string& s, T v)
        {
            std::istringstream is(s);
            is.imbue(std::locale::classic());
            T r;
            return bool(is >> r) && (r == v);
        }
        static bool readsBack(const std::string& s, float v) { return readsBackAs(s, v); }
        static bool readsBack(const std::string& s, double v) { return readsBackAs(s, v); }
        static bool readsBack(const std::string& s, long double v) { return readsBackAs(s, v); }
        // A type the standard streams do not read : max_digits10 digits
        template <typename T>
        static bool readsBack(const std::string&, T) { return false; }

        // JSON has no literal for the infinities nor for NaN, and a reader stops on "inf" or
        // "nan". An infinite value (in single precision, a bound beyond the range of float) is
        // written as the largest finite value of its sign, which reads back as a number of the
        // same type ; a NaN, which the compiler refuses as a constant, as 0.
        // (std::numeric_limits<T>::max)() and (std::min) are parenthesized : <windows.h>, when
        // included before this file without NOMINMAX, defines max and min as macros.
        template <typename T>
        static T finiteAs(T v)
        {
            if (v != v) {
                return T(0);
            } else if (v > (std::numeric_limits<T>::max)()) {
                return (std::numeric_limits<T>::max)();
            } else if (v < -(std::numeric_limits<T>::max)()) {
                return -(std::numeric_limits<T>::max)();
            } else {
                return v;
            }
        }
        static float finite(float v) { return finiteAs(v); }
        static double finite(double v) { return finiteAs(v); }
        static long double finite(long double v) { return finiteAs(v); }
        // Another type has no infinity known to the standard library : written as it is
        template <typename T>
        static T finite(T v) { return v; }

        // Writes a widget value. Extended : the default 6 significant digits when they read back
        // as the same REAL, more otherwise, up to max_digits10. A host then finds the exact value
        // the DSP holds, every digit of a computed default included (2 * cos(PI / 4)), without
        // the digits that max_digits10 adds to a value like 0.01 in single precision
        // (0.00999999978), which a UI would display or step with.
        void writeReal(std::ostream& out, REAL v)
        {
            v = finite(v);
            if (!fExtended) {
                out << v;
                return;
            }
            std::string s;
            const int max_digits = std::numeric_limits<REAL>::max_digits10;
            for (int p = (std::min)(6, max_digits); p <= max_digits; p++) {
                std::ostringstream os;
                os.imbue(std::locale::classic());
                os << std::setprecision(p) << v;
                s = os.str();
                if (readsBack(s, v)) break;
            }
            out << s;
        }

     public:
     
        JSONUIReal(const std::string& name,
                  const std::string& filename,
                  int inputs,
                  int outputs,
                  int sr_index,
                  const std::string& sha_key,
                  const std::string& dsp_code,
                  const std::string& version,
                  const std::string& compile_options,
                  const std::vector<std::string>& library_list,
                  const std::vector<std::string>& include_pathnames,
                  int size,
                  const PathTableType& path_table,
                  MemoryLayoutType memory_layout,
                  InstComplexity inst_comp,
                  bool extended = false)
        {
            init(name, filename, inputs, outputs, sr_index, sha_key, dsp_code, version, compile_options, library_list, include_pathnames, size, path_table, memory_layout, inst_comp, extended);
        }

        JSONUIReal(const std::string& name, const std::string& filename, int inputs, int outputs)
        {
            init(name, filename, inputs, outputs, -1, "", "", "", "", std::vector<std::string>(), std::vector<std::string>(), -1, PathTableType(), MemoryLayoutType(), InstComplexity());
        }

        JSONUIReal(int inputs, int outputs)
        {
            init("", "", inputs, outputs, -1, "", "","", "", std::vector<std::string>(), std::vector<std::string>(), -1, PathTableType(), MemoryLayoutType(), InstComplexity());
        }
        
        JSONUIReal()
        {
            init("", "", -1, -1, -1, "", "", "", "", std::vector<std::string>(), std::vector<std::string>(), -1, PathTableType(), MemoryLayoutType(), InstComplexity());
        }
 
        virtual ~JSONUIReal() {}
        
        void setInputs(int inputs) { fInputs = inputs; }
        void setOutputs(int outputs) { fOutputs = outputs; }
    
        void setSRIndex(int sr_index) { fSRIndex = sr_index; }
    
        // Init may be called multiple times so fMeta and fUI are reinitialized
        void init(const std::string& name,
                  const std::string& filename,
                  int inputs,
                  int outputs,
                  int sr_index,
                  const std::string& sha_key,
                  const std::string& dsp_code,
                  const std::string& version,
                  const std::string& compile_options,
                  const std::vector<std::string>& library_list,
                  const std::vector<std::string>& include_pathnames,
                  int size,
                  const PathTableType& path_table,
                  MemoryLayoutType memory_layout,
                  InstComplexity inst_comp,
                  bool extended = false)
        {
            fTab = 1;
            fExtended = extended;
            
            // Init may be called multiple times: reset the whole generation state
            fAllUI.clear();
            fMetaAux.clear();
            fJSON.clear();
            fFullPaths.clear();
            fFull2Short.clear();
            fControlsLevel.clear();
            fUI.clear();
            fMeta.clear();

            fIComp = inst_comp;
            
            // Start Meta generation
            fMeta.str("");
            tab(fTab, fMeta); fMeta << "\"meta\": [";
            fCloseMetaPar = ' ';
            
            // Start UI generation
            fUI.str("");
            tab(fTab, fUI); fUI << "\"ui\": [";
            fCloseUIPar = ' ';
            fTab += 1;
            
            fName = name;
            fFileName = filename;
            fInputs = inputs;
            fOutputs = outputs;
            fSRIndex = sr_index;
            fExpandedCode = dsp_code;
            fSHAKey = sha_key;
            fDSPSize = size;
            fPathTable = path_table;
            fVersion = version;
            fCompileOptions = compile_options;
            fLibraryList = library_list;
            fIncludePathnames = include_pathnames;
            fMemoryLayout = memory_layout;
        }
   
        // -- widget's layouts
    
        virtual void openGenericBox(const char* label, const char* name)
        {
            pushLabel(label);
            fUI << fCloseUIPar;
            tab(fTab, fUI); fUI << "{";
            fTab += 1;
            tab(fTab, fUI); fUI << "\"type\": \"" << name << "\",";
            tab(fTab, fUI); fUI << "\"label\": \"" << escapeJSON(label) << "\",";
            addMeta(fTab);
            tab(fTab, fUI); fUI << "\"items\": [";
            fCloseUIPar = ' ';
            fTab += 1;
        }

        virtual void openTabBox(const char* label)
        {
            openGenericBox(label, "tgroup");
        }
    
        virtual void openHorizontalBox(const char* label)
        {
            openGenericBox(label, "hgroup");
        }
    
        virtual void openVerticalBox(const char* label)
        {
            openGenericBox(label, "vgroup");
        }
    
        virtual void closeBox()
        {
            if (popLabel()) {
                // Shortnames can be computed when all fullnames are known
                computeShortNames();
            }
            fTab -= 1;
            tab(fTab, fUI); fUI << "]";
            fTab -= 1;
            tab(fTab, fUI); fUI << "}";
            fCloseUIPar = ',';
        }
    
        // -- active widgets
  
        virtual void addGenericButton(const char* label, const char* type, const char* varname)
        {
            std::string path = buildPath(label);
            fFullPaths.push_back(path);
            
            fUI << fCloseUIPar;
            tab(fTab, fUI); fUI << "{";
            fTab += 1;
            tab(fTab, fUI); fUI << "\"type\": \"" << type << "\",";
            tab(fTab, fUI); fUI << "\"label\": \"" << escapeJSON(label) << "\",";
            if (varname) { tab(fTab, fUI); fUI << "\"varname\": \"" << escapeJSON(varname) << "\","; }
        
            // Generate 'shortname' entry
            tab(fTab, fUI); fUI << "\"shortname\": \"";
        
            // Add fUI section
            fAllUI.push_back(fUI.str());
            fUI.str("");
        
            if (fPathTable.size() > 0) {
                tab(fTab, fUI); fUI << "\"address\": \"" << escapeJSON(path) << "\",";
                tab(fTab, fUI); fUI << "\"index\": " << getAddressIndex(path) << ((fMetaAux.size() > 0) ? "," : "");
            } else {
                tab(fTab, fUI); fUI << "\"address\": \"" << escapeJSON(path) << "\"" << ((fMetaAux.size() > 0) ? "," : "");
            }
            addMeta(fTab, false);
            fTab -= 1;
            tab(fTab, fUI); fUI << "}";
            fCloseUIPar = ',';
        }

        virtual void addButton(const char* label, REAL* zone)
        {
            addGenericButton(label, "button", nullptr);
        }
    
        void addButtonVarname(const char* label, const char* varname, REAL* zone)
        {
            addGenericButton(label, "button", varname);
        }
    
        virtual void addCheckButton(const char* label, REAL* zone)
        {
            addGenericButton(label, "checkbox", nullptr);
        }
    
        void addCheckButtonVarname(const char* label, const char* varname, REAL* zone)
        {
            addGenericButton(label, "checkbox", varname);
        }

        virtual void addGenericRange(const char* label, const char* type, const char* varname, REAL init, REAL min, REAL max, REAL step)
        {
            std::string path = buildPath(label);
            fFullPaths.push_back(path);
            
            fUI << fCloseUIPar;
            tab(fTab, fUI); fUI << "{";
            fTab += 1;
            tab(fTab, fUI); fUI << "\"type\": \"" << type << "\",";
            tab(fTab, fUI); fUI << "\"label\": \"" << escapeJSON(label) << "\",";
            if (varname) { tab(fTab, fUI); fUI << "\"varname\": \"" << escapeJSON(varname) << "\","; }
         
            // Generate 'shortname' entry
            tab(fTab, fUI); fUI << "\"shortname\": \"";
        
            // Add fUI section
            fAllUI.push_back(fUI.str());
            fUI.str("");
        
            tab(fTab, fUI); fUI << "\"address\": \"" << escapeJSON(path) << "\",";
            if (fPathTable.size() > 0) {
                tab(fTab, fUI); fUI << "\"index\": " << getAddressIndex(path) << ",";
            }
            addMeta(fTab);
            tab(fTab, fUI); fUI << "\"init\": "; writeReal(fUI, init); fUI << ",";
            tab(fTab, fUI); fUI << "\"min\": "; writeReal(fUI, min); fUI << ",";
            tab(fTab, fUI); fUI << "\"max\": "; writeReal(fUI, max); fUI << ",";
            tab(fTab, fUI); fUI << "\"step\": "; writeReal(fUI, step);
            fTab -= 1;
            tab(fTab, fUI); fUI << "}";
            fCloseUIPar = ',';
        }
    
        virtual void addVerticalSlider(const char* label, REAL* zone, REAL init, REAL min, REAL max, REAL step)
        {
            addGenericRange(label, "vslider", nullptr, init, min, max, step);
        }
    
        void addVerticalSliderVarname(const char* label, const char* varname, REAL* zone, REAL init, REAL min, REAL max, REAL step)
        {
            addGenericRange(label, "vslider", varname, init, min, max, step);
        }
    
        virtual void addHorizontalSlider(const char* label, REAL* zone, REAL init, REAL min, REAL max, REAL step)
        {
            addGenericRange(label, "hslider", nullptr, init, min, max, step);
        }
    
        void addHorizontalSliderVarname(const char* label, const char* varname, REAL* zone, REAL init, REAL min, REAL max, REAL step)
        {
            addGenericRange(label, "hslider", varname, init, min, max, step);
        }
    
        virtual void addNumEntry(const char* label, REAL* zone, REAL init, REAL min, REAL max, REAL step)
        {
            addGenericRange(label, "nentry", nullptr, init, min, max, step);
        }
    
        void addNumEntryVarname(const char* label, const char* varname, REAL* zone, REAL init, REAL min, REAL max, REAL step)
        {
            addGenericRange(label, "nentry", varname, init, min, max, step);
        }

        // -- passive widgets
    
        virtual void addGenericBargraph(const char* label, const char* type, const char* varname, REAL min, REAL max)
        {
            std::string path = buildPath(label);
            fFullPaths.push_back(path);
            
            fUI << fCloseUIPar;
            tab(fTab, fUI); fUI << "{";
            fTab += 1;
            tab(fTab, fUI); fUI << "\"type\": \"" << type << "\",";
            tab(fTab, fUI); fUI << "\"label\": \"" << escapeJSON(label) << "\",";
            if (varname) { tab(fTab, fUI); fUI << "\"varname\": \"" << escapeJSON(varname) << "\","; }
         
            // Generate 'shortname' entry
            tab(fTab, fUI); fUI << "\"shortname\": \"";
        
            // Add fUI section
            fAllUI.push_back(fUI.str());
            fUI.str("");
            
            tab(fTab, fUI); fUI << "\"address\": \"" << escapeJSON(path) << "\",";
            if (fPathTable.size() > 0) {
                tab(fTab, fUI); fUI << "\"index\": " << getAddressIndex(path) << ",";
            }
            addMeta(fTab);
            tab(fTab, fUI); fUI << "\"min\": "; writeReal(fUI, min); fUI << ",";
            tab(fTab, fUI); fUI << "\"max\": "; writeReal(fUI, max);
            fTab -= 1;
            tab(fTab, fUI); fUI << "}";
            fCloseUIPar = ',';
        }

        virtual void addHorizontalBargraph(const char* label, REAL* zone, REAL min, REAL max) 
        {
            addGenericBargraph(label, "hbargraph", nullptr, min, max);
        }
    
        void addHorizontalBargraphVarname(const char* label, const char* varname, REAL* zone, REAL min, REAL max)
        {
            addGenericBargraph(label, "hbargraph", varname, min, max);
        }
    
        virtual void addVerticalBargraph(const char* label, REAL* zone, REAL min, REAL max)
        {
            addGenericBargraph(label, "vbargraph", nullptr, min, max);
        }
    
        void addVerticalBargraphVarname(const char* label, const char* varname, REAL* zone, REAL min, REAL max)
        {
            addGenericBargraph(label, "vbargraph", varname, min, max);
        }
    
        virtual void addGenericSoundfile(const char* label, const char* varname, const char* url, Soundfile** zone)
        {
            std::string path = buildPath(label);
            fFullPaths.push_back(path);
            
            fUI << fCloseUIPar;
            tab(fTab, fUI); fUI << "{";
            fTab += 1;
            tab(fTab, fUI); fUI << "\"type\": \"" << "soundfile" << "\",";
            tab(fTab, fUI); fUI << "\"label\": \"" << label << "\"" << ",";
            if (varname) { tab(fTab, fUI); fUI << "\"varname\": \"" << escapeJSON(varname) << "\","; }
        
            // Generate 'shortname' entry
            tab(fTab, fUI); fUI << "\"shortname\": \"";
        
            // Add fUI section
            fAllUI.push_back(fUI.str());
            fUI.str("");
        
            tab(fTab, fUI); fUI << "\"url\": \"" << escapeJSON(url) << "\"" << ",";
            if (fPathTable.size() > 0) {
                tab(fTab, fUI); fUI << "\"address\": \"" << escapeJSON(path) << "\",";
                tab(fTab, fUI); fUI << "\"index\": " << getAddressIndex(path) << ((fMetaAux.size() > 0) ? "," : "");
            } else {
                tab(fTab, fUI); fUI << "\"address\": \"" << escapeJSON(path) << "\"" << ((fMetaAux.size() > 0) ? "," : "");
            }
            addMeta(fTab, false);
            fTab -= 1;
            tab(fTab, fUI); fUI << "}";
            fCloseUIPar = ',';
        }
    
        virtual void addSoundfile(const char* label, const char* url, Soundfile** zone)
        {
            addGenericSoundfile(label, nullptr, url, zone);
        }
    
        void addSoundfileVarname(const char* label, const char* varname, const char* url, Soundfile** zone)
        {
            addGenericSoundfile(label, varname, url, zone);
        }

        // -- convolutions : the element of convolve("label", N, M), its channels N, its length M and
        // the bytes of one prepared response

        virtual void addConvolve(const char* label, const char* url, int channels, int length, size_t bytes, Convolve* zone)
        {
            std::string path = buildPath(label);
            fFullPaths.push_back(path);

            fUI << fCloseUIPar;
            tab(fTab, fUI); fUI << "{";
            fTab += 1;
            tab(fTab, fUI); fUI << "\"type\": \"" << "convolve" << "\",";
            tab(fTab, fUI); fUI << "\"label\": \"" << label << "\"" << ",";

            // Generate 'shortname' entry
            tab(fTab, fUI); fUI << "\"shortname\": \"";

            // Add fUI section
            fAllUI.push_back(fUI.str());
            fUI.str("");

            tab(fTab, fUI); fUI << "\"url\": \"" << escapeJSON(url) << "\"" << ",";
            tab(fTab, fUI); fUI << "\"channels\": " << channels << ",";
            tab(fTab, fUI); fUI << "\"length\": " << length << ",";
            tab(fTab, fUI); fUI << "\"data_bytes\": " << (unsigned long long)bytes << ",";
            if (fPathTable.size() > 0) {
                tab(fTab, fUI); fUI << "\"address\": \"" << escapeJSON(path) << "\",";
                tab(fTab, fUI); fUI << "\"index\": " << getAddressIndex(path) << ((fMetaAux.size() > 0) ? "," : "");
            } else {
                tab(fTab, fUI); fUI << "\"address\": \"" << escapeJSON(path) << "\"" << ((fMetaAux.size() > 0) ? "," : "");
            }
            addMeta(fTab, false);
            fTab -= 1;
            tab(fTab, fUI); fUI << "}";
            fCloseUIPar = ',';
        }

        // -- metadata declarations

        virtual void declare(REAL* zone, const char* key, const char* val)
        {
            fMetaAux.push_back(std::make_pair(key, val));
        }
    
        // Meta interface
        virtual void declare(const char* key, const char* value)
        {
            fMeta << fCloseMetaPar;
            // fName found in metadata
            if ((strcmp(key, "name") == 0) && (fName == "")) fName = value;
            // fFileName found in metadata
            if ((strcmp(key, "filename") == 0) && (fFileName == "")) fFileName = value;
            tab(fTab, fMeta); fMeta << "{ " << "\"" << escapeJSON(key) << "\"" << ": " << "\"" << escapeJSON(value) << "\" }";
            fCloseMetaPar = ',';
        }

        std::string JSON(bool flat = false)
        {
            if (fJSON.empty()) {
                fTab = 0;
                std::stringstream JSON;
                JSON << "{";
                fTab += 1;
                tab(fTab, JSON); JSON << "\"name\": \"" << escapeJSON(fName) << "\",";
                tab(fTab, JSON); JSON << "\"filename\": \"" << escapeJSON(fFileName) << "\",";
                if (fVersion != "") { tab(fTab, JSON); JSON << "\"version\": \"" << escapeJSON(fVersion) << "\","; }
                if (fCompileOptions != "") { tab(fTab, JSON); JSON << "\"compile_options\": \"" << escapeJSON(fCompileOptions) << "\","; }
                if (fLibraryList.size() > 0) {
                    tab(fTab, JSON);
                    JSON << "\"library_list\": [";
                    for (size_t i = 0; i < fLibraryList.size(); i++) {
                        JSON << "\"" << escapeJSON(fLibraryList[i]) << "\"";
                        if (i < (fLibraryList.size() - 1)) JSON << ",";
                    }
                    JSON << "],";
                }
                if (fIncludePathnames.size() > 0) {
                    tab(fTab, JSON);
                    JSON << "\"include_pathnames\": [";
                    for (size_t i = 0; i < fIncludePathnames.size(); i++) {
                        JSON << "\"" << escapeJSON(fIncludePathnames[i]) << "\"";
                        if (i < (fIncludePathnames.size() - 1)) JSON << ",";
                    }
                    JSON << "],";
                }
                if (fDSPSize != -1) { tab(fTab, JSON); JSON << "\"size\": " << fDSPSize << ","; }
                if (fMemoryLayout.size() > 0) {
                    tab(fTab, JSON);
                    JSON << "\"memory_layout\": [";
                    for (size_t i = 0; i < fMemoryLayout.size(); i++) {
                        // DSP or field name, type, size, size-in-bytes, reads, writes
                        MemoryLayoutItem item = fMemoryLayout[i];
                        tab(fTab + 1, JSON);
                        JSON << "{ \"name\": \"" << escapeJSON(item.name) << "\", ";
                        JSON << "\"type\": \"" << escapeJSON(item.type) << "\", ";
                        JSON << "\"size\": " << item.size << ", ";
                        JSON << "\"size_bytes\": " << item.size_bytes << ", ";
                        JSON << "\"read\": " << item.read << ", ";
                        JSON << "\"write\": " << item.write << " }";
                        if (i < (fMemoryLayout.size() - 1)) JSON << ",";
                    }
                    tab(fTab, JSON);
                    JSON << "],";
                    
                    // Compute statistics
                    tab(fTab, JSON);
                    JSON << "\"compute_cost\": [{";
                    tab(fTab + 1, JSON);
                    JSON << "\"load\": " << fIComp.fLoad << ", ";
                    tab(fTab + 1, JSON);
                    JSON << "\"store\": " << fIComp.fStore << ", ";
                    tab(fTab + 1, JSON);
                    JSON << "\"declare\": " << fIComp.fDeclare << ", ";
                    tab(fTab + 1, JSON);
                    JSON << "\"number\": " << fIComp.fNumbers << ", ";
                    tab(fTab + 1, JSON);
                    JSON << "\"cast\": " << fIComp.fCast << ", ";
                    tab(fTab + 1, JSON);
                    JSON << "\"select\": " << fIComp.fSelect << ", ";
                    tab(fTab + 1, JSON);
                    JSON << "\"loop\": " << fIComp.fLoop << ", ";
                    tab(fTab + 1, JSON);
                    JSON << "\"binop\": [{ ";
                    JSON << "\"total\": " << fIComp.fBinop;
                    int size1 = (int)fIComp.fBinopSymbolTable.size();
                    if (size1 > 0) {
                        JSON << ", ";
                        for (const auto& it : fIComp.fBinopSymbolTable) {
                            JSON << "\"" << it.first << "\": " << it.second;
                            JSON << ((--size1 == 0) ? " }" : ", ");
                        }
                    } else {
                        JSON << " }";
                    }
                    JSON << "], ";
                    tab(fTab + 1, JSON);
                    JSON << "\"mathop\": [{ ";
                    JSON << "\"total\": " << fIComp.fMathop;
                    int size2 = (int)fIComp.fFunctionSymbolTable.size();
                    if (size2 > 0) {
                        JSON << ", ";
                        for (const auto& it : fIComp.fFunctionSymbolTable) {
                            JSON << "\"" << it.first << "\": " << it.second;
                            JSON << ((--size2 == 0) ? " }" : ", ");
                        }
                    } else {
                        JSON << " }";
                    }
                    JSON << "]";
                    tab(fTab, JSON);
                    JSON << "}],";
                }
                if (fSHAKey != "") { tab(fTab, JSON); JSON << "\"sha_key\": \"" << escapeJSON(fSHAKey) << "\","; }
                if (fExpandedCode != "") { tab(fTab, JSON); JSON << "\"code\": \"" << escapeJSON(fExpandedCode) << "\","; }
                tab(fTab, JSON); JSON << "\"inputs\": " << fInputs << ",";
                tab(fTab, JSON); JSON << "\"outputs\": " << fOutputs << ",";
                if (fSRIndex != -1) { tab(fTab, JSON); JSON << "\"sr_index\": " << fSRIndex << ","; }
                tab(fTab, fMeta); fMeta << "],";
              
                // Add last UI section
                fAllUI.push_back(fUI.str());
                // Finalize UI generation
                fUI.str("");
                // Add N-1 sections
                for (size_t i = 0; i < fAllUI.size()-1; i++) {
                    fUI << fAllUI[i] << fFull2Short[fFullPaths[i]] << "\",";
                }
                // And the last one
                fUI << fAllUI[fAllUI.size()-1];
                // Terminates the UI section
                tab(fTab, fUI); fUI << "]";
            
                fTab -= 1;
                if (fCloseMetaPar == ',') { // If "declare" has been called, fCloseMetaPar state is now ','
                    JSON << fMeta.str() << fUI.str();
                } else {
                    JSON << fUI.str();
                }
                
                tab(fTab, JSON); JSON << "}";
                
                // Keep result in fJSON
                fJSON = JSON.str();
            }
            return (flat) ? flatten(fJSON) : fJSON;
        }

        // Stream JSON to a caller-provided output to avoid extra copies.
        void writeJSON(std::ostream& out, bool flat = false)
        {
            const std::string& json = JSON(flat);
            out << json;
        }
    
};

// The part of JSONUI that does not depend on FAUSTFLOAT, for the code compiled apart from its users
// (libOSCFaust), which would otherwise have to name a class that depends on their FAUSTFLOAT.

struct FAUST_API JSONUIBase {

    virtual ~JSONUIBase() {}

    virtual std::string JSON(bool flat = false) = 0;

};

// Externally available class using FAUSTFLOAT. EXT_REAL is the FAUSTFLOAT of the code that uses the
// class. It is a template parameter rather than FAUSTFLOAT used in the class, so that its specializations
// do not share a name between libfaust, compiled with its own FAUSTFLOAT, and a client compiled with
// another one: the linker would keep one of the two definitions for both.

template <typename EXT_REAL>
struct FAUST_API JSONUIExt : public JSONUIReal<EXT_REAL>, public UI, public JSONUIBase {
    
    JSONUIExt(const std::string& name,
           const std::string& filename,
           int inputs,
           int outputs,
           int sr_index,
           const std::string& sha_key,
           const std::string& dsp_code,
           const std::string& version,
           const std::string& compile_options,
           const std::vector<std::string>& library_list,
           const std::vector<std::string>& include_pathnames,
           int size,
           const PathTableType& path_table,
           MemoryLayoutType memory_layout,
           InstComplexity inst_comp):
    JSONUIReal<EXT_REAL>(name, filename,
                          inputs, outputs,
                          sr_index,
                          sha_key, dsp_code,
                          version, compile_options,
                          library_list, include_pathnames,
                          size, path_table,
                          memory_layout, inst_comp)
    {}
    
    JSONUIExt(const std::string& name, const std::string& filename, int inputs, int outputs):
    JSONUIReal<EXT_REAL>(name, filename, inputs, outputs)
    {}
    
    JSONUIExt(int inputs, int outputs):JSONUIReal<EXT_REAL>(inputs, outputs)
    {}
    
    JSONUIExt():JSONUIReal<EXT_REAL>()
    {}

    virtual void openTabBox(const char* label)
    {
        JSONUIReal<EXT_REAL>::openTabBox(label);
    }
    virtual void openHorizontalBox(const char* label)
    {
        JSONUIReal<EXT_REAL>::openHorizontalBox(label);
    }
    virtual void openVerticalBox(const char* label)
    {
        JSONUIReal<EXT_REAL>::openVerticalBox(label);
    }
    virtual void closeBox()
    {
        JSONUIReal<EXT_REAL>::closeBox();
    }
    
    // -- active widgets
    
    virtual void addButton(const char* label, EXT_REAL* zone)
    {
        JSONUIReal<EXT_REAL>::addButton(label, zone);
    }
    void addButtonVarname(const char* label, const char* varname, EXT_REAL* zone)
    {
        JSONUIReal<EXT_REAL>::addButtonVarname(label, varname, zone);
    }
    virtual void addCheckButton(const char* label, EXT_REAL* zone)
    {
        JSONUIReal<EXT_REAL>::addCheckButton(label, zone);
    }
    void addCheckButtonVarname(const char* label, const char* varname, EXT_REAL* zone)
    {
        JSONUIReal<EXT_REAL>::addCheckButtonVarname(label, varname, zone);
    }
    virtual void addVerticalSlider(const char* label, EXT_REAL* zone, EXT_REAL init, EXT_REAL min, EXT_REAL max, EXT_REAL step)
    {
        JSONUIReal<EXT_REAL>::addVerticalSlider(label, zone, init, min, max, step);
    }
    void addVerticalSliderVarname(const char* label, const char* varname, EXT_REAL* zone, EXT_REAL init, EXT_REAL min, EXT_REAL max, EXT_REAL step)
    {
        JSONUIReal<EXT_REAL>::addVerticalSliderVarname(label, varname, zone, init, min, max, step);
    }
    virtual void addHorizontalSlider(const char* label, EXT_REAL* zone, EXT_REAL init, EXT_REAL min, EXT_REAL max, EXT_REAL step)
    {
        JSONUIReal<EXT_REAL>::addHorizontalSlider(label, zone, init, min, max, step);
    }
    void addHorizontalSliderVarname(const char* label, const char* varname, EXT_REAL* zone, EXT_REAL init, EXT_REAL min, EXT_REAL max, EXT_REAL step)
    {
        JSONUIReal<EXT_REAL>::addHorizontalSliderVarname(label, varname, zone, init, min, max, step);
    }
    virtual void addNumEntry(const char* label, EXT_REAL* zone, EXT_REAL init, EXT_REAL min, EXT_REAL max, EXT_REAL step)
    {
        JSONUIReal<EXT_REAL>::addNumEntry(label, zone, init, min, max, step);
    }
    void addNumEntryVarname(const char* label, const char* varname, EXT_REAL* zone, EXT_REAL init, EXT_REAL min, EXT_REAL max, EXT_REAL step)
    {
        JSONUIReal<EXT_REAL>::addNumEntryVarname(label, varname, zone, init, min, max, step);
    }
    
    // -- passive widgets
    
    virtual void addHorizontalBargraph(const char* label, EXT_REAL* zone, EXT_REAL min, EXT_REAL max)
    {
        JSONUIReal<EXT_REAL>::addHorizontalBargraph(label, zone, min, max);
    }
    void addHorizontalBargraphVarname(const char* label, const char* varname, EXT_REAL* zone, EXT_REAL min, EXT_REAL max)
    {
        JSONUIReal<EXT_REAL>::addHorizontalBargraphVarname(label, varname, zone, min, max);
    }
    virtual void addVerticalBargraph(const char* label, EXT_REAL* zone, EXT_REAL min, EXT_REAL max)
    {
        JSONUIReal<EXT_REAL>::addVerticalBargraph(label, zone, min, max);
    }
    void addVerticalBargraphVarname(const char* label, const char* varname, EXT_REAL* zone, EXT_REAL min, EXT_REAL max)
    {
        JSONUIReal<EXT_REAL>::addVerticalBargraphVarname(label, varname, zone, min, max);
    }
    
    // -- soundfiles
    
    virtual void addSoundfile(const char* label, const char* url, Soundfile** sf_zone)
    {
        JSONUIReal<EXT_REAL>::addSoundfile(label, url, sf_zone);
    }
    void addSoundfileVarname(const char* label, const char* varname, const char* url, Soundfile** sf_zone)
    {
        JSONUIReal<EXT_REAL>::addSoundfileVarname(label, varname, url, sf_zone);
    }

    // -- convolutions

    virtual void addConvolve(const char* label, const char* url, int channels, int length, size_t bytes, Convolve* zone)
    {
        JSONUIReal<EXT_REAL>::addConvolve(label, url, channels, length, bytes, zone);
    }
    
    // -- metadata declarations
    
    virtual void declare(EXT_REAL* zone, const char* key, const char* val)
    {
        JSONUIReal<EXT_REAL>::declare(zone, key, val);
    }

    virtual void declare(const char* key, const char* val)
    {
        JSONUIReal<EXT_REAL>::declare(key, val);
    }

    virtual std::string JSON(bool flat = false)
    {
        return JSONUIReal<EXT_REAL>::JSON(flat);
    }

    virtual ~JSONUIExt() {}
    
};

// An alias rather than a class, whose name would not depend on FAUSTFLOAT

using JSONUI = JSONUIExt<FAUSTFLOAT>;

#endif // FAUST_JSONUI_H
/**************************  END  JSONUI.h **************************/
