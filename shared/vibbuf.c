// The accelerometer's sample buffer (shared/vibbuf.h): one per firmware,
// written by the sensor driver (iis, or vibsim in the simulator), read by
// one component (vib on the vibration sensor, acap on the head board).
#include "vibbuf.h"

vibbuf_t vibbuf;
