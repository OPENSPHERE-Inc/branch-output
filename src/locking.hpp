/*
Branch Output Plugin
Copyright (C) 2024 OPENSPHERE Inc. info@opensphere.co.jp

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

#pragma once

#include <util/threading.h>

#include <atomic>
#include <mutex>
#include <thread>

#ifdef ENABLE_LOCK_CHECKS
inline constexpr bool LOCK_CHECKS_ENABLED = true;
#else
inline constexpr bool LOCK_CHECKS_ENABLED = false;
#endif

// Holds a pthread mutex for its scope.
class MutexLock {
public:
    explicit MutexLock(pthread_mutex_t *target) : mutex(target) { pthread_mutex_lock(mutex); }
    ~MutexLock() { pthread_mutex_unlock(mutex); }
    MutexLock(const MutexLock &) = delete;
    MutexLock &operator=(const MutexLock &) = delete;

private:
    pthread_mutex_t *mutex;
};

// Recursive mutex that records its holding thread while lock checks are enabled.
class OutputMutex {
public:
    OutputMutex();
    ~OutputMutex();
    OutputMutex(const OutputMutex &) = delete;
    OutputMutex &operator=(const OutputMutex &) = delete;

    void lock();
    void unlock();
    // Logs an error when the calling thread does not hold this mutex.
    void checkHeld(const char *where) const;

private:
    pthread_mutex_t mutex;
    // Read from any thread. A thread finds its own ID here only after storing it itself, so
    // relaxed ordering suffices.
    std::atomic<std::thread::id> owner{std::thread::id()};
    // Recursion depth, touched only by the holding thread.
    unsigned int depth = 0;
};

using OutputLock = std::lock_guard<OutputMutex>;

// Logs an error when called off the UI thread.
void checkUiThread(const char *where);
// Logs an error when called off both the UI thread and the libobs destroy thread.
void checkUiOrDestroyThread(const char *where);
