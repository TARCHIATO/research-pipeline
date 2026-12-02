#include "app/Runtime.h"

int main(int argc, char** argv) {
    return app::run_role_application(
        argc, argv, app::RuntimeConfig::Mode::REPLAY, "lob-replay");
}
