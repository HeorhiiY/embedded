#include "telemetry.h"

#include <inttypes.h>
#include <stdio.h>

// Keep in the same order as the fields printed in telemetry_publish().
#define TELEM_HEADER "H,t_ms,setpoint,dist_mm,vel,u,pwm,rpm,p,i,d\n"

void telemetry_init(void) {
  printf(TELEM_HEADER);
  fflush(stdout);
}

void telemetry_publish(const telem_t* s) {
  // One printf per sample, so a line is never split by another writer.
  printf("D,%" PRIu32 ",%u,%u,%.1f,%.2f,%u,%" PRId32 ",%.2f,%.2f,%.2f\n", s->t_ms, s->setpoint,
         s->dist_mm, s->vel, s->u, s->pwm, s->rpm, s->p, s->i, s->d);
}
