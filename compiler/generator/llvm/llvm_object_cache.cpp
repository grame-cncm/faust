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

#ifdef _WIN32
#pragma warning(disable : 4141 4146 4244 4267 4275 4800)
#endif

#include "llvm_object_cache.hh"

/*
    This file is compiled with -fno-rtti (see build/CMakeLists.txt): LLVM is often built
    without RTTI, and a class that derives from llvm::ObjectCache would then refer to a
    'typeinfo for llvm::ObjectCache' that no library defines.

    It is the only one, and it must stay so small that no exception can be thrown or caught
    in it, even by the inline functions of the standard library (std::string, containers...).
    Without RTTI, clang emits in the object file its own copy of the type_info of each exception
    class and of its bases, std::exception included. On macOS arm64 the copies are private to
    the library or program they are linked in, and the C++ runtime compares the address of a
    type_info: all of libfaust then uses the copy, and a client cannot catch as std::exception
    what libfaust throws.
*/
class ObjectCacheAdapter : public llvm::ObjectCache {
   private:
    FaustObjectCache* fCache;

    virtual void anchor() {}

   public:
    ObjectCacheAdapter(FaustObjectCache* cache) : fCache(cache) {}

    virtual ~ObjectCacheAdapter() {}

    virtual void notifyObjectCompiled(const llvm::Module* M, llvm::MemoryBufferRef Obj)
    {
        fCache->setObject(Obj);
    }

    virtual std::unique_ptr<llvm::MemoryBuffer> getObject(const llvm::Module* M)
    {
        return fCache->getObject();
    }
};

llvm::ObjectCache* createObjectCacheAdapter(FaustObjectCache* cache)
{
    return new ObjectCacheAdapter(cache);
}
