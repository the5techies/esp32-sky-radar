/******************************************************************
 *  Sky Radar - coordinate math
 *  File: src/core/sky_math.cpp
 ******************************************************************/

#include "sky_math.h"
#include "../config/config.h"

#include <Arduino.h>
#include <math.h>

// WGS-84
static const double WGS84_A  = 6378137.0;
static const double WGS84_F  = 1.0 / 298.257223563;
static const double WGS84_E2 = WGS84_F * (2.0 - WGS84_F);   // 6.69437999014e-3

static const double DEG2RAD = 0.017453292519943295;
static const double RAD2DEG = 57.29577951308232;

// Cached observer terms - recomputed only when the observer moves.
static double o_lat_rad = 0, o_lon_rad = 0;
static double o_sin_lat = 0, o_cos_lat = 1;
static double o_sin_lon = 0, o_cos_lon = 1;
static double o_x = 0, o_y = 0, o_z = 0;
static bool   o_ready = false;

/* ---------------------------------------------------------------- */

static void geodeticToEcef(double lat_rad, double lon_rad, double alt_m,
                           double *x, double *y, double *z) {
    double s = sin(lat_rad);
    double c = cos(lat_rad);
    double N = WGS84_A / sqrt(1.0 - WGS84_E2 * s * s);
    *x = (N + alt_m) * c * cos(lon_rad);
    *y = (N + alt_m) * c * sin(lon_rad);
    *z = (N * (1.0 - WGS84_E2) + alt_m) * s;
}

void SkyMath_SetObserver(double lat_deg, double lon_deg, double alt_m) {
    o_lat_rad = lat_deg * DEG2RAD;
    o_lon_rad = lon_deg * DEG2RAD;
    o_sin_lat = sin(o_lat_rad);
    o_cos_lat = cos(o_lat_rad);
    o_sin_lon = sin(o_lon_rad);
    o_cos_lon = cos(o_lon_rad);
    geodeticToEcef(o_lat_rad, o_lon_rad, alt_m, &o_x, &o_y, &o_z);
    o_ready = true;
}

void SkyMath_Project(double lat_deg, double lon_deg, double alt_m, SkyPos *out) {
    if (!o_ready) {
        SkyMath_SetObserver(OBS_LAT_DEG, OBS_LON_DEG, OBS_ALT_M);
    }

    double tx, ty, tz;
    geodeticToEcef(lat_deg * DEG2RAD, lon_deg * DEG2RAD, alt_m, &tx, &ty, &tz);

    double dx = tx - o_x;
    double dy = ty - o_y;
    double dz = tz - o_z;

    // ECEF -> ENU
    double e = -o_sin_lon * dx + o_cos_lon * dy;
    double n = -o_sin_lat * o_cos_lon * dx - o_sin_lat * o_sin_lon * dy + o_cos_lat * dz;
    double u =  o_cos_lat * o_cos_lon * dx + o_cos_lat * o_sin_lon * dy + o_sin_lat * dz;

    double horiz = sqrt(e * e + n * n);

    out->east_m  = (float)e;
    out->north_m = (float)n;
    out->up_m    = (float)u;
    out->az_deg  = (float)fmod(atan2(e, n) * RAD2DEG + 360.0, 360.0);
    out->el_deg  = (float)(atan2(u, horiz) * RAD2DEG);
    out->range_m = (float)sqrt(e * e + n * n + u * u);
}

/* ---- Screen projection ----------------------------------------- */

bool SkyMath_ToPolarXY(const SkyPos *p, float floor_deg,
                       int cx, int cy, int r_px, float *x, float *y) {
    if (p->el_deg < floor_deg) return false;

    float span = 90.0f - floor_deg;
    if (span < 1.0f) span = 1.0f;              // guard a degenerate zoom

    float r   = r_px * (90.0f - p->el_deg) / span;
    float azr = p->az_deg * (float)DEG2RAD;

    *x = cx + r * sinf(azr);
    *y = cy - r * cosf(azr);                   // screen y grows downward
    return true;
}

bool SkyMath_ToPlanXY(const SkyPos *p, float range_max_m,
                      int cx, int cy, int r_px, float *x, float *y) {
    float e = p->east_m;
    float n = p->north_m;
    if (e * e + n * n > range_max_m * range_max_m) return false;

    *x = cx + (e / range_max_m) * r_px;
    *y = cy - (n / range_max_m) * r_px;
    return true;
}

