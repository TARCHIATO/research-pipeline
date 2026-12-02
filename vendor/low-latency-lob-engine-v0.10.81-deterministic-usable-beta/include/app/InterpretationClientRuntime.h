#ifndef APP_INTERPRETATION_CLIENT_RUNTIME_H
#define APP_INTERPRETATION_CLIENT_RUNTIME_H

#include <functional>

#include "app/InterpretationClientConfig.h"

namespace core {
class IPersistenceBoundaryObserver;
}

namespace app {

using InterpretationClientStopPredicate = std::function<bool()>;

// Deterministic verification seam. Production callers use the default value;
// no runtime configuration key can install an observer.
struct InterpretationClientRuntimeHooks final {
    core::IPersistenceBoundaryObserver* rotation_observer = nullptr;
};

int run_interpretation_client(
    const InterpretationClientConfig& config,
    const InterpretationClientStopPredicate& stop_requested,
    const InterpretationClientRuntimeHooks& hooks = {});

}  // namespace app

#endif
