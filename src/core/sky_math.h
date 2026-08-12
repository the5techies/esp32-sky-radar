/******************************************************************
 *  Sky Radar - coordinate math
 *  File: src/core/sky_math.h
 *
 *  Both APIs return geodetic lat/lon/alt. Neither returns azimuth or
 *  elevation, so we derive it:
 *
 *      geodetic -> ECEF (WGS-84) -> ENU (local tangent plane) -> az/el
 *
 *  The observer terms are precomputed once (SkyMath_SetObserver) so
 *  each object costs ~10 multiply-adds plus two atan2f. 450 objects at
 *  10 Hz is nothing on an S3 with an FPU.
 ******************************************************************/

#pragma once

#include <stdint.h>
#include <stdbool.h>

// Result of projecting one object into the observer's local sky.
struct SkyPos {
    float az_deg;     // 0 = North, 90 = East
    float el_deg;     // 90 = zenith, 0 = horizon, negative = below
    float range_m;    // slant range, observer to object
    float east_m;     // ENU components, reused directly by the plan view
    float north_m;
    float up_m;
};

// Set (or move) the observer. Recomputes the cached trig/ECEF terms.
// Cheap enough to call whenever the fix changes, but not per-frame.
void SkyMath_SetObserver(double lat_deg, double lon_deg, double alt_m);

// Project a target's geodetic position into the observer's sky.
void SkyMath_Project(double lat_deg, double lon_deg, double alt_m, SkyPos *out);

/* ---- Screen projection ---------------------------------------- *
 * Polar sky view (satellites): azimuthal equidistant, zenith at the
 * centre, `floor_deg` at the rim, North up.
 * Returns false if the object is below floor_deg (cull it).         */
bool SkyMath_ToPolarXY(const SkyPos *p, float floor_deg,
                       int cx, int cy, int r_px, float *x, float *y);

/* Plan view (aircraft): top-down, observer centred, North up,
 * `range_max_m` at the rim.
 * Returns false if the object is outside the range ring (cull it).  */
bool SkyMath_ToPlanXY(const SkyPos *p, float range_max_m,
                      int cx, int cy, int r_px, float *x, float *y);

/* ---- Dead reckoning -------------------------------------------- *
 * Extrapolate a geodetic position forward by dt seconds.
 * Aircraft: exact, from the API's ground speed + true track.        */
void SkyMath_DeadReckonAircraft(float lat, float lon, float alt_m,
                                float gs_ms, float track_deg, float vrate_ms,
                                float dt_s,
                                float *out_lat, float *out_lon, float *out_alt);

/* Satellites: N2YO gives no velocity, so rates come from the delta
 * between two consecutive polls. Handles the +/-180 longitude wrap.  */
void SkyMath_DeadReckonSat(float lat, float lon, float alt_km,
                           float lat_rate, float lon_rate, float alt_rate,
                           float dt_s,
                           float *out_lat, float *out_lon, float *out_alt_km);

// Shortest signed difference between two longitudes, in (-180, 180].
float SkyMath_WrapLon180(float deg);

/* ---- Self-test -------------------------------------------------- *
 * Prints hand-checkable cases to Serial and returns true if all pass.
 * Run this and read the output BEFORE trusting anything on screen -
 * debugging a wrong atan2 through a radar display is miserable.      */
bool SkyMath_SelfTest(void);
