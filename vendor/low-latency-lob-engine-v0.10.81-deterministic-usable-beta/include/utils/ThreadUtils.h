#ifndef THREAD_UTILS_H
#define THREAD_UTILS_H

#include <iostream>
#include <cstring>

// Only include Linux scheduler interfaces when available.
#ifdef __linux__
#include <pthread.h>
#include <sched.h>
#endif

namespace ThreadUtils {

    // Bind the calling thread to a dedicated CPU core.
    inline bool pin_current_thread(int core_id) {
#ifdef __linux__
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
        std::cout << "[INFO] Non-Linux OS detected: Core pinning bypassed for core " << core_id << "\n";
        return true;
#endif
    }

    // Enable Linux real-time scheduling for latency-sensitive threads.
    inline bool set_realtime_priority() {
#ifdef __linux__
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
        std::cout << "[INFO] Non-Linux OS detected: Real-time scheduling (SCHED_FIFO) bypassed.\n";
        return true;
#endif
    }

}

#endif