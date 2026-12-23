#include <string.h>
#include <pspctrl.h>
#include "pspmin.h"

static unsigned int last_buttons;

void pm_input_init(void)
{
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_DIGITAL);
    last_buttons = 0;
}

unsigned int pm_input_peek(void)
{
    SceCtrlData pad;
    memset(&pad, 0, sizeof(pad));
    if (sceCtrlPeekBufferPositive(&pad, 1) <= 0)
        return 0;
    return pad.Buttons;
}

/* Waits for the next vertical blank, so callers can loop at 60 Hz. */
void pm_input_poll(PmInput *in)
{
    memset(&in->pad, 0, sizeof(in->pad));
    sceCtrlReadBufferPositive(&in->pad, 1);
    /* analog nub also moves the selection */
    if (in->pad.Lx < 80) in->pad.Buttons |= PSP_CTRL_LEFT;
    if (in->pad.Lx > 176) in->pad.Buttons |= PSP_CTRL_RIGHT;
    if (in->pad.Ly < 80) in->pad.Buttons |= PSP_CTRL_UP;
    if (in->pad.Ly > 176) in->pad.Buttons |= PSP_CTRL_DOWN;
    in->pressed = in->pad.Buttons & ~last_buttons;
    in->released = ~in->pad.Buttons & last_buttons;
    last_buttons = in->pad.Buttons;
}
