/* CPU clock control.
 * scePowerSetClockFrequency(pll, cpu, bus): the PLL is the CPU frequency and
 * the bus is half of it. scePowerSetClockFrequency accepts 1..333 MHz only;
 * above 333 MHz ARK's sctrlHENSetSpeed() is used. */
#include <psppower.h>
#include <systemctrl.h>
#include "pspmin.h"

int pm_power_get_cpu(void)
{
    /* ARK-5 can report the real clock when sctrlHENSetSpeed raised it */
    if (sctrlHENGetVersion() > 0) {
        unsigned int s = sctrlHENGetSpeed();
        if (s >= 100 && s <= 400)
            return (int)s;
    }
    return scePowerGetCpuClockFrequencyInt();
}

void pm_power_set_cpu(int mhz)
{
    if (mhz < 222)
        mhz = 222;
    if (mhz > 366)
        mhz = 366;
    int bus = mhz / 2;
    if (mhz > 333) {
        /* ARK-5 can go above 333 MHz; the standard call is capped at 333 */
        if (sctrlHENGetVersion() > 0) {
            sctrlHENSetSpeed(mhz, bus);
            return;
        }
        mhz = 333;
        bus = 166;
    }
    scePowerSetClockFrequency(mhz, mhz, bus);
}
