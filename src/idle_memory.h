#pragma once

#include <QElapsedTimer>
#include <QPixmapCache>
#include <windows.h>
#include <psapi.h>

class IdleMemory {
public:
    bool trim()
    {
        if (lastTrim.isValid() && lastTrim.elapsed() < 300000)
            return false;
        PROCESS_MEMORY_COUNTERS memory{};
        if (!GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory)) ||
            memory.WorkingSetSize < 80ull * 1024 * 1024)
            return false;
        QPixmapCache::clear();
        // Only after sustained idle. Trimming on every close would page hot UI data back in.
        if (!SetProcessWorkingSetSize(GetCurrentProcess(), SIZE_T(-1), SIZE_T(-1)))
            return false;
        lastTrim.start();
        return true;
    }

private:
    QElapsedTimer lastTrim;
};
