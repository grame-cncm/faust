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

#ifndef LLVM_OBJECT_CACHE_H
#define LLVM_OBJECT_CACHE_H

#include <memory>
#include <string>

#include <llvm/ExecutionEngine/ObjectCache.h>
#include <llvm/Support/MemoryBuffer.h>

/*
    The machine code of a factory: kept when the JIT compiles a module, or given back to it
    when it was loaded from a file.

    The JIT wants a llvm::ObjectCache. The class that derives from it is hidden behind
    createObjectCacheAdapter, in llvm_object_cache.cpp, the only file compiled without RTTI
    (see there why).
*/
class FaustObjectCache {
   private:
    std::string                        fMachineCode;
    std::unique_ptr<llvm::ObjectCache> fAdapter;

   public:
    FaustObjectCache(const std::string& machine_code = "");

    // The adapter keeps the address of its FaustObjectCache
    FaustObjectCache(const FaustObjectCache&)            = delete;
    FaustObjectCache& operator=(const FaustObjectCache&) = delete;

    // To be given to the JIT, valid as long as this object lives
    llvm::ObjectCache* getObjectCache() { return fAdapter.get(); }

    std::string getMachineCode() { return fMachineCode; }

    // Called by the adapter
    void                                setObject(llvm::MemoryBufferRef obj);
    std::unique_ptr<llvm::MemoryBuffer> getObject();
};

// Defined in llvm_object_cache.cpp
llvm::ObjectCache* createObjectCacheAdapter(FaustObjectCache* cache);

#endif
