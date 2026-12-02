#ifndef THREAD_UTILS_H
#define THREAD_UTILS_H

#include <iostream>
#include <cstring>

// Only include Linux-specific scheduler headers when on Linux
#ifdef __linux__
#include <pthread.h>
#include <sched.h>
#endif

namespace ThreadUtils {

    // Pins the calling thread to a specific physical CPU core
    inline bool pin_current_thread(int core_id) {
#ifdef __linux__
        // LINUX IMPLEMENTATION (Production)
        cpu_set_t cpuset;
        CPU_ZERO(&cpuset);
        CPU_SET(core_id, &cpuset);

        pthread_t current_thread = pthread_self();
        int result = pthread_setaffinity_np(current_thread, sizeof(cpu_set_t), &cpuset);

        if (result != 0) {
            std::cerr << "[ERROR] Failed to set thread affinity to core " 
                      << core_id << ": " << std::strerror(result) << "\n";
            return false;
        }

        std::cout << "[INFO] Successfully pinned engine thread to Core " << core_id << "\n";
        return true;
#else
        // macOS / WINDOWS FALLBACK (Local Dev)
        std::cout << "[INFO] Non-Linux OS detected: Core pinning bypassed for core " << core_id << "\n";
        return true;
#endif
    }

    // Optional: Set Real-time Scheduling Priority (SCHED_FIFO)
    inline bool set_realtime_priority() {
#ifdef __linux__
        // LINUX IMPLEMENTATION (Production)
        sched_param param;
        param.sched_priority = sched_get_priority_max(SCHED_FIFO);

        int result = pthread_setschedparam(pthread_self(), SCHED_FIFO, &param);
        if (result != 0) {
            std::cerr << "[WARNING] Failed to set SCHED_FIFO priority (requires root/CAP_SYS_NICE): " 
                      << std::strerror(result) << "\n";
            return false;
        }

        std::cout << "[INFO] Real-time scheduling priority (SCHED_FIFO) set successfully.\n";
        return true;
#else
        // macOS / WINDOWS FALLBACK (Local Dev)
        std::cout << "[INFO] Non-Linux OS detected: Real-time scheduling (SCHED_FIFO) bypassed.\n";
        return true;
#endif
    }

}

#endif