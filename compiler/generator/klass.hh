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

#ifndef _KLASS_H
#define _KLASS_H

/**********************************************************************
        - klass.h : class C++ to be filled (FAUST project) -

         History :
         -----------
         17-10-2001 : initial implementation  (yo)
         18-10-2001 : add getFreshID (yo)
         02-11-2001 : add sub-classes (yo)
         06-11-2001 : change classers impression (yo)

***********************************************************************/

#include <list>
#include <map>
#include <set>
#include <string>

#include "graphSorting.hh"
#include "loop.hh"
#include "property.hh"
#include "sigtype.hh"
#include "tlib.hh"
#include "uitree.hh"

class Klass {
   protected:
    // we make it global because several classes may need
    // power def but we want the code to be generated only once
    static bool fNeedPowerDef;
    static bool fNeedApproxRoundDef;  ///< -mapp : faust_floor_approx, faust_ceil_approx

    Klass*      fParentKlass;  ///< Klass in which this Klass is embedded, void if toplevel Klass
    std::string fKlassName;
    std::string fSuperKlassName;
    int         fNumInputs;
    int         fNumOutputs;
    int         fNumActives;     ///< number of active controls in the UI (sliders, buttons, etc.)
    int         fNumPassives;    ///< number of passive widgets in the UI (bargraphs, etc.)
    int         fNumSoundfiles;  ///< number of soundfiles in the UI (also counted in fNumActives)

    std::set<std::string> fIncludeFileSet;
    std::set<std::string> fLibrarySet;

    std::list<Klass*> fSubClassList;

    std::list<std::string> fDeclCode;
    std::list<std::string> fStaticInitCode;     ///< static init code for class constant tables
    std::list<std::string> fStaticDestroyCode;  ///< static destroy code for class constant tables
    std::list<std::string> fStaticFields;       ///< static fields after class
    std::map<Tree, std::string> fConstantTables;  ///< rdtable -> table name, kept by the top
                                                  ///< Klass (LES-TABLES-DU-PROGRAMME)
    std::list<std::string> fInitCode;
    std::list<std::string> fInitUICode;
    std::list<std::string> fClearCode;
    std::list<std::string> fUICode;
    std::list<std::string> fPublicCode;
    std::list<std::string> fUIMacro;

#if 0
    std::list<std::string>        fSlowDecl;
    std::list<std::string>        fSharedDecl;            ///< declare shared variables for openMP
    std::list<std::string>        fCommonCode;            ///< code executed by all threads
    std::list<std::string>        fSlowCode;
    std::list<std::string>        fEndCode;
#endif
    std::list<std::string> fSharedDecl;        ///< shared declarations
    std::list<std::string> fFirstPrivateDecl;  ///< first private declarations

    std::list<std::string> fZone1Code;   ///< shared vectors
    std::list<std::string> fZone2Code;   ///< first private
    std::list<std::string> fZone2bCode;  ///< single once per block
    std::list<std::string> fZone2cCode;  ///< single once per block
    std::list<std::string> fZone3Code;   ///< private every sub block
    std::list<std::string> fZone3Post;   ///< after every sub block
    std::list<std::string> fZone4Code;   ///< code after all loops

    Loop*           fTopLoop;       ///< active loops currently open
    // -cut (LA-COUPE-DANS-LE-SCALAIRE) : the per-sample loops of a chunk, two or more ; fTopLoop
    // is the one being written. Each loop after the first replays IOTA from its value before the
    // first (fCutIota)
    std::vector<Loop*> fCutLoops;
    bool  fCutIota     = false;
    std::vector<std::pair<std::string, std::string>> fCutConeReads;
    std::list<std::string> fCutBetween;  ///< -fircol : the code between the first two loops
    property<Loop*> fLoopProperty;  ///< loops used to compute some signals

    bool fVec;
    bool fBlockBound = false;  ///< some emitted structure (dense delay window) is only
                               ///< valid for count <= gVecSize : compute must chunk

   public:
    Klass(const std::string& name, const std::string& super, int numInputs, int numOutputs,
          bool __vec = false)
        : fParentKlass(0),
          fKlassName(name),
          fSuperKlassName(super),
          fNumInputs(numInputs),
          fNumOutputs(numOutputs),
          fNumActives(0),
          fNumPassives(0),
          fNumSoundfiles(0),
          fTopLoop(new Loop(0, "count")),
          fVec(__vec)
    {
    }

    virtual ~Klass() {}

