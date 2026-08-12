/******************************************************************
 *  Sky Radar - observer location
 *  File: src/core/observer.cpp
 ******************************************************************/

#include "observer.h"
#include "sky_math.h"
#include "../config/config.h"

#include <Arduino.h>

static ObserverPos current = { OBS_LAT_DEG, OBS_LON_DEG, OBS_ALT_M };

void Observer_Init(void) {
    current.lat_deg = OBS_LAT_DEG;
    current.lon_deg = OBS_LON_DEG;
    current.alt_m   = OBS_ALT_M;

    // Primes the cached trig / ECEF terms every projection depends on.
    SkyMath_SetObserver(current.lat_deg, current.lon_deg, current.alt_m);

    Serial.printf("[observer] fixed %.5f, %.5f, %.2f m\n",
                  current.lat_deg, current.lon_deg, current.alt_m);
}

ObserverPos Observer_Get(void) {
    return current;
}
