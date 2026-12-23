#ifndef FFTWPLANNERLOCK_H
#define FFTWPLANNERLOCK_H

#include <mutex>

// FFTW's planner uses global state and is not thread-safe. Every plan
// creation/destruction and FFTW allocation/free must be serialized through
// this single mutex (its execution routines are thread-safe).
inline std::mutex &fftwPlannerMutex()
{
    static std::mutex mutex;
    return mutex;
}

#endif // FFTWPLANNERLOCK_H