/* ---- Dead reckoning -------------------------------------------- */

float SkyMath_WrapLon180(float deg) {
    while (deg >  180.0f) deg -= 360.0f;
    while (deg <= -180.0f) deg += 360.0f;
    return deg;
}

void SkyMath_DeadReckonAircraft(float lat, float lon, float alt_m,
                                float gs_ms, float track_deg, float vrate_ms,
                                float dt_s,
                                float *out_lat, float *out_lon, float *out_alt) {
    float d   = gs_ms * dt_s;                       // metres along track
    float trk = track_deg * (float)DEG2RAD;
    float clat = cosf(lat * (float)DEG2RAD);
    if (fabsf(clat) < 1e-6f) clat = 1e-6f;          // pole guard

    *out_lat = lat + (d * cosf(trk)) / 111320.0f;
    *out_lon = SkyMath_WrapLon180(lon + (d * sinf(trk)) / (111320.0f * clat));
    *out_alt = alt_m + vrate_ms * dt_s;
}

void SkyMath_DeadReckonSat(float lat, float lon, float alt_km,
                           float lat_rate, float lon_rate, float alt_rate,
                           float dt_s,
                           float *out_lat, float *out_lon, float *out_alt_km) {
    *out_lat     = lat + lat_rate * dt_s;
    *out_lon     = SkyMath_WrapLon180(lon + lon_rate * dt_s);
    *out_alt_km  = alt_km + alt_rate * dt_s;

    // Latitude cannot exceed the poles; reflect if extrapolation overshoots.
    if (*out_lat >  90.0f) *out_lat =  180.0f - *out_lat;
    if (*out_lat < -90.0f) *out_lat = -180.0f - *out_lat;
}

/* ---- Self-test -------------------------------------------------- */

static bool checkClose(const char *what, float got, float want, float tol) {
    bool ok = fabsf(got - want) <= tol;
    Serial.printf("  %-38s got %9.3f  want %9.3f  +/-%.2f   %s\n",
                  what, got, want, tol, ok ? "OK" : "** FAIL **");
    return ok;
}

