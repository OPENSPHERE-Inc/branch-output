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

#include <obs-module.h>

#include <QCoreApplication>
#include <QThread>

#include "plugin-support.h"
#include "locking.hpp"

OutputMutex::OutputMutex()
{
    pthread_mutex_init_recursive(&mutex);
}

OutputMutex::~OutputMutex()
{
    pthread_mutex_destroy(&mutex);
}

void OutputMutex::lock()
{
    pthread_mutex_lock(&mutex);

    if constexpr (LOCK_CHECKS_ENABLED) {
        if (depth++ == 0) {
            owner.store(std::this_thread::get_id(), std::memory_order_relaxed);
        }
    }
}

void OutputMutex::unlock()
{
    if constexpr (LOCK_CHECKS_ENABLED) {
        if (--depth == 0) {
            owner.store(std::thread::id(), std::memory_order_relaxed);
        }
    }

    pthread_mutex_unlock(&mutex);
}

void OutputMutex::checkHeld(const char *where) const
{
    if constexpr (LOCK_CHECKS_ENABLED) {
        if (owner.load(std::memory_order_relaxed) != std::this_thread::get_id()) {
            obs_log(LOG_ERROR, "Lock check failed: %s runs without outputMutex held", where);
        }
    }
}

void checkUiThread(const char *where)
{
    if constexpr (LOCK_CHECKS_ENABLED) {
        auto *app = QCoreApplication::instance();
        if (!app || QThread::currentThread() != app->thread()) {
            obs_log(LOG_ERROR, "Lock check failed: %s runs off the UI thread", where);
        }
    }
}

void checkUiOrDestroyThread(const char *where)
{
    if constexpr (LOCK_CHECKS_ENABLED) {
        // Checked first: QThread::currentThread() would adopt the destroy thread into Qt.
        if (obs_in_task_thread(OBS_TASK_DESTROY)) {
            return;
        }

        auto *app = QCoreApplication::instance();
        if (!app || QThread::currentThread() != app->thread()) {
            obs_log(LOG_ERROR, "Lock check failed: %s runs off the UI and destroy threads", where);
        }
    }
}
