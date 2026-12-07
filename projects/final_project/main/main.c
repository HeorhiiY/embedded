#include "tests.h"

void app_main(void) {
    // test_fan_encoder();
    // test_distance_p_control();
    // test_distance_pi_control();
    // test_distance_pid_control(PID_TL_PID);  // or PID_TL_PID, PID_ZN_PID...
    test_relay_autotune();
}
