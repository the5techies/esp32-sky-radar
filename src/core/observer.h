/******************************************************************
 *  Sky Radar - observer location
 *  File: src/core/observer.h
 *
 *  Supplies the single "where am I" answer that every projection
 *  depends on.
 *
 *  This board has NO GPS - the device lives on a desk and never moves,
 *  so the fixed coordinates in config.h are the whole story. Keeping
 *  this behind a tiny interface means the projections, the aircraft
 *  query radius and the satellite fetch all read position from one
 *  place, and adding a real position source later touches only this
 *  file.
 ******************************************************************/

#pragma once

#include <stdint.h>
#include <stdbool.h>

struct ObserverPos {
    double lat_deg;
    double lon_deg;
    double alt_m;
};

// Loads the fixed coordinates and primes SkyMath's cached terms.
void Observer_Init(void);

ObserverPos Observer_Get(void);