bool SkyMath_SelfTest(void) {
    Serial.println("\n===== SKY MATH SELF-TEST =====");
    Serial.printf("observer: %.5f, %.5f, %.1f m\n\n",
                  (double)OBS_LAT_DEG, (double)OBS_LON_DEG, (double)OBS_ALT_M);

    SkyMath_SetObserver(OBS_LAT_DEG, OBS_LON_DEG, OBS_ALT_M);

    bool all = true;
    SkyPos p;

    // 1. Directly overhead -> elevation 90, range = height above observer.
    SkyMath_Project(OBS_LAT_DEG, OBS_LON_DEG, OBS_ALT_M + 10000.0, &p);
    Serial.println("[1] 10 km directly overhead");
    all &= checkClose("elevation (deg)", p.el_deg, 90.0f, 0.05f);
    all &= checkClose("range (m)",       p.range_m, 10000.0f, 5.0f);

    // 2. Due north, same altitude -> azimuth 0, elevation slightly negative
    //    (Earth curves away, so a co-altitude point sits below the horizon).
    SkyMath_Project(OBS_LAT_DEG + 0.5, OBS_LON_DEG, OBS_ALT_M, &p);
    Serial.println("[2] 0.5 deg due north, same altitude");
    all &= checkClose("azimuth (deg)", p.az_deg, 0.0f, 0.5f);
    if (p.el_deg >= 0.0f) { Serial.println("  ** FAIL ** expected negative elevation"); all = false; }
    else Serial.printf("  %-38s %9.3f  (negative, as expected)   OK\n", "elevation (deg)", p.el_deg);

    // 3. Due east.
    SkyMath_Project(OBS_LAT_DEG, OBS_LON_DEG + 0.5, OBS_ALT_M, &p);
    Serial.println("[3] 0.5 deg due east, same altitude");
    all &= checkClose("azimuth (deg)", p.az_deg, 90.0f, 0.5f);

    // 4. The plan's worked example: an airliner 50 km east at 11 km.
    //    0.4534 deg of longitude at 9.7566 N is ~49.7 km on the ground.
    {
        double dlon = 50000.0 / (111320.0 * cos(OBS_LAT_DEG * DEG2RAD));
        SkyMath_Project(OBS_LAT_DEG, OBS_LON_DEG + dlon, 11000.0, &p);
        Serial.println("[4] airliner 50 km east at 11 km altitude");
        all &= checkClose("azimuth (deg)",   p.az_deg, 90.0f, 1.0f);
        all &= checkClose("elevation (deg)", p.el_deg, 12.3f, 1.5f);
        Serial.printf("  %-38s %9.0f m\n", "slant range", p.range_m);
        Serial.println("  ^ this is why aircraft get a PLAN view, not a polar one:");
        Serial.println("    12 deg elevation lands at 87% of the polar radius.");
    }

    // 5. Geostationary directly south. At 9.76 N the GEO arc is nearly
    //    overhead - a satellite at the same longitude should sit around
    //    80 deg elevation, confirming the equatorial-latitude advantage.
    SkyMath_Project(0.0, OBS_LON_DEG, 35786000.0, &p);
    Serial.println("[5] geostationary at the observer's longitude");
    all &= checkClose("azimuth (deg)", p.az_deg, 180.0f, 1.0f);
    if (p.el_deg > 75.0f && p.el_deg < 85.0f)
        Serial.printf("  %-38s %9.3f  (high, as expected)   OK\n", "elevation (deg)", p.el_deg);
    else { Serial.printf("  ** FAIL ** GEO elevation %.3f outside 75-85\n", p.el_deg); all = false; }

    // 6. Screen projection sanity.
    {
        float x, y;
        SkyPos z = { 0.0f, 90.0f, 400000.0f, 0, 0, 400000.0f };  // zenith
        SkyMath_ToPolarXY(&z, 30.0f, SKY_CX, SKY_CY, SKY_R_PX, &x, &y);
        Serial.println("[6] polar projection, floor 30 deg");
        all &= checkClose("zenith -> x", x, (float)SKY_CX, 0.5f);
        all &= checkClose("zenith -> y", y, (float)SKY_CY, 0.5f);

        SkyPos horizon = { 0.0f, 30.0f, 0, 0, 0, 0 };            // az 0, at the floor
        SkyMath_ToPolarXY(&horizon, 30.0f, SKY_CX, SKY_CY, SKY_R_PX, &x, &y);
        all &= checkClose("floor due N -> y", y, (float)(SKY_CY - SKY_R_PX), 0.5f);

        SkyPos below = { 0.0f, 5.0f, 0, 0, 0, 0 };
        bool visible = SkyMath_ToPolarXY(&below, 30.0f, SKY_CX, SKY_CY, SKY_R_PX, &x, &y);
        if (visible) { Serial.println("  ** FAIL ** object below floor was not culled"); all = false; }
        else Serial.println("  below-floor object culled                                  OK");
    }

    // 7. Dead reckoning: 250 m/s due east for 10 s = 2.5 km.
    {
        float la, lo, al;
        SkyMath_DeadReckonAircraft(OBS_LAT_DEG, OBS_LON_DEG, 11000.0f,
                                   250.0f, 90.0f, 0.0f, 10.0f, &la, &lo, &al);
        SkyPos a, b;
        SkyMath_Project(OBS_LAT_DEG, OBS_LON_DEG, 11000.0, &a);
        SkyMath_Project(la, lo, al, &b);
        float moved = sqrtf(powf(b.east_m - a.east_m, 2) + powf(b.north_m - a.north_m, 2));
        Serial.println("[7] dead reckoning, 250 m/s east for 10 s");
        all &= checkClose("ground distance moved (m)", moved, 2500.0f, 30.0f);
        all &= checkClose("latitude unchanged", la, (float)OBS_LAT_DEG, 0.001f);
    }

    // 8. Longitude wrap.
    Serial.println("[8] longitude wrap");
    all &= checkClose("wrap(185)",  SkyMath_WrapLon180(185.0f),  -175.0f, 0.001f);
    all &= checkClose("wrap(-190)", SkyMath_WrapLon180(-190.0f),  170.0f, 0.001f);

    Serial.printf("\n===== SELF-TEST %s =====\n\n", all ? "PASSED" : "*** FAILED ***");
    return all;
}