    void setParentKlass(Klass* parent)
    {
        // std::cerr << this << " setParentKlass(" << parent << ")" << std::endl;
        fParentKlass = parent;
    }
    Klass* getParentKlass() { return fParentKlass; }
    Klass* getTopParentKlass()
    {
        return (fParentKlass != 0) ? fParentKlass->getTopParentKlass() : this;
    }
    std::string getFullClassName()
    {
        return (fParentKlass != 0) ? fParentKlass->getFullClassName() + "::" + getClassName()
                                   : getClassName();
    }  ///< Returns the name of the class

    void openLoop(const std::string& size);
    void openLoop(Tree recsymbol, const std::string& size);
    void closeLoop(Tree sig);

    void setLoopProperty(Tree sig, Loop* l);   ///< Store the loop used to compute a signal
    bool getLoopProperty(Tree sig, Loop*& l);  ///< Returns the loop used to compute a signal
    void listAllLoopProperties(
        Tree            sig, std::set<Loop*>&,
        std::set<Tree, treeorder>& visited);  ///< Returns all the loop used to compute a signal

    const std::string& getClassName() const
    {
        return fKlassName;
    }  ///< Returns the name of the class

    Loop* topLoop() { return fTopLoop; }
    // -cut : open the loops after the first, then select the loop the statements go to
    void openCutLoops(int nloops = 2)
    {
        fCutLoops.assign(1, fTopLoop);
        for (int k = 1; k < nloops; k++) {
            fCutLoops.push_back(new Loop(0, "count"));
        }
        fBlockBound = true;  // the loops exchange values through buffers of one chunk
    }
    bool hasCutLoops() const { return fCutLoops.size() >= 2; }
    int  cutLoopCount() const { return int(fCutLoops.size()); }
    void selectCutLoop(int p) { fTopLoop = fCutLoops[p]; }
    int  selectedCutLoop() const
    {
        for (size_t k = 0; k < fCutLoops.size(); k++) {
            if (fTopLoop == fCutLoops[k]) {
                return int(k);
            }
        }
        return 0;
    }
    void setCutIota() { fCutIota = true; }
    void addCutBetween(const std::string& str) { fCutBetween.push_back(str); }
    bool cutLoopMentions(int p, const std::string& vname) const;  ///< loop p mentions vname (a whole word)
    // -cut : a value stored for a later loop, in the selected loop (where the value is computed)
    // even in the cone mode
    void addCutStore(const Statement& stmt) { fTopLoop->addExecCode(stmt); }
    // the buffers of the cone of the settled regime, with the temporary each one copies
    void addCutConeRead(const std::string& buf, const std::string& temp) { fCutConeReads.push_back({buf, temp}); }

    void buildTasksList();

    void addIncludeFile(const std::string& str) { fIncludeFileSet.insert(str); }

    void addLibrary(const std::string& str) { fLibrarySet.insert(str); }

    void rememberNeedPowerDef() { fNeedPowerDef = true; }
    void rememberNeedApproxRoundDef() { fNeedApproxRoundDef = true; }

    void collectIncludeFile(std::set<std::string>& S);

    void collectLibrary(std::set<std::string>& S);

    void addSubKlass(Klass* son) { fSubClassList.push_back(son); }

    void addDeclCode(const std::string& str) { fDeclCode.push_back(str); }

    void addInitCode(const std::string& str) { fInitCode.push_back(str); }
    void addInitUICode(const std::string& str) { fInitUICode.push_back(str); }
    void addClearCode(const std::string& str) { fClearCode.push_back(str); }

    void addStaticInitCode(const std::string& str) { fStaticInitCode.push_back(str); }
    void addStaticDestroyCode(const std::string& str) { fStaticDestroyCode.push_back(str); }

    void addStaticFields(const std::string& str) { fStaticFields.push_back(str); }

    // The constant tables of the program, whatever the generator that reads them
    bool getConstantTable(Tree tbl, std::string& vname)
    {
        auto it = fConstantTables.find(tbl);
        if (it == fConstantTables.end()) return false;
        vname = it->second;
        return true;
    }
    void setConstantTable(Tree tbl, const std::string& vname) { fConstantTables[tbl] = vname; }

    void addUICode(const std::string& str) { fUICode.push_back(str); }
    // a public method of the class, printed after buildUserInterface
    void addPublicCode(const std::string& str) { fPublicCode.push_back(str); }

    void addUIMacro(const std::string& str) { fUIMacro.push_back(str); }

    void incUIActiveCount() { fNumActives++; }
    void incUIPassiveCount() { fNumPassives++; }
    void incUISoundfileCount() { fNumSoundfiles++; }

    void addSharedDecl(const std::string& str) { fSharedDecl.push_back(str); }
    void addFirstPrivateDecl(const std::string& str) { fFirstPrivateDecl.push_back(str); }

