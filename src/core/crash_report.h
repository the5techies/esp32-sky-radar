/******************************************************************
 *  Sky Radar - reset diagnostics
 *  File: src/core/crash_report.h
 *
 *  WHY THIS EXISTS
 *
 *  The board was resetting when the Spotify "like" button was pressed,
 *  and four separate serial captures produced no panic and no backtrace.
 *  That is not bad luck, it is structural: Serial here is native USB CDC,
 *  served by the application itself, so when the application dies the USB
 *  device disappears before the panic text is ever flushed to the host.
 *  Anything that only exists in a UART FIFO at the moment of a reset is
 *  gone.
 *
 *  So instead of trying to catch the message on the way out, we leave
 *  evidence behind and read it on the way back in:
 *
 *    1. esp_reset_reason() - recorded by the ROM, survives every reset.
 *       This alone separates the two candidate explanations:
 *          ESP_RST_SW    -> our own ESP.restart() (the heap-floor guard
 *                           in net_task), i.e. not a crash at all
 *          ESP_RST_PANIC -> a genuine exception
 *          ESP_RST_*_WDT -> a watchdog, i.e. something blocked
 *
 *    2. A breadcrumb in RTC_NOINIT memory, which the bootloader does NOT
 *       clear on a warm reset. It records what the firmware was doing and
 *       how much internal RAM was left, so the reset can be attributed to
 *       a specific command rather than guessed at.
 *
 *  RTC_NOINIT is uninitialised garbage after a cold boot, so the struct
 *  carries a magic word - without it we would happily print random memory
 *  as though it were a finding.
 ******************************************************************/

#pragma once

#include <stdint.h>

/*  Call FIRST in setup(), before anything allocates. Prints the reset
 *  reason and any breadcrumb from the previous run, then arms a fresh
 *  breadcrumb for this one.                                            */
void Crash_ReportBoot(void);

/*  Leave a marker for the next boot. Cheap - a few stores to RTC RAM plus
 *  two heap queries - so it is fine to call before every network command.
 *  `what` should be a short static string; only the pointer's first bytes
 *  are copied into the breadcrumb.                                     */
void Crash_Mark(const char *what, int detail);
