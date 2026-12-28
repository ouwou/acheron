#include "ProcessMemory.hpp"

#include <QtGlobal>

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__GLIBC__)
#include <malloc.h>
#endif

namespace Acheron {
namespace Core {
namespace ProcessMemory {

void giveBackUnused()
{
#if defined(Q_OS_WIN)
    HeapCompact(GetProcessHeap(), 0);
    // what's still in use comes back by itself when it's touched
    SetProcessWorkingSetSize(GetCurrentProcess(), SIZE_T(-1), SIZE_T(-1));
#elif defined(__GLIBC__)
    malloc_trim(0);
#endif
}

} // namespace ProcessMemory
} // namespace Core
} // namespace Acheron
