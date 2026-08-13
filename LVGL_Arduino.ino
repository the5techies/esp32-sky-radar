/******************************************************************
 *  Sky Radar - live aircraft & satellites overhead
 *  File: LVGL_Arduino.ino
 *
 *  Board: Waveshare ESP32-S3-Touch-LCD-2.1
 *         480x480 round ST7701 RGB LCD + CST820 single-point touch
 *
 *  Build with:
 *      arduino-cli compile \
 *        --fqbn esp32:esp32:waveshare_esp32_s3_touch_lcd_21:CDCOnBoot=cdc \
 *        -u -p COM10 LVGL_Arduino
 *
 *  CDCOnBoot=cdc is REQUIRED, not optional: the board definition
 *  defaults it to Disabled, which routes Serial to UART0 and produces
 *  no output over USB at all.
 *
 *  There is no GPS on this hardware. The observer position is the
 *  fixed coordinate in src/config/config.h.
 *
 *  Threading model:
 *      core 1  loopTask     - LVGL ONLY. No lv_* call may happen anywhere else.
 *      core 0  sensor_task  - IMU / RTC / battery, 10 Hz
 *      core 0  net_task     - WiFi + HTTPS + JSON (added in phase 2)
 ******************************************************************/

#include "src/drivers/I2C_Driver.h"
#include "src/drivers/TCA9554PWR.h"
#include "src/drivers/BAT_Driver.h"
#include "src/drivers/RTC_PCF85063.h"
#include "src/drivers/Gyro_QMI8658.h"
#include "src/drivers/LVGL_Driver.h"
#include "src/screens/screen_manager.h"
#include "src/config/config.h"
#include "src/core/mem_report.h"
#include "src/core/crash_report.h"
#include "src/core/sky_math.h"
#include "src/core/observer.h"
#include "src/core/tracked_objects.h"
#include "src/net/net_task.h"

// Comment out to skip the maths self-test once you trust it.
#define SKY_MATH_SELFTEST

/*  TEMPORARY: run LVGL's built-in music player demo instead of the radar,
 *  to see how it looks on this panel before basing a Spotify screen on it.
 *  Comment out to get the radar back. Not to be committed enabled.
 *
 *  Note it is laid out for LANDSCAPE (LV_HOR_RES x LV_VER_RES stacked
 *  pages), so on a ROUND 480x480 panel some of it will sit in corners that
 *  are not physically there. Judge the style and components, not the fit.
 */
//#define RUN_LVGL_MUSIC_DEMO

#ifdef RUN_LVGL_MUSIC_DEMO
#include <demos/lv_demos.h>
#endif

/******************************************************************
 *  Sensor loop (core 0) - IMU, RTC, battery at 10 Hz
 ******************************************************************/
void sensor_task(void *parameter) {
    for (;;) {
        QMI8658_Loop();
        RTC_Loop();
        BAT_Get_Volts();
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

/******************************************************************
 *  Hardware init
 ******************************************************************/
void Driver_Init() {
    BAT_Init();
    I2C_Init();
    TCA9554PWR_Init(0x00);
    PCF85063_Init();
    QMI8658_Init();

    Observer_Init();

    xTaskCreatePinnedToCore(sensor_task, "sensor", 4096, NULL, 3, NULL, 0);
}

/******************************************************************
 *  Setup
 ******************************************************************/
void setup() {
    Serial.begin(115200);

    // Native USB CDC only enumerates once the host opens the port. Give
    // it a moment so the banner and self-test are not lost to a monitor
    // that attaches slightly late.
    delay(3000);

    Serial.println("\n=========================================");
    Serial.println("  SKY RADAR  -  phase 1 (config + maths)");
    Serial.println("  Waveshare ESP32-S3-Touch-LCD-2.1");
    Serial.println("=========================================\n");

    /*  FIRST, before anything allocates. Reads why the last run ended -
     *  the only way to see that, since a crash takes the USB CDC port
     *  down with it before any panic text reaches the host.            */
    Crash_ReportBoot();

    // Before anything allocates, so we can attribute costs.
    Mem_Report("boot");

#ifdef SKY_MATH_SELFTEST
    // Validate the coordinate maths on the serial console BEFORE any of
    // it reaches a pixel. Debugging a wrong atan2 through a radar
    // display is miserable.
    SkyMath_SelfTest();
#endif

    Serial.println("-> hardware drivers...");
    Driver_Init();

    Serial.println("-> LCD...");
    LCD_Init();

    // SD_Init() is deliberately NOT called: nothing needs the card and
    // it costs boot time. SD_Card.cpp stays in the tree for later use.

    Serial.println("-> LVGL...");
    Lvgl_Init();

#ifdef RUN_LVGL_MUSIC_DEMO
    Serial.println("-> LVGL music demo (radar disabled)...");
    lv_demo_music();
    Mem_Report("after music demo");
    Serial.println("Music demo running. Comment out RUN_LVGL_MUSIC_DEMO to");
    Serial.println("get the radar back.\n");
    return;                 // skip the store and the network task entirely
#endif

    Serial.println("-> screens...");
    ScreenManager::getInstance().init();

    // The number every later phase is measured against.
    Mem_Report("after LVGL + drivers");

    // Store must exist before net_task can write into it.
    Serial.println("-> object store...");
    if (!Store_Init()) {
        Serial.println("!! store init failed - no PSRAM? halting network.");
    } else {
        Serial.println("-> network task...");
        NetTask_Start();
    }

    if (ESP.getPsramSize() == 0) {
        Serial.println("!! PSRAM missing - check the board selection and reflash.");
    }

    Serial.println("Ready.\n");
}

/******************************************************************
 *  Main loop (core 1) - LVGL only
 ******************************************************************/
void loop() {
    // Periodic heartbeat: makes it possible to attach a serial monitor
    // after boot and still see that the device is alive and how the
    // internal heap is trending.
    static uint32_t last_beat = 0;
    uint32_t now = millis();
    if (now - last_beat >= 10000) {
        last_beat = now;
        Mem_ReportBrief("beat");
    }

#ifndef RUN_LVGL_MUSIC_DEMO
    ScreenManager::getInstance().update();
#endif
    Lvgl_Loop();
    vTaskDelay(pdMS_TO_TICKS(5));
}