    void addZone1(const std::string& str) { fZone1Code.push_back(str); }
    // schedule-verified scalarization : demote a kSingleDelay [2]-vector to
    // a plain scalar when the EMITTED order proves it legal (every delayed
    // read precedes the write, everything unconditional). Returns true when
    // the demotion was applied. See generateDelayLine (kSingleDelay).
    bool scalarizeSingleDelay(const std::string& vname);
    void sinkExpensiveCalls();

    void addZone2(const std::string& str) { fZone2Code.push_back(str); }
    void addZone2b(const std::string& str) { fZone2bCode.push_back(str); }
    void addZone2c(const std::string& str) { fZone2cCode.push_back(str); }
    void addZone3(const std::string& str) { fZone3Code.push_back(str); }
    void addZone3Post(const std::string& str) { fZone3Post.push_back(str); }

    // declare that some emitted structure requires count <= gVecSize
    // (the compute skeleton must then process the buffer in chunks)
    void setBlockBound() { fBlockBound = true; }
    void addZone4(const std::string& str) { fZone4Code.push_back(str); }

    void addPreCode(const Statement& stmt) { fTopLoop->addPreCode(stmt); }
    /// the number of statements of the loop over the samples
    size_t execSize() const { return fTopLoop->fExecCode.size(); }
    /// From the statement number 'from' to the last one, the statements that are not in the
    /// block 'block' are put in it, at their place
    void encloseExecCode(size_t from, const std::string& block);
    void addExecCode(const Statement& stmt);
    void addPostCode(const Statement& stmt) { fTopLoop->addPostCode(stmt); }

    // The settled regime (-st, LE-REGIME-FIGE) : while fConeMode, the statements of the loop go to
    // the cone, a temporary declared before the loop ; while fConeUpdateMode, to the updates of the
    // smoothers' states, which a settled block never runs. The cone runs once before the loop (after
    // fConeHead), the block is settled when no test (each 1 while its smoother moves) holds, and the
    // loop is printed twice : without the cone, and with the updates and the cone at its head
    bool                   fConeMode       = false;
    bool                   fConeUpdateMode = false;
    std::list<Statement>   fConeCode;
    std::list<Statement>   fConeUpdates;
    std::list<std::string> fConeHead;
    std::list<std::string> fConeTests;
    bool                   coneMentions(const std::string& vname) const;
    void                   printSettledLoops(int n, std::ostream& fout);
    void                   printCutLoops(int n, std::ostream& fout, const std::list<Statement>* head, bool settled = false);

    virtual void println(int n, std::ostream& fout);

    virtual void printComputeMethod(int n, std::ostream& fout);
    virtual void printComputeMethodScalarBlock(int n, std::ostream& fout);
    virtual void printComputeMethodVectorFaster(int n, std::ostream& fout);
    virtual void printComputeMethodVectorSimple(int n, std::ostream& fout);
    virtual void printComputeMethodOpenMP(int n, std::ostream& fout);
    virtual void printComputeMethodScheduler(int n, std::ostream& fout);

    virtual void printLoopGraphScalar(int n, std::ostream& fout);
    virtual void printLoopGraphVector(int n, std::ostream& fout);
    virtual void printLoopGraphOpenMP(int n, std::ostream& fout);
    virtual void printLoopGraphScheduler(int n, std::ostream& fout);
    virtual void printLoopGraphInternal(int n, std::ostream& fout);
    virtual void printGraphDotFormat(std::ostream& fout);

    // experimental
    virtual void printLoopDeepFirst(int n, std::ostream& fout, Loop* l, std::set<Loop*>& visited);

    virtual void printLastLoopLevelScheduler(int n, int lnum, const lset& L, std::ostream& fout);
    virtual void printLoopLevelScheduler(int n, int lnum, const lset& L, std::ostream& fout);
    virtual void printOneLoopScheduler(lset::const_iterator p, int n, std::ostream& fout);
    virtual void printLoopLevelOpenMP(int n, int lnum, const lset& L, std::ostream& fout);

    virtual void printMetadata(int n, const MetaDataSet& S, std::ostream& fout);

    virtual void printIncludeFile(std::ostream& fout);

    virtual void printLibrary(std::ostream& fout);
    virtual void printAdditionalCode(std::ostream& fout);

    int inputs() { return fNumInputs; }
    int outputs() { return fNumOutputs; }
};

class SigIntGenKlass : public Klass {
   public:
    SigIntGenKlass(Klass* parent, const std::string& name) : Klass(name, "", 0, 1, false)
    {
        fParentKlass = parent;
    }

    virtual void println(int n, std::ostream& fout);
};

class SigFloatGenKlass : public Klass {
   public:
    SigFloatGenKlass(Klass* parent, const std::string& name) : Klass(name, "", 0, 1, false)
    {
        fParentKlass = parent;
    }

    virtual void println(int n, std::ostream& fout);
};

#endif
